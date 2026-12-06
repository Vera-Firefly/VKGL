/* VKGL (c) 2018 Dominik Witczak
 *
 * This code is licensed under MIT license (see LICENSE.txt for details)
 */
#include "OpenGL/backend/vk_backend.h"
#include "OpenGL/backend/vk_frame_graph.h"
#include "OpenGL/backend/vk_scheduler.h"
#include "OpenGL/backend/nodes/vk_buffer_data_node.h"
#include "OpenGL/backend/nodes/vk_buffer_sub_data_node.h"
#include "OpenGL/backend/nodes/vk_clear_node.h"
#include "OpenGL/backend/nodes/vk_draw_node.h"
#include "OpenGL/backend/nodes/vk_present_swapchain_image_node.h"
#include "OpenGL/backend/nodes/vk_image_upload_node.h"
#include "OpenGL/backend/nodes/vk_blit_node.h"
#include "OpenGL/backend/nodes/vk_mipmap_node.h"
#include "OpenGL/backend/nodes/vk_buffer_copy_node.h"
#include "OpenGL/backend/nodes/vk_read_pixels_node.h"
#include "OpenGL/frontend/gl_buffer_manager.h"
#include "Common/fence.h"
#include "Common/logger.h"
#include "OpenGL/sync_object.h"
#include "Anvil/include/misc/fence_create_info.h"
#include "Anvil/include/wrappers/fence.h"
#include "Anvil/include/wrappers/device.h"
#include "Anvil/include/wrappers/queue.h"

#define N_MAX_SCHEDULED_COMMANDS_LOG_2 (16)
#define WAIT_PERIOD_MS                 (1000)

OpenGL::VKScheduler::VKScheduler(const IContextObjectManagers* in_frontend_ptr,
                                 IBackend*                     in_backend_ptr)
    :m_backend_ptr (in_backend_ptr),
     m_frontend_ptr(in_frontend_ptr),
     m_terminating (false)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_assert(in_backend_ptr  != nullptr);
    vkgl_assert(in_frontend_ptr != nullptr);
}

OpenGL::VKScheduler::~VKScheduler()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* Set a terminate flag and wait for the scheduler thread to quit */
    if (m_scheduler_thread_ptr != nullptr)
    {
        m_terminating.exchange(true);

        m_scheduler_thread_ptr->join();
    }

    /* Only after the thread dies, can we release the ring buffer instance. */
    m_command_ring_buffer_ptr.reset();
    for (const auto& fence : m_sync_fences)
        Anvil::Vulkan::vkWaitForFences(m_backend_ptr->get_device_ptr()->get_device_vk(), 1, fence->get_fence_ptr(), VK_TRUE, UINT64_MAX);
    m_sync_fences.clear();
}

OpenGL::VKSchedulerUniquePtr OpenGL::VKScheduler::create(const IContextObjectManagers* in_frontend_ptr,
                                                         IBackend*                     in_backend_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    OpenGL::VKSchedulerUniquePtr result_ptr;

    result_ptr.reset(
        new OpenGL::VKScheduler(in_frontend_ptr,
                                in_backend_ptr)
    );

    if (result_ptr != nullptr)
    {
        if (!result_ptr->init() )
        {
            result_ptr.reset();
        }
    }

    return result_ptr;
}

bool OpenGL::VKScheduler::init()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    bool result = false;

    /* 1. Instantiate the ring buffer. */
    m_command_ring_buffer_ptr.reset(
        new VKGL::RingBuffer<CommandBaseUniquePtr>(N_MAX_SCHEDULED_COMMANDS_LOG_2)
    );

    if (m_command_ring_buffer_ptr == nullptr)
    {
        vkgl_assert(m_command_ring_buffer_ptr != nullptr);

        goto end;
    }

    /* 2. Spawn the scheduler's main thread.. */
    m_scheduler_thread_ptr.reset(
        new std::thread(
            std::bind(&OpenGL::VKScheduler::main_thread_entrypoint,
                      this)
        )
    );

    if (m_scheduler_thread_ptr == nullptr)
    {
        vkgl_assert(m_scheduler_thread_ptr != nullptr);

        goto end;
    }

    /* Done! */
    result = true;
end:
    return result;
}

void OpenGL::VKScheduler::main_thread_entrypoint()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* NOTE: This entrypoint lives in its own dedicated thread */
    VKGL::g_logger_ptr->log(VKGL::LogLevel::Info,
                            "VK scheduler thread started.");

    do
    {
        OpenGL::CommandBaseUniquePtr command_ptr;

        if (!m_command_ring_buffer_ptr->grab_with_timeout(std::chrono::milliseconds(WAIT_PERIOD_MS),
                                                         &command_ptr) )
        {
            /* Time-out occurred, no commands have been submitted throughout the duration of the wait period..
             *
             * Check if the scheduler is winding up. If so, close the thread. Otherwise, keep on trying to
             * obtain a new command to process.
             */
            if (m_terminating.load() )
            {
                break;
            }

            continue;
        }

        process_command(std::move(command_ptr) );
    }
    while (true);

    VKGL::g_logger_ptr->log(VKGL::LogLevel::Info,
                            "VK scheduler thread quitting now.");
}

void OpenGL::VKScheduler::process_buffer_data_command(OpenGL::CommandBaseUniquePtr in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto                               backend_buffer_manager_ptr   = m_backend_ptr->get_buffer_manager_ptr();
    OpenGL::VKBufferReferenceUniquePtr backend_buffer_reference_ptr;
    auto                               backend_frame_graph_ptr      = m_backend_ptr->get_frame_graph_ptr      ();
    OpenGL::BufferDataCommand*         command_ptr                  = dynamic_cast<OpenGL::BufferDataCommand*>(in_command_ptr.get() );
    OpenGL::VKFrameGraphNodeUniquePtr  node_ptr;

    vkgl_assert(command_ptr                       != nullptr);
    vkgl_assert(command_ptr->buffer_reference_ptr != nullptr);

    const auto& frontend_buffer_creation_time = command_ptr->buffer_reference_ptr->get_payload().object_creation_time;
    const auto& frontend_buffer_id            = command_ptr->buffer_reference_ptr->get_payload().id;
    const auto& frontend_buffer_snapshot_time = command_ptr->buffer_reference_ptr->get_payload().time_marker;

    /* 1. Retrieve backend buffer reference */
    {
        backend_buffer_reference_ptr = backend_buffer_manager_ptr->acquire_object(frontend_buffer_id,
                                                                                  frontend_buffer_creation_time,
                                                                                  frontend_buffer_snapshot_time);

        vkgl_assert(backend_buffer_reference_ptr != nullptr);
    }

    /* 2. Spawn the node */
    {
        node_ptr = OpenGL::VKNodes::BufferData::create(m_frontend_ptr,
                                                       m_backend_ptr,
                                                       std::move(backend_buffer_reference_ptr),
                                                       std::move(command_ptr->buffer_reference_ptr),
                                                       std::move(command_ptr->data_ptr) );
    }

    /* 3. Submit the node to frame graph manager. */
    backend_frame_graph_ptr->add_node(std::move(node_ptr) );
}

void OpenGL::VKScheduler::process_buffer_sub_data_command(OpenGL::CommandBaseUniquePtr in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto                               backend_buffer_manager_ptr   = m_backend_ptr->get_buffer_manager_ptr();
    OpenGL::VKBufferReferenceUniquePtr backend_buffer_reference_ptr;
    auto                               backend_frame_graph_ptr      = m_backend_ptr->get_frame_graph_ptr      ();
    OpenGL::BufferSubDataCommand*         command_ptr                  = dynamic_cast<OpenGL::BufferSubDataCommand*>(in_command_ptr.get() );
    OpenGL::VKFrameGraphNodeUniquePtr  node_ptr;

    vkgl_assert(command_ptr                       != nullptr);
    vkgl_assert(command_ptr->buffer_reference_ptr != nullptr);

    const auto& frontend_buffer_creation_time = command_ptr->buffer_reference_ptr->get_payload().object_creation_time;
    const auto& frontend_buffer_id            = command_ptr->buffer_reference_ptr->get_payload().id;
    const auto& frontend_buffer_snapshot_time = command_ptr->buffer_reference_ptr->get_payload().time_marker;

    /* 1. Retrieve backend buffer reference */
    {
        backend_buffer_reference_ptr = backend_buffer_manager_ptr->acquire_object(frontend_buffer_id,
                                                                                  frontend_buffer_creation_time,
                                                                                  frontend_buffer_snapshot_time);

        vkgl_assert(backend_buffer_reference_ptr != nullptr);
    }

    /* 2. Spawn the node */
    {
        node_ptr = OpenGL::VKNodes::BufferSubData::create(m_frontend_ptr,
                                                       m_backend_ptr,
                                                       std::move(backend_buffer_reference_ptr),
                                                       std::move(command_ptr->buffer_reference_ptr),
                                                       std::move(command_ptr->data_ptr),
                                                       command_ptr->start_offset,
                                                       command_ptr->size);
    }

    /* 3. Submit the node to frame graph manager. */
    backend_frame_graph_ptr->add_node(std::move(node_ptr) );
}

void OpenGL::VKScheduler::process_clear_command(OpenGL::ClearCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto                              backend_frame_graph_ptr = m_backend_ptr->get_frame_graph_ptr ();
    OpenGL::ClearCommand*             command_ptr             = dynamic_cast<OpenGL::ClearCommand*>(in_command_ptr);
    OpenGL::VKFrameGraphNodeUniquePtr node_ptr;

    vkgl_assert(command_ptr != nullptr);

    /* 1. Spawn the node */
    {
        node_ptr = OpenGL::VKNodes::Clear::create(m_frontend_ptr,
                                                  m_backend_ptr,
                                                  std::move(command_ptr->context_state_reference_ptr),
                                                  command_ptr->buffers_to_clear);
    }

    /* 2. Submit the node to frame graph manager. */
    backend_frame_graph_ptr->add_node(std::move(node_ptr) );
}

void OpenGL::VKScheduler::process_command(OpenGL::CommandBaseUniquePtr in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    m_sync_fences.erase(std::remove_if(m_sync_fences.begin(), m_sync_fences.end(),
        [](const std::shared_ptr<Anvil::Fence>& fence) { return fence->is_set(); }), m_sync_fences.end());
    
    switch (in_command_ptr->type)
    {
        case CommandType::RETIRE_PRESENT: {
            auto command = static_cast<RetirePresentCommand*>(in_command_ptr.get());
            m_backend_ptr->get_frame_graph_ptr()->retire_present(command->target);
            command->completion->signal();
            break;
        }
        case OpenGL::CommandType::BLIT_FRAMEBUFFER: {
            auto command = std::unique_ptr<BlitFramebufferCommand>(static_cast<BlitFramebufferCommand*>(in_command_ptr.release()));
            m_backend_ptr->get_frame_graph_ptr()->add_node(VKFrameGraphNodeUniquePtr(
                new VKNodes::Blit(m_frontend_ptr, m_backend_ptr, std::move(command)), std::default_delete<IVKFrameGraphNode>()));
            break;
        }
        case OpenGL::CommandType::FENCE_SYNC: {
            auto sync = static_cast<FenceSyncCommand*>(in_command_ptr.get())->sync;
            m_backend_ptr->get_frame_graph_ptr()->execute(false, nullptr);
            auto device = m_backend_ptr->get_device_ptr();
            auto fence = std::shared_ptr<Anvil::Fence>(Anvil::Fence::create(
                Anvil::FenceCreateInfo::create(device, false)).release());
            if (!fence || !device->get_universal_queue(0)->submit(Anvil::SubmitInfo::create(
                0u, nullptr, 0, nullptr, 0, nullptr, nullptr, false, fence.get()))) {
                sync->fail();
                break;
            }
            auto poll = [device, fence] {
                auto result = Anvil::Vulkan::vkGetFenceStatus(device->get_device_vk(), fence->get_fence());
                return result == VK_SUCCESS ? SyncObject::Result::Signaled :
                    result == VK_NOT_READY ? SyncObject::Result::Timeout : SyncObject::Result::Failed;
            };
            m_sync_fences.push_back(fence);
            sync->publish(poll, [device, fence](uint64_t timeout) {
                auto result = Anvil::Vulkan::vkWaitForFences(device->get_device_vk(), 1, fence->get_fence_ptr(), VK_TRUE, timeout);
                return result == VK_SUCCESS ? SyncObject::Result::Signaled :
                    result == VK_TIMEOUT ? SyncObject::Result::Timeout : SyncObject::Result::Failed;
            });
            break;
        }
        case OpenGL::CommandType::UPLOAD_TEXTURE_2D: {
            auto command = std::unique_ptr<OpenGL::UploadTexture2DCommand>(
                static_cast<OpenGL::UploadTexture2DCommand*>(in_command_ptr.release()));
            const auto& payload = command->texture->get_payload();
            auto image = m_backend_ptr->get_image_manager_ptr()->acquire_object(payload.id, payload.object_creation_time, payload.time_marker);
            if (!image) {
                fprintf(stderr, "[VKGL upload] image allocation failed id=%u level=%u\n", payload.id, command->level);
                break;
            }
            m_backend_ptr->get_frame_graph_ptr()->add_node(OpenGL::VKFrameGraphNodeUniquePtr(
                new OpenGL::VKNodes::ImageUpload(m_backend_ptr->get_device_ptr(), std::move(image), std::move(command)),
                std::default_delete<OpenGL::IVKFrameGraphNode>()));
            break;
        }
        case OpenGL::CommandType::DELETE_BUFFER: {
            const auto* command = static_cast<DeleteBufferCommand*>(in_command_ptr.get());
            m_backend_ptr->get_buffer_manager_ptr()->destroy_object(command->id, command->creation_time);
            break;
        }
        case OpenGL::CommandType::BUFFER_DATA:                 process_buffer_data_command                (std::move(in_command_ptr) );                                                   break;
        case OpenGL::CommandType::BUFFER_SUB_DATA:             process_buffer_sub_data_command            (std::move(in_command_ptr) );                                                   break;
        case OpenGL::CommandType::CLEAR:                       process_clear_command                      (dynamic_cast<OpenGL::ClearCommand*>                  (in_command_ptr.get() )); break;
        case OpenGL::CommandType::COMPRESSED_TEX_IMAGE_1D:     process_compressed_tex_image_1D_command    (dynamic_cast<OpenGL::CompressedTexImage1DCommand*>   (in_command_ptr.get() )); break;
        case OpenGL::CommandType::COMPRESSED_TEX_IMAGE_2D:     process_compressed_tex_image_2D_command    (dynamic_cast<OpenGL::CompressedTexImage2DCommand*>   (in_command_ptr.get() )); break;
        case OpenGL::CommandType::COMPRESSED_TEX_IMAGE_3D:     process_compressed_tex_image_3D_command    (dynamic_cast<OpenGL::CompressedTexImage3DCommand*>   (in_command_ptr.get() )); break;
        case OpenGL::CommandType::COMPRESSED_TEX_SUB_IMAGE_1D: process_compressed_tex_sub_image_1D_command(dynamic_cast<OpenGL::CompressedTexSubImage1DCommand*>(in_command_ptr.get() )); break;
        case OpenGL::CommandType::COMPRESSED_TEX_SUB_IMAGE_2D: process_compressed_tex_sub_image_2D_command(dynamic_cast<OpenGL::CompressedTexSubImage2DCommand*>(in_command_ptr.get() )); break;
        case OpenGL::CommandType::COMPRESSED_TEX_SUB_IMAGE_3D: process_compressed_tex_sub_image_3D_command(dynamic_cast<OpenGL::CompressedTexSubImage3DCommand*>(in_command_ptr.get() )); break;
        case OpenGL::CommandType::COPY_BUFFER_SUB_DATA:        process_copy_buffer_sub_data_command       (dynamic_cast<OpenGL::CopyBufferSubDataCommand*>      (in_command_ptr.get() )); break;
        case OpenGL::CommandType::COPY_TEX_IMAGE_1D:           process_copy_tex_image_1D_command          (dynamic_cast<OpenGL::CopyTexImage1DCommand*>         (in_command_ptr.get() )); break;
        case OpenGL::CommandType::COPY_TEX_IMAGE_2D:           process_copy_tex_image_2D_command          (dynamic_cast<OpenGL::CopyTexImage2DCommand*>         (in_command_ptr.get() )); break;
        case OpenGL::CommandType::COPY_TEX_SUB_IMAGE_1D:       process_copy_tex_sub_image_1D_command      (dynamic_cast<OpenGL::CopyTexSubImage1DCommand*>      (in_command_ptr.get() )); break;
        case OpenGL::CommandType::COPY_TEX_SUB_IMAGE_2D: {
            auto command = std::unique_ptr<CopyTexSubImage2DCommand>(static_cast<CopyTexSubImage2DCommand*>(in_command_ptr.release()));
            m_backend_ptr->get_frame_graph_ptr()->add_node(VKFrameGraphNodeUniquePtr(
                new VKNodes::Blit(m_frontend_ptr, m_backend_ptr, std::move(command)), std::default_delete<IVKFrameGraphNode>()));
            break;
        }
        case OpenGL::CommandType::COPY_TEX_SUB_IMAGE_3D:       process_copy_tex_sub_image_3D_command      (dynamic_cast<OpenGL::CopyTexSubImage3DCommand*>      (in_command_ptr.get() )); break;
        case OpenGL::CommandType::DRAW_ARRAYS:                 process_draw_arrays_command                (std::move(in_command_ptr) );                                                   break;
        case OpenGL::CommandType::DRAW_ELEMENTS:               process_draw_elements_command              (dynamic_cast<OpenGL::DrawElementsCommand*>           (in_command_ptr.get() )); break;
        case OpenGL::CommandType::DRAW_RANGE_ELEMENTS:         process_draw_range_elements_command        (dynamic_cast<OpenGL::DrawRangeElementsCommand*>      (in_command_ptr.get() )); break;
        case OpenGL::CommandType::FINISH:                      process_finish_command                     (dynamic_cast<OpenGL::FinishCommand*>                 (in_command_ptr.get() )); break;
        case OpenGL::CommandType::FLUSH:                       process_flush_command                      (dynamic_cast<OpenGL::FlushCommand*>                  (in_command_ptr.get() )); break;
        case OpenGL::CommandType::FLUSH_MAPPED_BUFFER_RANGE:   process_flush_mapped_buffer_range_command  (dynamic_cast<OpenGL::FlushMappedBufferRangeCommand*> (in_command_ptr.get() )); break;
        case OpenGL::CommandType::GET_BUFFER_SUB_DATA:         process_get_buffer_sub_data_command        (dynamic_cast<OpenGL::GetBufferSubDataCommand*>       (in_command_ptr.get() )); break;
        case OpenGL::CommandType::GET_COMPRESSED_TEX_IMAGE:    process_get_compressed_tex_image_command   (dynamic_cast<OpenGL::GetCompressedTexImageCommand*>  (in_command_ptr.get() )); break;
        case OpenGL::CommandType::GET_TEXTURE_IMAGE:           process_get_texture_image_command          (dynamic_cast<OpenGL::GetTextureImageCommand*>        (in_command_ptr.get() )); break;
        case OpenGL::CommandType::MAP_BUFFER:                  process_map_buffer_command                 (dynamic_cast<OpenGL::MapBufferCommand*>              (in_command_ptr.get() )); break;
        case OpenGL::CommandType::MULTI_DRAW_ARRAYS:           process_multi_draw_arrays_command          (dynamic_cast<OpenGL::MultiDrawArraysCommand*>        (in_command_ptr.get() )); break;
        case OpenGL::CommandType::MULTI_DRAW_ELEMENTS:         process_multi_draw_elements_command        (dynamic_cast<OpenGL::MultiDrawElementsCommand*>      (in_command_ptr.get() )); break;
        case OpenGL::CommandType::PRESENT:                     process_present_command                    (dynamic_cast<OpenGL::PresentCommand*>                (in_command_ptr.get() )); break;
        case OpenGL::CommandType::READ_PIXELS:
            process_read_pixels_command(std::unique_ptr<ReadPixelsCommand>(static_cast<ReadPixelsCommand*>(in_command_ptr.release()))); break;
        case OpenGL::CommandType::TEX_IMAGE_1D:                process_tex_image_1D_command               (dynamic_cast<OpenGL::TexImage1DCommand*>             (in_command_ptr.get() )); break;
        case OpenGL::CommandType::TEX_IMAGE_2D:                process_tex_image_2D_command               (dynamic_cast<OpenGL::TexImage2DCommand*>             (in_command_ptr.get() )); break;
        case OpenGL::CommandType::TEX_IMAGE_3D:                process_tex_image_3D_command               (dynamic_cast<OpenGL::TexImage3DCommand*>             (in_command_ptr.get() )); break;
        case OpenGL::CommandType::TEX_SUB_IMAGE_1D:            process_tex_sub_image_1D_command           (dynamic_cast<OpenGL::TexSubImage1DCommand*>          (in_command_ptr.get() )); break;
        case OpenGL::CommandType::TEX_SUB_IMAGE_2D:            process_tex_sub_image_2D_command           (dynamic_cast<OpenGL::TexSubImage2DCommand*>          (in_command_ptr.get() )); break;
        case OpenGL::CommandType::TEX_SUB_IMAGE_3D:            process_tex_sub_image_3D_command           (dynamic_cast<OpenGL::TexSubImage3DCommand*>          (in_command_ptr.get() )); break;
        case OpenGL::CommandType::GENERATE_MIPMAP: {
            auto command = std::unique_ptr<GenerateMipmapCommand>(static_cast<GenerateMipmapCommand*>(in_command_ptr.release()));
            m_backend_ptr->get_frame_graph_ptr()->add_node(VKFrameGraphNodeUniquePtr(
                new VKNodes::Mipmap(std::move(command)), std::default_delete<IVKFrameGraphNode>()));
            break;
        }
        case OpenGL::CommandType::UNMAP_BUFFER:                process_unmap_buffer_command               (dynamic_cast<OpenGL::UnmapBufferCommand*>            (in_command_ptr.get() )); break;
        case OpenGL::CommandType::VALIDATE_PROGRAM:            process_validate_program_command           (dynamic_cast<OpenGL::ValidateProgramCommand*>        (in_command_ptr.get() )); break;

        default:
        {
            vkgl_assert_fail();
        }
    }

    /* NOTE: in_command_ptr's members may have been modified (eg. unique ptrs moved out elsewhere) at this point.
     *
     *       Assume the only thing that can be done about the ptr is to release underlying storage.
     */
}

void OpenGL::VKScheduler::process_compressed_tex_image_1D_command(OpenGL::CompressedTexImage1DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_compressed_tex_image_2D_command(OpenGL::CompressedTexImage2DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_compressed_tex_image_3D_command(OpenGL::CompressedTexImage3DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_compressed_tex_sub_image_1D_command(OpenGL::CompressedTexSubImage1DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_compressed_tex_sub_image_2D_command(OpenGL::CompressedTexSubImage2DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_compressed_tex_sub_image_3D_command(OpenGL::CompressedTexSubImage3DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_copy_buffer_sub_data_command(OpenGL::CopyBufferSubDataCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    const auto& src = in_command_ptr->read_buffer_ptr->get_payload();
    const auto& dst = in_command_ptr->write_buffer_ptr->get_payload();
    auto manager = m_backend_ptr->get_buffer_manager_ptr();
    auto source = manager->acquire_object(src.id, src.object_creation_time, src.time_marker);
    auto destination = manager->acquire_object(dst.id, dst.object_creation_time, dst.time_marker);
    if (!source || !destination) return;
    auto command = std::unique_ptr<CopyBufferSubDataCommand>(new CopyBufferSubDataCommand(
        std::move(in_command_ptr->read_buffer_ptr), in_command_ptr->read_offset, in_command_ptr->size,
        std::move(in_command_ptr->write_buffer_ptr), in_command_ptr->write_offset));
    m_backend_ptr->get_frame_graph_ptr()->add_node(VKFrameGraphNodeUniquePtr(
        new VKNodes::BufferCopy(std::move(source), std::move(destination), std::move(command)),
        std::default_delete<IVKFrameGraphNode>()));
}

void OpenGL::VKScheduler::process_copy_tex_image_1D_command(OpenGL::CopyTexImage1DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_copy_tex_image_2D_command(OpenGL::CopyTexImage2DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_copy_tex_sub_image_1D_command(OpenGL::CopyTexSubImage1DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_copy_tex_sub_image_2D_command(OpenGL::CopyTexSubImage2DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_copy_tex_sub_image_3D_command(OpenGL::CopyTexSubImage3DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_draw_arrays_command(OpenGL::CommandBaseUniquePtr in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto                              backend_frame_graph_ptr = m_backend_ptr->get_frame_graph_ptr      ();
    OpenGL::DrawArraysCommand*        command_ptr             = dynamic_cast<OpenGL::DrawArraysCommand*>(in_command_ptr.get() );
    OpenGL::VKFrameGraphNodeUniquePtr node_ptr;

    vkgl_assert(command_ptr != nullptr);

    /* 1. Spawn the node */
    {
        node_ptr = OpenGL::VKNodes::Draw::create(OpenGL::VKNodes::DrawType::Regular,
                                                 m_frontend_ptr,
                                                 m_backend_ptr,
                                                 std::move(command_ptr->state_reference_ptr),
                                                 std::move(command_ptr->state_binding_references_ptr),
                                                 command_ptr->first,
                                                 command_ptr->count,
                                                 command_ptr->mode,
                                                 OpenGL::DrawCallIndexType::Unknown,
                                                 UINT32_MAX); /* in_opt_index_buffer_offset */
    }

    /* 2. Submit the node to frame graph manager. */
    backend_frame_graph_ptr->add_node(std::move(node_ptr) );
}

void OpenGL::VKScheduler::process_draw_elements_command(OpenGL::DrawElementsCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto                              backend_frame_graph_ptr = m_backend_ptr->get_frame_graph_ptr();
    OpenGL::VKFrameGraphNodeUniquePtr node_ptr;

    vkgl_assert(in_command_ptr != nullptr);

    /* 1. Spawn the node */
    {
        node_ptr = OpenGL::VKNodes::Draw::create(OpenGL::VKNodes::DrawType::Indexed,
                                                 m_frontend_ptr,
                                                 m_backend_ptr,
                                                 std::move(in_command_ptr->state_reference_ptr),
                                                 std::move(in_command_ptr->state_binding_references_ptr),
                                                 in_command_ptr->base_vertex,
                                                 in_command_ptr->count,
                                                 in_command_ptr->mode,
                                                 in_command_ptr->type,
                                                 in_command_ptr->index_buffer_offset, in_command_ptr->instances,
                                                 std::move(in_command_ptr->ranges));
    }

    /* 2. Submit the node to frame graph manager. */
    backend_frame_graph_ptr->add_node(std::move(node_ptr) );
}

void OpenGL::VKScheduler::process_draw_range_elements_command(OpenGL::DrawRangeElementsCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_finish_command(OpenGL::FinishCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    m_backend_ptr->get_frame_graph_ptr()->execute(true      /* in_block_until_finished */,
                                                  nullptr); /* in_opt_fence_ptr        */

    for (const auto& fence : m_sync_fences)
        Anvil::Vulkan::vkWaitForFences(m_backend_ptr->get_device_ptr()->get_device_vk(), 1, fence->get_fence_ptr(), VK_TRUE, UINT64_MAX);
    m_sync_fences.clear();

    in_command_ptr->fence_ptr->signal();
}

void OpenGL::VKScheduler::process_flush_command(OpenGL::FlushCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    m_backend_ptr->get_frame_graph_ptr()->execute(false /* in_block_until_finished */,
                                                  in_command_ptr->fence_ptr);
}

void OpenGL::VKScheduler::process_flush_mapped_buffer_range_command(OpenGL::FlushMappedBufferRangeCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_get_buffer_sub_data_command(OpenGL::GetBufferSubDataCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_get_compressed_tex_image_command(OpenGL::GetCompressedTexImageCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_get_texture_image_command(OpenGL::GetTextureImageCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_map_buffer_command(OpenGL::MapBufferCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_multi_draw_arrays_command(OpenGL::MultiDrawArraysCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_multi_draw_elements_command(OpenGL::MultiDrawElementsCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_present_command(OpenGL::PresentCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* TODO: Is it 100% OK swapchain reference is initialized from a ToT marker here? */
    auto                              backend_frame_graph_ptr = m_backend_ptr->get_frame_graph_ptr();
    OpenGL::VKFrameGraphNodeUniquePtr node_ptr;

    /* 1. Spawn the node */
    {
        node_ptr = OpenGL::VKNodes::PresentSwapchainImage::create(m_frontend_ptr,
                                                                  m_backend_ptr);
    }

    /* 2. Submit the node to frame graph manager. */
    backend_frame_graph_ptr->add_node(std::move(node_ptr) );
}

void OpenGL::VKScheduler::process_read_pixels_command(std::unique_ptr<OpenGL::ReadPixelsCommand> in_command_ptr)
{
    const auto result = in_command_ptr->result;
    const auto count = in_command_ptr->width * in_command_ptr->height;
    auto graph = m_backend_ptr->get_frame_graph_ptr();
    graph->add_node(VKFrameGraphNodeUniquePtr(new VKNodes::ReadPixels(m_frontend_ptr, m_backend_ptr, std::move(in_command_ptr)),
        std::default_delete<IVKFrameGraphNode>()));
    graph->execute(true, nullptr);
    if (result->texel_size && result->staging) {
        result->bytes.resize(count * result->texel_size);
        result->success = result->staging->read(0, result->bytes.size(), result->bytes.data());
    }
    result->staging.reset();
}

void OpenGL::VKScheduler::process_tex_image_1D_command(OpenGL::TexImage1DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_tex_image_2D_command(OpenGL::TexImage2DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_tex_image_3D_command(OpenGL::TexImage3DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_tex_sub_image_1D_command(OpenGL::TexSubImage1DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_tex_sub_image_2D_command(OpenGL::TexSubImage2DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_tex_sub_image_3D_command(OpenGL::TexSubImage3DCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_generate_mipmap_command(OpenGL::GenerateMipmapCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_unmap_buffer_command(OpenGL::UnmapBufferCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::process_validate_program_command(OpenGL::ValidateProgramCommand* in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKScheduler::submit(OpenGL::CommandBaseUniquePtr in_command_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* NOTE: This entrypoint is called from application thread. */
    vkgl_assert(m_command_ring_buffer_ptr != nullptr);

    m_command_ring_buffer_ptr->stash(std::move(in_command_ptr) );
}
