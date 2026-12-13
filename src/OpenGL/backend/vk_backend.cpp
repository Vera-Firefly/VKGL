/* VKGL (c) 2018 Dominik Witczak
 *
 * This code is licensed under MIT license (see LICENSE.txt for details)
 */
#include "Anvil/include/misc/device_create_info.h"
#include "Anvil/include/misc/buffer_create_info.h"
#include "Anvil/include/misc/image_create_info.h"
#include "Anvil/include/misc/memory_allocator.h"
#include "Anvil/include/wrappers/device.h"
#include "Anvil/include/wrappers/instance.h"
#include "Anvil/include/wrappers/buffer.h"
#include "Anvil/include/wrappers/command_buffer.h"
#include "Anvil/include/wrappers/image.h"
#include "Anvil/include/misc/formats.h"
#include "Common/logger.h"
#include "Common/macros.h"
#include "OpenGL/types.h"
#include "OpenGL/converters.h"
#include "OpenGL/backend/thread_pool.h"
#include "OpenGL/backend/vk_backend.h"
#include "OpenGL/backend/vk_depth_mipmap.h"
#include "OpenGL/backend/vk_framebuffer_manager.h"
#include "OpenGL/backend/vk_gfx_pipeline_manager.h"
#include "OpenGL/backend/vk_renderpass_manager.h"
#include "OpenGL/backend/vk_scheduler.h"
#include "OpenGL/backend/vk_spirv_manager.h"
#include "OpenGL/backend/vk_utils.h"
#include "OpenGL/frontend/gl_buffer_manager.h"
#include "OpenGL/frontend/gl_program_manager.h"
#include "OpenGL/frontend/gl_shader_manager.h"
#include "OpenGL/frontend/gl_texture_manager.h"
#include "OpenGL/frontend/gl_renderbuffer_manager.h"
#include "OpenGL/frontend/gl_state_manager.h"
#include "OpenGL/frontend/gl_limits.h"
#include "OpenGL/utils_enum.h"
#include "OpenGL/texture_upload.h"
#include "OpenGL/pixel_readback.h"
#include "OpenGL/uniform_data.h"
#include "OpenGL/perf_scope.h"
#include "Anvil/include/wrappers/queue.h"
//#include "WGL/context.h"
#include <sstream>

/* TODO: Touching heap memory is awful, but right now this happens in every command handler because
 *       command processing happens in scheduler's thread to ensure the app never gets blocked by VKGL.
 *
 *       A custom memory allocator relying on preallocated memory chunks should be fit in here, instead
 *       of the ugly new invocations.
 *
 *       What we do in here will work for a PoC but is expected to be one of the major bottlenecks in the
 *       near future.
 */
#ifdef min
    #undef min
#endif

OpenGL::VKBackend::VKBackend(const VKGL::IWSIContext* in_wsi_context_ptr)
    :m_frontend_ptr   (nullptr),
     m_wsi_context_ptr(in_wsi_context_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_assert(m_wsi_context_ptr != nullptr);
}

OpenGL::VKBackend::~VKBackend()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* Make sure to release the scheduler before we go ahead and destroy core VK objects. */
    m_scheduler_ptr.reset();

    /* Flush the frame graph and CPU-wait till it finishes executing GPU-side before proceeding with deinitialization */
    if (m_frame_graph_ptr)
    {
        m_frame_graph_ptr->execute(true,
                                   nullptr); /* in_opt_fence_ptr */
    }

    m_frame_graph_ptr.reset();

    /* It should be safe to destroy remaining objects at this point */
    m_thread_pool_ptr.reset         ();
    m_spirv_manager_ptr.reset       ();
    m_buffer_manager_ptr.reset      ();
    m_format_manager_ptr.reset      ();
    m_framebuffer_manager_ptr.reset ();
    m_gfx_pipeline_manager_ptr.reset();
    m_image_manager_ptr.reset       ();
    m_depth_mipmap_pipelines.clear();
    m_mem_allocator_ptr.reset       ();
    m_renderpass_manager_ptr.reset  ();
    m_swapchain_manager_ptr.reset   ();

    m_device_ptr.reset  ();
    m_instance_ptr.reset();
}

void OpenGL::VKBackend::release_frontend_references()
{
    m_scheduler_ptr.reset();
    if (m_frame_graph_ptr) m_frame_graph_ptr->execute(true, nullptr);
    m_frame_graph_ptr.reset();
    m_thread_pool_ptr.reset();
    if (m_spirv_manager_ptr) m_spirv_manager_ptr->release_frontend_references();
}

void OpenGL::VKBackend::buffer_data(const GLuint&     in_id,
                                    const GLsizeiptr& in_size,
                                    const void*       in_data_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    m_mapped_buffers.erase(in_id);
    m_buffer_shadow.allocate(in_id, static_cast<size_t>(in_size), in_data_ptr);
    m_frontend_ptr->get_buffer_manager_ptr()->set_mapping(in_id, nullptr, 0, 0, BufferAccess::Read_Write, 0);

    // Empty stores are legal in GL, but Vulkan buffers must have nonzero size.
    if (in_size == 0)
    {
        return;
    }
    
    OpenGL::DataUniquePtr data_ptr(nullptr,
                                   [](void* in_ptr){if (in_ptr != nullptr) { delete [] reinterpret_cast<unsigned char*>(in_ptr);} });

    /* 1. Copy user-specified data to a temporary mem block */
    if (in_data_ptr != nullptr)
    {
        data_ptr.reset(reinterpret_cast<void*>(new unsigned char[in_size]) );
        vkgl_assert(data_ptr != nullptr);

        memcpy(data_ptr.get(),
               in_data_ptr,
               in_size);
    }
    /* 2. Grab the buffer reference. */
    auto buffer_reference_ptr = m_frontend_ptr->get_buffer_manager_ptr()->acquire_current_latest_snapshot_reference(in_id);

    vkgl_assert(buffer_reference_ptr != nullptr);

    /* 3. Spawn the command container .. */
    OpenGL::CommandBaseUniquePtr cmd_ptr(new OpenGL::BufferDataCommand(std::move(buffer_reference_ptr),
                                                                       std::move(data_ptr),
                                                                       in_size),
                                         std::default_delete<OpenGL::CommandBase>() );

    vkgl_assert(cmd_ptr != nullptr);

    m_scheduler_ptr->submit(std::move(cmd_ptr) );
}

void OpenGL::VKBackend::buffer_sub_data(const GLuint&     in_id,
                                        const GLsizeiptr& in_start_offset,
                                        const GLsizeiptr& in_size,
                                        const void*       in_data_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    m_buffer_shadow.write(in_id, static_cast<size_t>(in_start_offset), static_cast<size_t>(in_size), in_data_ptr);
    
    OpenGL::DataUniquePtr data_ptr(nullptr,
                                   [](void* in_ptr){if (in_ptr != nullptr) { delete [] reinterpret_cast<unsigned char*>(in_ptr);} });

    /* 1. Copy user-specified data to a temporary mem block */
    vkgl_assert(in_data_ptr != nullptr);

    data_ptr.reset(reinterpret_cast<void*>(new unsigned char[in_size]) );
    vkgl_assert(data_ptr != nullptr);

    memcpy(data_ptr.get(),
           in_data_ptr,
           in_size);

    /* 2. Grab the buffer reference. */
    auto buffer_reference_ptr = m_frontend_ptr->get_buffer_manager_ptr()->acquire_current_latest_snapshot_reference(in_id);

    vkgl_assert(buffer_reference_ptr != nullptr);

    /* 3. Spawn the command container .. */
    OpenGL::CommandBaseUniquePtr cmd_ptr(new OpenGL::BufferSubDataCommand(std::move(buffer_reference_ptr),
                                                                          std::move(data_ptr),
                                                                          in_size,
                                                                          in_start_offset),
                                         std::default_delete<OpenGL::CommandBase>() );

    vkgl_assert(cmd_ptr != nullptr);

    m_scheduler_ptr->submit(std::move(cmd_ptr) );
}

void OpenGL::VKBackend::clear(const OpenGL::ClearBufferBits& in_buffers_to_clear)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto context_state_reference_ptr = m_frontend_ptr->get_state_manager_ptr()->acquire_current_latest_snapshot_reference();

    OpenGL::CommandBaseUniquePtr cmd_ptr(new OpenGL::ClearCommand(in_buffers_to_clear,
                                                                  std::move(context_state_reference_ptr) ),
                                         std::default_delete<OpenGL::CommandBase>() );

    vkgl_assert(cmd_ptr != nullptr);

    m_scheduler_ptr->submit(std::move(cmd_ptr) );
}

void OpenGL::VKBackend::compile_shader(const GLuint& in_id)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto        frontend_shader_manager_ptr = m_frontend_ptr->get_shader_manager_ptr();
    const char* shader_glsl                 = nullptr;
    SPIRVBlobID spirv_blob_id               = UINT32_MAX;

    /* 1. Grab the shader reference. */
    auto shader_reference_ptr = m_frontend_ptr->get_shader_manager_ptr()->acquire_current_latest_snapshot_reference(in_id);
    vkgl_assert(shader_reference_ptr != nullptr);

    /* 2. Retrieve GLSL associated with the shader and:
     *
     * a) Schedule compilation, if no GLSL->SPIR-V conversion has already been initiated.
     * b) Assign corresponding SPIR-V blob ID to the frontend's shader object otherwise.
     */
    const auto time_marker = shader_reference_ptr->get_payload().time_marker;

    if (!frontend_shader_manager_ptr->get_shader_glsl(in_id,
                                                     &time_marker,
                                                     &shader_glsl) )
    {
        vkgl_assert_fail();

        goto end;
    }

    if (!m_spirv_manager_ptr->get_spirv_blob_id_for_glsl(shader_glsl,
                                                        &spirv_blob_id) )
    {
        /* a) */
        OpenGL::ShaderType shader_type  = OpenGL::ShaderType::Unknown;

        if (!frontend_shader_manager_ptr->get_shader_type(in_id,
                                                         &time_marker,
                                                         &shader_type) )
        {
            vkgl_assert_fail();

            goto end;
        }

        spirv_blob_id = m_spirv_manager_ptr->register_shader(shader_type,
                                                             shader_glsl);
    }
    else
    {
        /* b) - nop */
    }

    frontend_shader_manager_ptr->set_shader_backend_spirv_blob_id(in_id,
                                                                 &time_marker,
                                                                  spirv_blob_id);

end:
    ;
}

void OpenGL::VKBackend::compressed_tex_image_1d(const GLuint&                 in_id,
                                                const GLint&                  in_level,
                                                const OpenGL::InternalFormat& in_internalformat,
                                                const GLsizei                 in_width,
                                                const GLint                   in_border,
                                                const GLsizei                 in_image_size,
                                                const void*                   in_data)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKBackend::compressed_tex_image_2d(const GLuint&                 in_id,
                                                const GLint&                  in_level,
                                                const OpenGL::InternalFormat& in_internalformat,
                                                const GLsizei&                in_width,
                                                const GLsizei&                in_height,
                                                const GLint&                  in_border,
                                                const GLsizei&                in_image_size,
                                                const void*                   in_data)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKBackend::compressed_tex_image_3d(const GLuint&                 in_id,
                                                const GLint&                  in_level,
                                                const OpenGL::InternalFormat& in_internalformat,
                                                const GLsizei&                in_width,
                                                const GLsizei&                in_height,
                                                const GLsizei&                in_depth,
                                                const GLint&                  in_border,
                                                const GLsizei&                in_image_size,
                                                const void*                   in_data)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKBackend::compressed_tex_sub_image_1d(const GLuint&              in_id,
                                                    const GLint&               in_level,
                                                    const GLint&               in_xoffset,
                                                    const GLsizei&             in_width,
                                                    const OpenGL::PixelFormat& in_format,
                                                    const GLsizei&             in_image_size,
                                                    const void*                in_data)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKBackend::compressed_tex_sub_image_2d(const GLuint&              in_id,
                                                    const GLint&               in_level,
                                                    const GLint&               in_xoffset,
                                                    const GLint&               in_yoffset,
                                                    const GLsizei&             in_width,
                                                    const GLsizei&             in_height,
                                                    const OpenGL::PixelFormat& in_format,
                                                    const GLsizei&             in_image_size,
                                                    const void*                in_data)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKBackend::compressed_tex_sub_image_3d(const GLuint&              in_id,
                                                    const GLint&               in_level,
                                                    const GLint&               in_xoffset,
                                                    const GLint&               in_yoffset,
                                                    const GLint&               in_zoffset,
                                                    const GLsizei&             in_width,
                                                    const GLsizei&             in_height,
                                                    const GLsizei&             in_depth,
                                                    const OpenGL::PixelFormat& in_format,
                                                    const GLsizei&             in_image_size,
                                                    const void*                in_data)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKBackend::copy_buffer_sub_data(const GLuint&     in_read_buffer_id,
                                             const GLuint&     in_write_buffer_id,
                                             const GLintptr&   in_read_offset,
                                             const GLintptr&   in_write_offset,
                                             const GLsizeiptr& in_size)
{
    FUN_ENTRY(DEBUG_DEPTH);
    auto manager = m_frontend_ptr->get_buffer_manager_ptr();
    auto state = m_frontend_ptr->get_state_manager_ptr();
    if (!in_read_buffer_id || !in_write_buffer_id) { state->set_error(ErrorCode::Invalid_Operation); return; }
    const auto read_size = manager->get_buffer_size(in_read_buffer_id, nullptr);
    const auto write_size = manager->get_buffer_size(in_write_buffer_id, nullptr);
    if (in_size < 0 || in_read_offset < 0 || in_write_offset < 0 ||
        uint64_t(in_read_offset) > read_size || uint64_t(in_size) > read_size - uint64_t(in_read_offset) ||
        uint64_t(in_write_offset) > write_size || uint64_t(in_size) > write_size - uint64_t(in_write_offset)) {
        state->set_error(ErrorCode::Invalid_Value); return;
    }
    if (in_read_buffer_id == in_write_buffer_id && in_size &&
        uint64_t(std::max(in_read_offset, in_write_offset) - std::min(in_read_offset, in_write_offset)) < uint64_t(in_size)) {
        state->set_error(ErrorCode::Invalid_Value); return;
    }
    if (!in_size) return;
    m_buffer_shadow.erase(in_write_buffer_id);
    m_scheduler_ptr->submit(CommandBaseUniquePtr(new CopyBufferSubDataCommand(
        manager->acquire_current_latest_snapshot_reference(in_read_buffer_id), in_read_offset, in_size,
        manager->acquire_current_latest_snapshot_reference(in_write_buffer_id), in_write_offset),
        std::default_delete<CommandBase>()));
}

void OpenGL::VKBackend::copy_tex_image_1d(const GLuint&                 in_id,
                                          const GLint                   in_level,
                                          const OpenGL::InternalFormat& in_internalformat,
                                          const GLint&                  in_x,
                                          const GLint&                  in_y,
                                          const GLsizei&                in_width,
                                          const GLint&                  in_border)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKBackend::copy_tex_image_2d(const GLuint&                 in_id,
                                          const GLint&                  in_level,
                                          const OpenGL::InternalFormat& in_internalformat,
                                          const GLint&                  in_x,
                                          const GLint&                  in_y,
                                          const GLsizei&                in_width,
                                          const GLsizei&                in_height,
                                          const GLint&                  in_border)
{
    FUN_ENTRY(DEBUG_DEPTH);
    copy_tex_sub_image_2d(in_id, in_level, 0, 0, in_x, in_y, in_width, in_height);
}

void OpenGL::VKBackend::copy_tex_sub_image_1d(const GLuint&  in_id,
                                              const GLint&   in_level,
                                              const GLint&   in_xoffset,
                                              const GLint&   in_x,
                                              const GLint&   in_y,
                                              const GLsizei& in_width)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKBackend::copy_tex_sub_image_2d(const GLuint&  in_id,
                                              const GLint&   in_level,
                                              const GLint&   in_xoffset,
                                              const GLint&   in_yoffset,
                                              const GLint&   in_x,
                                              const GLint&   in_y,
                                              const GLsizei& in_width,
                                              const GLsizei& in_height)
{
    FUN_ENTRY(DEBUG_DEPTH);
    auto state = m_frontend_ptr->get_state_manager_ptr();
    auto textures = m_frontend_ptr->get_texture_manager_ptr();
    uint32_t layers = 0;
    const std::vector<TextureMipStateUniquePtr>* mips = nullptr;
    if (in_level < 0 || in_width < 0 || in_height < 0 || in_xoffset < 0 || in_yoffset < 0 ||
        int64_t(in_x) + in_width > INT32_MAX || int64_t(in_y) + in_height > INT32_MAX) {
        state->set_error(ErrorCode::Invalid_Value); return;
    }
    if (!textures->get_texture_mip_state_ptr(in_id, nullptr, &layers, &mips) || !mips ||
        uint32_t(in_level) >= mips->size() || !mips->at(in_level) ||
        uint64_t(in_xoffset) + in_width > mips->at(in_level)->width ||
        uint64_t(in_yoffset) + in_height > mips->at(in_level)->height) {
        state->set_error(ErrorCode::Invalid_Value); return;
    }
    if (!in_width || !in_height) return;
    auto texture = textures->acquire_current_latest_snapshot_reference(in_id);
    auto command = new CopyTexSubImage2DCommand(in_height, in_level, ReadBuffer::Unknown, std::move(texture),
        in_width, in_xoffset, in_yoffset, in_x, in_y);
    command->state = state->acquire_current_latest_snapshot_reference();
    m_scheduler_ptr->submit(CommandBaseUniquePtr(command, std::default_delete<CommandBase>()));
}

void OpenGL::VKBackend::copy_tex_sub_image_3d(const GLuint&  in_id,
                                              const GLint&   in_level,
                                              const GLint&   in_xoffset,
                                              const GLint&   in_yoffset,
                                              const GLint&   in_zoffset,
                                              const GLint&   in_x,
                                              const GLint&   in_y,
                                              const GLsizei& in_width,
                                              const GLsizei& in_height)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

OpenGL::VKBackendUniquePtr OpenGL::VKBackend::create(const VKGL::IWSIContext* in_wsi_context_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    OpenGL::VKBackendUniquePtr result_ptr;

    result_ptr.reset(new OpenGL::VKBackend(in_wsi_context_ptr) );

    if (result_ptr != nullptr)
    {
        if (!result_ptr->init() )
        {
            result_ptr.reset();
        }
    }

    return result_ptr;
}

void OpenGL::VKBackend::draw_arrays(const OpenGL::DrawCallMode& in_mode,
                                    const GLint&                in_first,
                                    const GLsizei&              in_count)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* 1. Grab a snapshot of current context's state.
     *
     *    Context state holds so-called proxy references. Convert those we're going to need to be able to use into
     *    actual refs.
     **/
    auto state_manager_ptr   = m_frontend_ptr->get_state_manager_ptr();
    auto state_reference_ptr = state_manager_ptr->acquire_draw_snapshot_reference();

    vkgl_assert(state_reference_ptr != nullptr);

    auto state_binding_references_ptr = OpenGL::VKUtils::create_gl_context_state_binding_references(m_frontend_ptr,
                                                                                                    state_reference_ptr.get() );

    vkgl_assert(state_binding_references_ptr != nullptr);

    {
        const auto& program_payload = state_binding_references_ptr->program_payload;
        SPIRVBlobID 						spirv_id 							= UINT_MAX;
        vkgl_assert(m_spirv_manager_ptr != nullptr);
        m_spirv_manager_ptr->get_spirv_blob_id_for_program_reference(program_payload.id,
        																		program_payload.time_marker,
        																		&spirv_id);
        vkgl_assert(spirv_id != UINT_MAX);
        
        if (!update_texture_reference_for_uniform_resources(spirv_id, state_manager_ptr->get_state(state_reference_ptr->get_payload().time_marker), state_binding_references_ptr.get()))
        {
            return;
        }
    }
    
    /* 2. Spawn the command container .. */
    OpenGL::CommandBaseUniquePtr cmd_ptr(new OpenGL::DrawArraysCommand(in_count,
                                                                       in_first,
                                                                       in_mode,
                                                                       std::move(state_reference_ptr),
                                                                       std::move(state_binding_references_ptr) ),
                                         std::default_delete<OpenGL::CommandBase>() );

    vkgl_assert(cmd_ptr != nullptr);

    /* 2. Submit the command */
    m_scheduler_ptr->submit(std::move(cmd_ptr) );
}

void OpenGL::VKBackend::draw_elements(const OpenGL::DrawCallMode&      in_mode,
                                      const GLsizei&                   in_count,
                                      const OpenGL::DrawCallIndexType& in_type,
                                      const void*                      in_indices, GLint base_vertex, GLsizei instances)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* 1. Grab a snapshot of current context's state.
     *
     *    Context state holds so-called proxy references. Convert those we're going to need to be able to use into
     *    actual refs.
     **/
    auto state_manager_ptr   = m_frontend_ptr->get_state_manager_ptr                       ();
    auto state_reference_ptr = state_manager_ptr->acquire_draw_snapshot_reference();

    vkgl_assert(state_reference_ptr != nullptr);

    auto state_binding_references_ptr = OpenGL::VKUtils::create_gl_context_state_binding_references(m_frontend_ptr,
                                                                                                    state_reference_ptr.get() );

    vkgl_assert(state_binding_references_ptr != nullptr);

	{
        const auto& program_payload = state_binding_references_ptr->program_payload;
        SPIRVBlobID 						spirv_id 							= UINT_MAX;
        vkgl_assert(m_spirv_manager_ptr != nullptr);
        m_spirv_manager_ptr->get_spirv_blob_id_for_program_reference(program_payload.id,
        																		program_payload.time_marker,
        																		&spirv_id);
        vkgl_assert(spirv_id != UINT_MAX);
        
        if (!update_texture_reference_for_uniform_resources(spirv_id, state_manager_ptr->get_state(state_reference_ptr->get_payload().time_marker), state_binding_references_ptr.get()))
        {
            return;
        }
    }

    /* 2. Spawn the command container ..
     *
     * NOTE: in_indices is ALWAYS an offset in GL 3.2: See chapter 2.9.7. Array Indices in Buffer Objects
     */
    OpenGL::CommandBaseUniquePtr cmd_ptr(new OpenGL::DrawElementsCommand(in_count,
                                                                         static_cast<uint32_t>(reinterpret_cast<intptr_t>(in_indices) ),
                                                                         in_mode,
                                                                         std::move(state_reference_ptr),
                                                                         std::move(state_binding_references_ptr),
                                                                         in_type, base_vertex, instances),
                                         std::default_delete<OpenGL::CommandBase>() );

    vkgl_assert(cmd_ptr != nullptr);

    /* 2. Submit the command */
    m_scheduler_ptr->submit(std::move(cmd_ptr) );
}

void OpenGL::VKBackend::draw_range_elements(const OpenGL::DrawCallMode&      in_mode,
                                            const GLuint&                    in_start,
                                            const GLuint&                    in_end,
                                            const GLsizei&                   in_count,
                                            const OpenGL::DrawCallIndexType& in_type,
                                            const void*                      in_indices)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKBackend::finish()
{
    FUN_ENTRY(DEBUG_DEPTH);
    PerfScope profile("frontend_finish", &m_profile_finish_ms);
    if (!m_scheduler_ptr) return; // Context construction may have failed.
    
    OpenGL::CommandBaseUniquePtr cmd_ptr  (nullptr,
                                           std::default_delete<OpenGL::CommandBase>() );
    VKGL::FenceUniquePtr         fence_ptr(nullptr,
                                           std::default_delete<VKGL::Fence>() );

    /* Instantiate a fence we're going to use for app thread<->backend thread sync purposes */
    fence_ptr.reset(new VKGL::Fence() );
    vkgl_assert(fence_ptr != nullptr);

    /* Spawn the command container .. */
    cmd_ptr.reset(new OpenGL::FinishCommand(fence_ptr.get() ));
    vkgl_assert(cmd_ptr != nullptr);

    m_scheduler_ptr->submit(std::move(cmd_ptr) );

    /* Block until the scheduler finishes GPU-side execution. */
    uint32_t seconds = 0;
    while (!fence_ptr->wait_with_timeout(std::chrono::milliseconds(1000))) {
        ++seconds;
        if ((seconds & (seconds - 1)) == 0)
            fprintf(stderr, "[VKGL wait] operation=frontend_finish elapsed_s=%u\n", seconds);
    }
}

void OpenGL::VKBackend::blit_framebuffer(const int32_t* source, const int32_t* destination,
                                        BlitMaskBits mask, BlitFilter filter)
{
    auto snapshot = m_frontend_ptr->get_state_manager_ptr()->acquire_current_latest_snapshot_reference();
    m_scheduler_ptr->submit(CommandBaseUniquePtr(new BlitFramebufferCommand(std::move(snapshot), source, destination, mask, filter),
        std::default_delete<CommandBase>()));
}

void OpenGL::VKBackend::fence_sync(std::shared_ptr<SyncObject> sync)
{
    m_scheduler_ptr->submit(CommandBaseUniquePtr(new FenceSyncCommand(std::move(sync)),
        std::default_delete<CommandBase>()));
}

void OpenGL::VKBackend::flush(VKGL::Fence* in_opt_fence_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* Spawn the command container .. */
    OpenGL::CommandBaseUniquePtr cmd_ptr(new OpenGL::FlushCommand(in_opt_fence_ptr),
                                         std::default_delete<OpenGL::CommandBase>() );

    vkgl_assert(cmd_ptr != nullptr);

    m_scheduler_ptr->submit(std::move(cmd_ptr) );
}

void OpenGL::VKBackend::flush_mapped_buffer_range(const GLuint&     in_id,
                                                  const GLintptr&   in_offset,
                                                  const GLsizeiptr& in_length)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto it = m_mapped_buffers.find(in_id);
    if (it == m_mapped_buffers.end() || !(it->second.flags & GL_MAP_FLUSH_EXPLICIT_BIT)) {
        m_frontend_ptr->get_state_manager_ptr()->set_error(ErrorCode::Invalid_Operation); return;
    }
    auto& mapping = it->second;
    if (in_offset < 0 || in_length < 0 || uint64_t(in_offset) > mapping.bytes.size() ||
        uint64_t(in_length) > mapping.bytes.size() - uint64_t(in_offset)) {
        m_frontend_ptr->get_state_manager_ptr()->set_error(ErrorCode::Invalid_Value); return;
    }
    if (in_length) buffer_sub_data(in_id, mapping.offset + in_offset, in_length, mapping.bytes.data() + in_offset);
}

void OpenGL::VKBackend::get_buffer_sub_data(const GLuint&     in_id,
                                            const GLintptr&   in_offset,
                                            const GLsizeiptr& in_size,
                                            void*             out_data_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto* manager = m_frontend_ptr->get_buffer_manager_ptr();
    const auto size = manager->get_buffer_size(in_id, nullptr);
    if (in_offset < 0 || in_size < 0 || uint64_t(in_offset) > size || uint64_t(in_size) > size - uint64_t(in_offset)) {
        m_frontend_ptr->get_state_manager_ptr()->set_error(ErrorCode::Invalid_Value); return;
    }
    if (manager->get_buffer_map_pointer(in_id, nullptr)) {
        m_frontend_ptr->get_state_manager_ptr()->set_error(ErrorCode::Invalid_Operation); return;
    }
    if (!in_size) return;
    finish();
    auto frontend = manager->acquire_current_latest_snapshot_reference(in_id);
    const auto& payload = frontend->get_payload();
    auto backend = m_buffer_manager_ptr->acquire_object(payload.id, payload.object_creation_time, payload.time_marker);
    if (!backend || !backend->get_payload().buffer_ptr->read(in_offset, in_size, out_data_ptr,
            m_device_ptr->get_queue(Anvil::QueueFamilyType::UNIVERSAL, 0)))
        m_frontend_ptr->get_state_manager_ptr()->set_error(ErrorCode::Out_Of_Memory);
}

void OpenGL::VKBackend::get_capability(const OpenGL::BackendCapability&  in_capability,
                                       const OpenGL::GetSetArgumentType& in_arg_type,
                                       const uint32_t&                   in_n_vals,
                                       void*                             out_result_ptr) const
{
    const auto cap_iterator = m_capabilities.find(in_capability);

    if (cap_iterator == m_capabilities.end() )
    {
        vkgl_assert(cap_iterator != m_capabilities.end() );

        goto end;
    }

    if (cap_iterator->second.n_vals < in_n_vals)
    {
        vkgl_assert(cap_iterator->second.n_vals >= in_n_vals);

        goto end;
    }

    OpenGL::Converters::convert(cap_iterator->second.data_type,
                                cap_iterator->second.data.u32,
                                cap_iterator->second.n_vals,
                                in_arg_type,
                                out_result_ptr);

end:
    ;
}

void OpenGL::VKBackend::get_compressed_tex_image(const GLuint& in_id,
                                                 const GLint&  in_level,
                                                 void*         in_img)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKBackend::get_texture_image(const GLuint&              in_id,
                                          const uint32_t&            in_level,
                                          const OpenGL::PixelFormat& in_format,
                                          const OpenGL::PixelType&   in_type,
                                          void*                      out_pixels_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

bool OpenGL::VKBackend::init()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    bool result = false;

    /* Init low-level Vulkan guts provider facility first.. */
    if (!init_anvil() )
    {
        vkgl_assert_fail();

        goto end;
    }

    /* Init all the caps we expose to the frontend .. */
    if (!init_capabilities() )
    {
        vkgl_assert_fail();

        goto end;
    }

    /* Init various object managers .. */
    m_framebuffer_manager_ptr = OpenGL::VKFramebufferManager::create(this);

    if (m_framebuffer_manager_ptr == nullptr)
    {
        vkgl_assert(m_framebuffer_manager_ptr != nullptr);

        goto end;
    }

    m_renderpass_manager_ptr = OpenGL::VKRenderpassManager::create(this);

    if (m_renderpass_manager_ptr == nullptr)
    {
        vkgl_assert(m_renderpass_manager_ptr != nullptr);

        goto end;
    }

    m_swapchain_manager_ptr = OpenGL::VKSwapchainManager::create(this,
                                                                 2, /* in_n_swapchain_images - by GL's design */
                                                                 m_wsi_context_ptr->get_pixel_format_requirements() );

    if (m_swapchain_manager_ptr == nullptr)
    {
        vkgl_assert(m_swapchain_manager_ptr != nullptr);

        goto end;
    }
    
    m_format_manager_ptr = OpenGL::VKFormatManager::create(dynamic_cast<Anvil::SGPUDevice*>(get_device_ptr()) );

    if (m_format_manager_ptr == nullptr)
    {
        vkgl_assert(m_format_manager_ptr != nullptr);

        goto end;
    }

    m_mem_allocator_ptr = Anvil::MemoryAllocator::create_vma(m_device_ptr.get() );

    if (m_mem_allocator_ptr == nullptr)
    {
        vkgl_assert(m_mem_allocator_ptr != nullptr);

        goto end;
    }

    m_thread_pool_ptr = OpenGL::ThreadPool::create();

    if (m_thread_pool_ptr == nullptr)
    {
        vkgl_assert(m_thread_pool_ptr != nullptr);

        goto end;
    }

    /* NOTE: We postpone creation of SPIR-V manager, frame graph and scheduler to set_frontend_callback(), since we need to be able to pass
     *       a ptr to the frontend at scheduler creation time. However, in order to create the frontend, backend
     *       instance need to be specified.
     */

    /* All done */
    result = true;
end:
    return result;
}

bool OpenGL::VKBackend::init_anvil()
{
    FUN_ENTRY(DEBUG_DEPTH);

    #if defined(__ANDROID__)
    Anvil::CommandBufferBase::disable_comand_stashing();
    #endif
    
    const Anvil::PhysicalDevice* physical_device_ptr = nullptr;
    bool                         result              = false;

    /* Create a Vulkan instance. */
    {
        auto create_info_ptr = Anvil::InstanceCreateInfo::create("VKGL",
                                                                 "VKGL",
        #if defined(_DEBUG) && !defined(__ANDROID__)
                                                                 std::bind(&OpenGL::VKBackend::on_debug_callback_received,
                                                                           this,
                                                                           std::placeholders::_1,
                                                                           std::placeholders::_2),
        #else
                                                                 Anvil::DebugCallbackFunction(),
        #endif
                                                                 true); /* in_mt_safe */

        m_instance_ptr = Anvil::Instance::create(std::move(create_info_ptr) );
    }

    if (m_instance_ptr == nullptr)
    {
        vkgl_assert(m_instance_ptr != nullptr);

        goto end;
    }

    if (m_instance_ptr->get_n_physical_devices() == 0)
    {
        goto end;
    }
    /* Pick the zerorth physical device reported. */
    physical_device_ptr = m_instance_ptr->get_physical_device(0);

    /* Create a Vulkan device */
    {
        Anvil::DeviceExtensionConfiguration dev_exts;

        {
            /* VK_KHR_maintenance1 is required for viewport origin flipping */
            dev_exts.extension_status[VK_KHR_MAINTENANCE1_EXTENSION_NAME] = Anvil::ExtensionAvailability::REQUIRE;
        }

        auto create_info_ptr = Anvil::DeviceCreateInfo::create_sgpu(physical_device_ptr,
                                                                    true, /* in_enable_shader_module_cache */
                                                                    dev_exts,
                                                                    std::vector<std::string>(),
                                                                    Anvil::CommandPoolCreateFlagBits::CREATE_RESET_COMMAND_BUFFER_BIT,
                                                                    true); /* in_mt_safe */

        m_device_ptr = Anvil::SGPUDevice::create(std::move(create_info_ptr) );
    }

    if (m_device_ptr == nullptr)
    {
        vkgl_assert(m_device_ptr != nullptr);

        goto end;
    }

    result = true;
end:
    return result;
}

bool OpenGL::VKBackend::init_capabilities()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* NOTE: Taken from GL 3.2 spec */
    const float    min_aliased_line_width_range[2]                   = {1.0f, 1.0f};
    const auto     min_max_3d_texture_size                           = 256;
    const auto     min_max_array_texture_layers                      = 256;
    const auto     min_max_clip_distances                            = 8;
    const auto     min_max_color_attachments                         = 8;
    const auto     min_max_color_texture_samples                     = 1;
    const auto     min_max_combined_texture_image_units              = 48;
    const auto     min_max_combined_uniform_blocks                   = 36;
    const auto     min_max_cube_map_texture_size                     = 1024;
    const auto     min_max_depth_texture_samples                     = 1;
    const auto     min_max_draw_buffers                              = 8;
    const auto     min_max_fragment_input_components                 = 128;
    const auto     min_max_fragment_uniform_blocks                   = 12;
    const auto     min_max_fragment_uniform_components               = 1024;
    const auto     min_max_geometry_input_components                 = 64;
    const auto     min_max_geometry_output_components                = 128;
    const auto     min_max_geometry_output_vertices                  = 256;
    const auto     min_max_geometry_texture_image_units              = 16;
    const auto     min_max_geometry_total_output_components          = 1024;
    const auto     min_max_geometry_uniform_blocks                   = 12;
    const auto     min_max_geometry_uniform_components               = 1024; /* missing in 3.2 and 4.0? */
    const auto     min_max_integer_samples                           = 1;
    const auto     min_max_program_texel_offset                      = 7;
    const auto     min_max_rectangle_texture_size                    = 1024;
    const auto     min_max_renderbuffer_size                         = 1024;
    const auto     min_max_sample_mask_words                         = 1;
    const auto     min_max_samples                                   = 4;
    const auto     min_max_server_wait_timeout                       = 0LL;
    const auto     min_max_texture_buffer_size                       = 65536;
    const auto     min_max_texture_image_units                       = 16;
    const auto     min_max_texture_lod_bias                          = 2.0f;
    const auto     min_max_transform_feedback_buffers                = 4; /* taken from GL 4.0 spec, apparently missing in 3.2 */
    const auto     min_max_transform_feedback_interleaved_components = 64;
    const auto     min_max_transform_feedback_separate_attribs       = 4;
    const auto     min_max_transform_feedback_separate_components    = 4;
    const auto     min_max_uniform_block_size                        = 16384;
    const auto     min_max_uniform_buffer_bindings                   = 36;
    const auto     min_max_varying_components                        = 60;
    const auto     min_max_vertex_attribs                            = 16;
    const auto     min_max_vertex_output_components                  = 64;
    const auto     min_max_vertex_texture_image_units                = 16;
    const auto     min_max_vertex_uniform_blocks                     = 12;
    const auto     min_max_vertex_uniform_components                 = 1024;
    const auto     max_min_program_texel_offset                      = -8;
    const auto     min_point_size_granularity                        = 0.0f; /* as per 3.4 */
    const float    min_point_size_range[2]                           = {1.0f, 1.0f};
    const auto     min_query_counter_bits                            = 0; /* as per 6.1.6 */
    const float    min_smooth_line_width_range                   [2] = {1.0f, 1.0f};
    const auto     min_subpixel_bits                                 = 4;
    const auto     min_max_combined_fragment_uniform_components      = sizeof(uint32_t) / (min_max_fragment_uniform_blocks * min_max_uniform_block_size + min_max_fragment_uniform_components);
    const auto     min_max_combined_geometry_uniform_components      = sizeof(uint32_t) / (min_max_geometry_uniform_blocks * min_max_uniform_block_size + min_max_geometry_uniform_components);
    const auto     min_max_combined_vertex_uniform_components        = sizeof(uint32_t) / (min_max_vertex_uniform_blocks   * min_max_uniform_block_size + min_max_vertex_uniform_components);
    const auto     min_max_texture_size                              = 1024;


    const auto&           physical_device_limits                   = m_device_ptr->get_physical_device_properties().core_vk1_0_properties_ptr->limits;
    static const uint32_t max_combined_fragment_uniform_components = physical_device_limits.max_uniform_buffer_range  / sizeof(uint32_t);
    static const uint32_t max_combined_geometry_uniform_components = physical_device_limits.max_uniform_buffer_range  / sizeof(uint32_t);
    static const uint32_t max_combined_vertex_uniform_components   = physical_device_limits.max_uniform_buffer_range  / sizeof(uint32_t);
    static const uint32_t max_texture_buffer_size                  = physical_device_limits.max_texel_buffer_elements; /* worst-case scenario */
    static const uint32_t query_counter_bits                       = 64;
    static const uint32_t uint32_max_u32                           = UINT32_MAX;
    static const uint64_t uint64_max_u64                           = UINT64_MAX;

    /* NOTE: These are examples of over-simpification but should be harmless. */
    static const uint32_t max_fragment_uniform_components          = max_combined_fragment_uniform_components;
    static const uint32_t max_geometry_uniform_components          = max_combined_geometry_uniform_components;
    static const uint32_t max_vertex_uniform_components            = max_combined_vertex_uniform_components;

    /* NOTE: These are arbitrary to an extent. Let's shoot for GL 3.2 core profile min maxes for now. */
    static const uint32_t max_varying_components                        = 60;
    static const uint32_t max_transform_feedback_buffers                = 4; /* NOTE: no min-max defined in GL 3.2 spec? Value comes from 4.0 */
    static const uint32_t max_transform_feedback_interleaved_components = 64;
    static const uint32_t max_transform_feedback_separate_attribs       = 4;
    static const uint32_t max_transform_feedback_separate_components    = 4;

    /* TODO: MS support is not implemented yet so report up to 1 sample for each renderable format. */
    static const uint32_t max_color_texture_samples = 1;
    static const uint32_t max_depth_texture_samples = 1;
    static const uint32_t max_integer_samples       = 1;
    static const uint32_t max_samples               = 1;

    m_capabilities = decltype(m_capabilities)
    {
        {OpenGL::BackendCapability::Aliased_Line_Width_Range,                      CapabilityData( physical_device_limits.line_width_range,                         2)},
        {OpenGL::BackendCapability::Max_3D_Texture_Size,                           CapabilityData(&physical_device_limits.max_image_dimension_3D,                   1)},
        {OpenGL::BackendCapability::Max_Array_Texture_Layers,                      CapabilityData(&physical_device_limits.max_image_array_layers,                   1)},
        {OpenGL::BackendCapability::Max_Clip_Distances,                            CapabilityData(&physical_device_limits.max_clip_distances,                       1)},
        {OpenGL::BackendCapability::Max_Color_Attachments,                         CapabilityData(&physical_device_limits.max_color_attachments,                    1)},
        {OpenGL::BackendCapability::Max_Color_Texture_Samples,                     CapabilityData(&max_color_texture_samples,                                       1)},
        {OpenGL::BackendCapability::Max_Combined_Fragment_Uniform_Components,      CapabilityData(&max_combined_fragment_uniform_components,                        1)},
        {OpenGL::BackendCapability::Max_Combined_Geometry_Uniform_Components,      CapabilityData(&max_combined_geometry_uniform_components,                        1)},
        {OpenGL::BackendCapability::Max_Combined_Texture_Image_Units,              CapabilityData(&physical_device_limits.max_per_stage_descriptor_samplers,        1)},
        {OpenGL::BackendCapability::Max_Combined_Vertex_Uniform_Components,        CapabilityData(&max_combined_vertex_uniform_components,                          1)},
        {OpenGL::BackendCapability::Max_Combined_Uniform_Blocks,                   CapabilityData(&physical_device_limits.max_descriptor_set_uniform_buffers,       1)},
        {OpenGL::BackendCapability::Max_Cube_Map_Texture_Size,                     CapabilityData(&physical_device_limits.max_image_dimension_cube,                 1)},
        {OpenGL::BackendCapability::Max_Depth_Texture_Samples,                     CapabilityData(&max_depth_texture_samples,                                       1)},
        {OpenGL::BackendCapability::Max_Draw_Buffers,                              CapabilityData(&physical_device_limits.max_color_attachments,                    1)},
        {OpenGL::BackendCapability::Max_Elements_Indices,                          CapabilityData(&physical_device_limits.max_draw_indexed_index_value,             1)},
        {OpenGL::BackendCapability::Max_Elements_Vertices,                         CapabilityData(&uint32_max_u32,                                                  1)},
        {OpenGL::BackendCapability::Max_Fragment_Input_Components,                 CapabilityData(&physical_device_limits.max_fragment_input_components,            1)},
        {OpenGL::BackendCapability::Max_Fragment_Uniform_Blocks,                   CapabilityData(&physical_device_limits.max_per_stage_descriptor_uniform_buffers, 1)},
        {OpenGL::BackendCapability::Max_Fragment_Uniform_Components,               CapabilityData(&max_fragment_uniform_components,                                 1)},
        {OpenGL::BackendCapability::Max_Geometry_Input_Components,                 CapabilityData(&physical_device_limits.max_geometry_input_components,            1)},
        {OpenGL::BackendCapability::Max_Geometry_Output_Components,                CapabilityData(&physical_device_limits.max_geometry_output_components,           1)},
        {OpenGL::BackendCapability::Max_Geometry_Output_Vertices,                  CapabilityData(&physical_device_limits.max_geometry_output_vertices,             1)},
        {OpenGL::BackendCapability::Max_Geometry_Texture_Image_Units,              CapabilityData(&physical_device_limits.max_per_stage_descriptor_samplers,        1)},
        {OpenGL::BackendCapability::Max_Geometry_Total_Output_Components,          CapabilityData(&physical_device_limits.max_geometry_total_output_components,     1)},
        {OpenGL::BackendCapability::Max_Geometry_Uniform_Blocks,                   CapabilityData(&physical_device_limits.max_per_stage_descriptor_uniform_buffers, 1)},
        {OpenGL::BackendCapability::Max_Geometry_Uniform_Components,               CapabilityData(&max_geometry_uniform_components,                                 1)},
        {OpenGL::BackendCapability::Max_Integer_Samples,                           CapabilityData(&max_integer_samples,                                             1)},
        {OpenGL::BackendCapability::Max_Program_Texel_Offset,                      CapabilityData(&physical_device_limits.max_texel_offset,                         1)},
        {OpenGL::BackendCapability::Max_Rectangle_Texture_Size,                    CapabilityData(&physical_device_limits.max_image_dimension_2D,                   1)},
        {OpenGL::BackendCapability::Max_Renderbuffer_Size,                         CapabilityData(&physical_device_limits.max_image_dimension_2D,                   1)},
        {OpenGL::BackendCapability::Max_Sample_Mask_Words,                         CapabilityData(&physical_device_limits.max_sample_mask_words,                    1)},
        {OpenGL::BackendCapability::Max_Samples,                                   CapabilityData(&max_samples,                                                     1)},
        {OpenGL::BackendCapability::Max_Server_Wait_Timeout,                       CapabilityData(&uint64_max_u64,                                                  1)},
        {OpenGL::BackendCapability::Max_Texture_Buffer_Size,                       CapabilityData(&max_texture_buffer_size,                                         1)},
        {OpenGL::BackendCapability::Max_Texture_Image_Units,                       CapabilityData(&physical_device_limits.max_per_stage_descriptor_samplers,        1)},
        {OpenGL::BackendCapability::Max_Texture_LOD_Bias,                          CapabilityData(&physical_device_limits.max_sampler_lod_bias,                     1)},
        {OpenGL::BackendCapability::Max_Texture_Size,                              CapabilityData(&physical_device_limits.max_image_dimension_2D,                 1)},
        {OpenGL::BackendCapability::Max_Transform_Feedback_Buffers,                CapabilityData(&max_transform_feedback_buffers,                                  1)},
        {OpenGL::BackendCapability::Max_Transform_Feedback_Interleaved_Components, CapabilityData(&max_transform_feedback_interleaved_components,                   1)},
        {OpenGL::BackendCapability::Max_Transform_Feedback_Separate_Attribs,       CapabilityData(&max_transform_feedback_separate_attribs,                         1)},
        {OpenGL::BackendCapability::Max_Transform_Feedback_Separate_Components,    CapabilityData(&max_transform_feedback_separate_components,                      1)},
        {OpenGL::BackendCapability::Max_Uniform_Block_Size,                        CapabilityData(&physical_device_limits.max_uniform_buffer_range,                 1)},
        {OpenGL::BackendCapability::Max_Uniform_Buffer_Bindings,                   CapabilityData(&physical_device_limits.max_descriptor_set_uniform_buffers,       1)},
        {OpenGL::BackendCapability::Max_Varying_Components,                        CapabilityData(&max_varying_components,                                          1)},
        {OpenGL::BackendCapability::Max_Vertex_Attribs,                            CapabilityData(&physical_device_limits.max_vertex_input_attributes,              1)},
        {OpenGL::BackendCapability::Max_Vertex_Output_Components,                  CapabilityData(&physical_device_limits.max_vertex_output_components,             1)},
        {OpenGL::BackendCapability::Max_Vertex_Texture_Image_Units,                CapabilityData(&physical_device_limits.max_per_stage_descriptor_samplers,        1)},
        {OpenGL::BackendCapability::Max_Vertex_Uniform_Blocks,                     CapabilityData(&physical_device_limits.max_per_stage_descriptor_uniform_buffers, 1)},
        {OpenGL::BackendCapability::Max_Vertex_Uniform_Components,                 CapabilityData(&max_vertex_uniform_components,                                   1)},
        {OpenGL::BackendCapability::Min_Program_Texel_Offset,                      CapabilityData(&physical_device_limits.min_texel_offset,                         1)},
        {OpenGL::BackendCapability::Point_Size_Granularity,                        CapabilityData(&physical_device_limits.point_size_granularity,                   1)},
        {OpenGL::BackendCapability::Point_Size_Range,                              CapabilityData( physical_device_limits.point_size_range,                         2)},
        {OpenGL::BackendCapability::Query_Counter_Bits,                            CapabilityData(&query_counter_bits,                                              1)},
        {OpenGL::BackendCapability::Smooth_Line_Width_Granularity,                 CapabilityData(&physical_device_limits.line_width_granularity,                   1)},
        {OpenGL::BackendCapability::Smooth_Line_Width_Range,                       CapabilityData( physical_device_limits.line_width_range,                         2)},
        {OpenGL::BackendCapability::Subpixel_Bits,                                 CapabilityData(&physical_device_limits.viewport_sub_pixel_bits,                  1)},
        {OpenGL::BackendCapability::Uniform_Buffer_Offset_Alignment,               CapabilityData(&physical_device_limits.min_uniform_buffer_offset_alignment,      1)},
    };

    // Vulkan descriptor limits can be very large (524288 on some Android drivers).
    // GL state eagerly allocates every binding, so expose only the binding space
    // supported by this GL 3.2 implementation instead of the driver's pool limit.
    for (auto cap : {BackendCapability::Max_Texture_Image_Units,
                     BackendCapability::Max_Vertex_Texture_Image_Units,
                     BackendCapability::Max_Geometry_Texture_Image_Units})
        m_capabilities.at(cap).data.u32[0] = std::min(m_capabilities.at(cap).data.u32[0], 16u);
    for (auto cap : {BackendCapability::Max_Uniform_Buffer_Bindings,
                     BackendCapability::Max_Combined_Uniform_Blocks})
        m_capabilities.at(cap).data.u32[0] = std::min(m_capabilities.at(cap).data.u32[0], 36u);
    m_capabilities.at(BackendCapability::Max_Combined_Texture_Image_Units).data.u32[0] =
        std::min(physical_device_limits.max_per_stage_descriptor_samplers, 48u);
    /* Verify the values we have at this point are not lower than the required min maxes, as per GL 3.2 spec. */
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Aliased_Line_Width_Range).data.f32[0]                      <= min_aliased_line_width_range[0]);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Aliased_Line_Width_Range).data.f32[1]                      >= min_aliased_line_width_range[1]);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_3D_Texture_Size).data.u32[0]                           >= min_max_3d_texture_size);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Array_Texture_Layers).data.u32[0]                      >= min_max_array_texture_layers);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Clip_Distances).data.u32[0]                            >= min_max_clip_distances);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Color_Attachments).data.u32[0]                         >= min_max_color_attachments);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Color_Texture_Samples).data.u32[0]                     >= min_max_color_texture_samples);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Combined_Fragment_Uniform_Components).data.u32[0]      >= min_max_combined_fragment_uniform_components);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Combined_Geometry_Uniform_Components).data.u32[0]      >= min_max_combined_geometry_uniform_components);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Combined_Texture_Image_Units).data.u32[0]              >= min_max_combined_texture_image_units);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Combined_Uniform_Blocks).data.u32[0]                   >= min_max_combined_uniform_blocks);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Combined_Vertex_Uniform_Components).data.u32[0]        >= min_max_combined_vertex_uniform_components);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Cube_Map_Texture_Size).data.u32[0]                     >= min_max_cube_map_texture_size);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Depth_Texture_Samples).data.u32[0]                     >= min_max_depth_texture_samples);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Draw_Buffers).data.u32[0]                              >= min_max_draw_buffers);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Fragment_Input_Components).data.u32[0]                 >= min_max_fragment_input_components);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Fragment_Uniform_Blocks).data.u32[0]                   >= min_max_fragment_uniform_blocks);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Fragment_Uniform_Components).data.u32[0]               >= min_max_fragment_uniform_components);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Geometry_Input_Components).data.u32[0]                 >= min_max_geometry_input_components);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Geometry_Output_Components).data.u32[0]                >= min_max_geometry_output_components);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Geometry_Output_Vertices).data.u32[0]                  >= min_max_geometry_output_vertices);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Geometry_Texture_Image_Units).data.u32[0]              >= min_max_geometry_texture_image_units);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Geometry_Total_Output_Components).data.u32[0]          >= min_max_geometry_total_output_components);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Geometry_Uniform_Blocks).data.u32[0]                   >= min_max_geometry_uniform_blocks);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Geometry_Uniform_Components).data.u32[0]               >= min_max_geometry_uniform_components);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Integer_Samples).data.u32[0]                           >= min_max_integer_samples);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Program_Texel_Offset).data.i32[0]                      >= min_max_program_texel_offset);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Rectangle_Texture_Size).data.u32[0]                    >= min_max_rectangle_texture_size);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Renderbuffer_Size).data.u32[0]                         >= min_max_renderbuffer_size);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Sample_Mask_Words).data.u32[0]                         >= min_max_sample_mask_words);
    // TODO (MS SUPPORT): vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Samples).data.u32[0]                                   >= min_max_samples);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Server_Wait_Timeout).data.u64[0]                       >= min_max_server_wait_timeout);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Texture_Buffer_Size).data.u32[0]                       >= min_max_texture_buffer_size);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Texture_Image_Units).data.u32[0]                       >= min_max_texture_image_units);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Texture_LOD_Bias).data.f32[0]                          >= min_max_texture_lod_bias);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Texture_Size).data.u32[0]                              >= min_max_texture_size);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Transform_Feedback_Buffers).data.u32[0]                >= min_max_transform_feedback_buffers);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Transform_Feedback_Interleaved_Components).data.u32[0] >= min_max_transform_feedback_interleaved_components);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Transform_Feedback_Separate_Attribs).data.u32[0]       >= min_max_transform_feedback_separate_attribs);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Transform_Feedback_Separate_Components).data.u32[0]    >= min_max_transform_feedback_separate_components);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Uniform_Block_Size).data.u32[0]                        >= min_max_uniform_block_size);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Uniform_Buffer_Bindings).data.u32[0]                   >= min_max_uniform_buffer_bindings);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Varying_Components).data.u32[0]                        >= min_max_varying_components);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Vertex_Attribs).data.u32[0]                            >= min_max_vertex_attribs);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Vertex_Output_Components).data.u32[0]                  >= min_max_vertex_output_components);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Vertex_Texture_Image_Units).data.u32[0]                >= min_max_vertex_texture_image_units);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Vertex_Uniform_Blocks).data.u32[0]                     >= min_max_vertex_uniform_blocks);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Max_Vertex_Uniform_Components).data.u32[0]                 >= min_max_vertex_uniform_components);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Min_Program_Texel_Offset).data.i32[0]                      <= max_min_program_texel_offset);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Point_Size_Granularity).data.f32[0]                        >= min_point_size_granularity);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Point_Size_Range).data.f32[0]                              <= min_point_size_range[0]);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Point_Size_Range).data.f32[1]                              >= min_point_size_range[1]);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Query_Counter_Bits).data.u32[0]                            >= min_query_counter_bits);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Smooth_Line_Width_Range).data.f32[0]                       <= min_smooth_line_width_range[0]);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Smooth_Line_Width_Range).data.f32[1]                       >= min_smooth_line_width_range[1]);
    vkgl_assert(m_capabilities.at(OpenGL::BackendCapability::Subpixel_Bits).data.u32[0]                                 >= min_subpixel_bits);

    /* Clamp the values to the min maxes. No need to expose more than we are obliged to handle. */
    /*
    m_capabilities.at(OpenGL::BackendCapability::Aliased_Line_Width_Range).data.f32[0]                      = min_aliased_line_width_range[0];
    m_capabilities.at(OpenGL::BackendCapability::Aliased_Line_Width_Range).data.f32[1]                      = min_aliased_line_width_range[1];
    m_capabilities.at(OpenGL::BackendCapability::Max_3D_Texture_Size).data.u32[0]                           = min_max_3d_texture_size;
    m_capabilities.at(OpenGL::BackendCapability::Max_Array_Texture_Layers).data.u32[0]                      = min_max_array_texture_layers;
    m_capabilities.at(OpenGL::BackendCapability::Max_Clip_Distances).data.u32[0]                            = min_max_clip_distances;
    m_capabilities.at(OpenGL::BackendCapability::Max_Color_Attachments).data.u32[0]                         = min_max_color_attachments;
    m_capabilities.at(OpenGL::BackendCapability::Max_Color_Texture_Samples).data.u32[0]                     = min_max_color_texture_samples;
    m_capabilities.at(OpenGL::BackendCapability::Max_Combined_Fragment_Uniform_Components).data.u32[0]      = min_max_combined_fragment_uniform_components;
    m_capabilities.at(OpenGL::BackendCapability::Max_Combined_Geometry_Uniform_Components).data.u32[0]      = min_max_combined_geometry_uniform_components;
    m_capabilities.at(OpenGL::BackendCapability::Max_Combined_Texture_Image_Units).data.u32[0]              = min_max_combined_texture_image_units;
    m_capabilities.at(OpenGL::BackendCapability::Max_Combined_Uniform_Blocks).data.u32[0]                   = min_max_combined_uniform_blocks;
    m_capabilities.at(OpenGL::BackendCapability::Max_Combined_Vertex_Uniform_Components).data.u32[0]        = min_max_combined_vertex_uniform_components;
    m_capabilities.at(OpenGL::BackendCapability::Max_Cube_Map_Texture_Size).data.u32[0]                     = min_max_cube_map_texture_size;
    m_capabilities.at(OpenGL::BackendCapability::Max_Depth_Texture_Samples).data.u32[0]                     = min_max_depth_texture_samples;
    m_capabilities.at(OpenGL::BackendCapability::Max_Draw_Buffers).data.u32[0]                              = min_max_draw_buffers;
    m_capabilities.at(OpenGL::BackendCapability::Max_Fragment_Input_Components).data.u32[0]                 = min_max_fragment_input_components;
    m_capabilities.at(OpenGL::BackendCapability::Max_Fragment_Uniform_Blocks).data.u32[0]                   = min_max_fragment_uniform_blocks;
    m_capabilities.at(OpenGL::BackendCapability::Max_Fragment_Uniform_Components).data.u32[0]               = min_max_fragment_uniform_components;
    m_capabilities.at(OpenGL::BackendCapability::Max_Geometry_Input_Components).data.u32[0]                 = min_max_geometry_input_components;
    m_capabilities.at(OpenGL::BackendCapability::Max_Geometry_Output_Components).data.u32[0]                = min_max_geometry_output_components;
    m_capabilities.at(OpenGL::BackendCapability::Max_Geometry_Output_Vertices).data.u32[0]                  = min_max_geometry_output_vertices;
    m_capabilities.at(OpenGL::BackendCapability::Max_Geometry_Texture_Image_Units).data.u32[0]              = min_max_geometry_texture_image_units;
    m_capabilities.at(OpenGL::BackendCapability::Max_Geometry_Total_Output_Components).data.u32[0]          = min_max_geometry_total_output_components;
    m_capabilities.at(OpenGL::BackendCapability::Max_Geometry_Uniform_Blocks).data.u32[0]                   = min_max_geometry_uniform_blocks;
    m_capabilities.at(OpenGL::BackendCapability::Max_Geometry_Uniform_Components).data.u32[0]               = min_max_geometry_uniform_components;
    m_capabilities.at(OpenGL::BackendCapability::Max_Integer_Samples).data.u32[0]                           = min_max_integer_samples;
    m_capabilities.at(OpenGL::BackendCapability::Max_Program_Texel_Offset).data.i32[0]                      = min_max_program_texel_offset;
    m_capabilities.at(OpenGL::BackendCapability::Max_Rectangle_Texture_Size).data.u32[0]                    = min_max_rectangle_texture_size;
    m_capabilities.at(OpenGL::BackendCapability::Max_Renderbuffer_Size).data.u32[0]                         = min_max_renderbuffer_size;
    m_capabilities.at(OpenGL::BackendCapability::Max_Sample_Mask_Words).data.u32[0]                         = min_max_sample_mask_words;
    // TODO (MS SUPPORT): m_capabilities.at(OpenGL::BackendCapability::Max_Samples).data.u32[0]                                   = min_max_samples;
    m_capabilities.at(OpenGL::BackendCapability::Max_Server_Wait_Timeout).data.u64[0]                       = min_max_server_wait_timeout;
    m_capabilities.at(OpenGL::BackendCapability::Max_Texture_Buffer_Size).data.u32[0]                       = min_max_texture_buffer_size;
    m_capabilities.at(OpenGL::BackendCapability::Max_Texture_Image_Units).data.u32[0]                       = min_max_texture_image_units;
    m_capabilities.at(OpenGL::BackendCapability::Max_Texture_LOD_Bias).data.f32[0]                          = min_max_texture_lod_bias;
    m_capabilities.at(OpenGL::BackendCapability::Max_Texture_Size).data.u32[0]                              = min_max_texture_size;
    m_capabilities.at(OpenGL::BackendCapability::Max_Transform_Feedback_Buffers).data.u32[0]                = min_max_transform_feedback_buffers;
    m_capabilities.at(OpenGL::BackendCapability::Max_Transform_Feedback_Interleaved_Components).data.u32[0] = min_max_transform_feedback_interleaved_components;
    m_capabilities.at(OpenGL::BackendCapability::Max_Transform_Feedback_Separate_Attribs).data.u32[0]       = min_max_transform_feedback_separate_attribs;
    m_capabilities.at(OpenGL::BackendCapability::Max_Transform_Feedback_Separate_Components).data.u32[0]    = min_max_transform_feedback_separate_components;
    m_capabilities.at(OpenGL::BackendCapability::Max_Uniform_Block_Size).data.u32[0]                        = min_max_uniform_block_size;
    m_capabilities.at(OpenGL::BackendCapability::Max_Uniform_Buffer_Bindings).data.u32[0]                   = min_max_uniform_buffer_bindings;
    m_capabilities.at(OpenGL::BackendCapability::Max_Varying_Components).data.u32[0]                        = min_max_varying_components;
    m_capabilities.at(OpenGL::BackendCapability::Max_Vertex_Attribs).data.u32[0]                            = min_max_vertex_attribs;
    m_capabilities.at(OpenGL::BackendCapability::Max_Vertex_Output_Components).data.u32[0]                  = min_max_vertex_output_components;
    m_capabilities.at(OpenGL::BackendCapability::Max_Vertex_Texture_Image_Units).data.u32[0]                = min_max_vertex_texture_image_units;
    m_capabilities.at(OpenGL::BackendCapability::Max_Vertex_Uniform_Blocks).data.u32[0]                     = min_max_vertex_uniform_blocks;
    m_capabilities.at(OpenGL::BackendCapability::Max_Vertex_Uniform_Components).data.u32[0]                 = min_max_vertex_uniform_components;
    m_capabilities.at(OpenGL::BackendCapability::Min_Program_Texel_Offset).data.i32[0]                      = max_min_program_texel_offset;
    m_capabilities.at(OpenGL::BackendCapability::Point_Size_Granularity).data.f32[0]                        = min_point_size_granularity;
    m_capabilities.at(OpenGL::BackendCapability::Point_Size_Range).data.f32[0]                              = min_point_size_range[0];
    m_capabilities.at(OpenGL::BackendCapability::Point_Size_Range).data.f32[1]                              = min_point_size_range[1];
    m_capabilities.at(OpenGL::BackendCapability::Query_Counter_Bits).data.u32[0]                            = min_query_counter_bits;
    m_capabilities.at(OpenGL::BackendCapability::Smooth_Line_Width_Range).data.f32[0]                       = min_smooth_line_width_range[0];
    m_capabilities.at(OpenGL::BackendCapability::Smooth_Line_Width_Range).data.f32[1]                       = min_smooth_line_width_range[1];
    m_capabilities.at(OpenGL::BackendCapability::Subpixel_Bits).data.u32[0]                                 = min_subpixel_bits;
    */

    return true;
}

void OpenGL::VKBackend::link_program(const GLuint& in_program_id)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto        frontend_program_manager_ptr = m_frontend_ptr->get_program_manager_ptr();
    frontend_program_manager_ptr->begin_link(in_program_id);
    auto program_reference_ptr = frontend_program_manager_ptr->acquire_current_latest_snapshot_reference(in_program_id);
    m_spirv_manager_ptr->register_program(std::move(program_reference_ptr));
}

void* OpenGL::VKBackend::map_buffer(const GLuint&               in_id,
                                    const OpenGL::BufferAccess& in_access,
                                    const GLintptr&             in_start_offset,
                                    const GLsizeiptr&           in_length,
                                    GLbitfield                 in_flags)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto error = [&](ErrorCode code) -> void* { m_frontend_ptr->get_state_manager_ptr()->set_error(code); return nullptr; };
    auto* manager = m_frontend_ptr->get_buffer_manager_ptr();
    if (in_access == BufferAccess::Unknown) return error(ErrorCode::Invalid_Enum);
    if (!in_flags) in_flags = in_access == BufferAccess::Read_Only ? GL_MAP_READ_BIT :
        (in_access == BufferAccess::Write_Only ? GL_MAP_WRITE_BIT : GL_MAP_READ_BIT | GL_MAP_WRITE_BIT);
    const GLbitfield allowed = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT |
        GL_MAP_INVALIDATE_BUFFER_BIT | GL_MAP_FLUSH_EXPLICIT_BIT | GL_MAP_UNSYNCHRONIZED_BIT;
    if (in_flags & ~allowed) return error(ErrorCode::Invalid_Value);
    if (!(in_flags & (GL_MAP_READ_BIT | GL_MAP_WRITE_BIT)) ||
        ((in_flags & GL_MAP_READ_BIT) && (in_flags & (GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT | GL_MAP_UNSYNCHRONIZED_BIT))) ||
        ((in_flags & GL_MAP_FLUSH_EXPLICIT_BIT) && !(in_flags & GL_MAP_WRITE_BIT))) return error(ErrorCode::Invalid_Operation);
    if (m_mapped_buffers.count(in_id)) return error(ErrorCode::Invalid_Operation);
    const auto size = manager->get_buffer_size(in_id, nullptr);
    if (in_start_offset < 0 || in_length <= 0 || uint64_t(in_start_offset) > size ||
        uint64_t(in_length) > size - uint64_t(in_start_offset)) return error(ErrorCode::Invalid_Value);
    PerfScope profile("map_buffer", &m_profile_map_ms);
    ++m_profile_maps;
    // Invalidated writes are copied into the ordered command stream on unmap.
    // Preserved contents use the CPU copy when no GPU write has invalidated it.
    const bool preserve_contents = !(in_flags & (GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT));
    MappedBuffer mapping;
    mapping.offset = in_start_offset; mapping.access = in_access; mapping.flags = in_flags;
    mapping.bytes.resize(static_cast<size_t>(in_length));
    if (preserve_contents && !m_buffer_shadow.read(in_id, in_start_offset, in_length, mapping.bytes.data())) {
        finish();
        auto frontend = manager->acquire_current_latest_snapshot_reference(in_id);
        const auto& payload = frontend->get_payload();
        auto backend = m_buffer_manager_ptr->acquire_object(payload.id, payload.object_creation_time, payload.time_marker);
        if (!backend || !backend->get_payload().buffer_ptr->read(in_start_offset, in_length, mapping.bytes.data(),
                m_device_ptr->get_queue(Anvil::QueueFamilyType::UNIVERSAL, 0))) return error(ErrorCode::Out_Of_Memory);
    }
    auto& stored = m_mapped_buffers.emplace(in_id, std::move(mapping)).first->second;
    manager->set_mapping(in_id, stored.bytes.data(), in_start_offset, in_length, in_access, in_flags);
    return stored.bytes.data();
}

void OpenGL::VKBackend::multi_draw_arrays(const OpenGL::DrawCallMode& in_mode,
                                          const GLint*                in_first_ptr,
                                          const GLsizei*              in_count_ptr,
                                          const GLsizei&              in_drawcount)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    for (GLsizei i = 0; i < in_drawcount; ++i)
        if (in_count_ptr[i] > 0) draw_arrays(in_mode, in_first_ptr[i], in_count_ptr[i]);
}

void OpenGL::VKBackend::multi_draw_elements(const OpenGL::DrawCallMode&      in_mode,
                                            const GLsizei*                   in_count_ptr,
                                            const OpenGL::DrawCallIndexType& in_type,
                                            const void* const*               in_indices_ptr,
                                            const GLsizei&                   in_drawcount)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    multi_draw_elements_base_vertex(in_mode, in_count_ptr, in_type, in_indices_ptr, in_drawcount, nullptr);
}

void OpenGL::VKBackend::multi_draw_elements_base_vertex(DrawCallMode mode, const GLsizei* counts,
    DrawCallIndexType type, const void* const* indices, GLsizei drawcount, const GLint* vertices)
{
    std::vector<DrawGeometry::IndexedRange> ranges;
    ranges.reserve(drawcount);
    for (GLsizei i = 0; i < drawcount; ++i)
        if (counts[i] > 0) ranges.push_back({counts[i], static_cast<uint32_t>(reinterpret_cast<uintptr_t>(indices[i])), vertices ? vertices[i] : 0});
    if (ranges.empty()) return;
    auto manager = m_frontend_ptr->get_state_manager_ptr();
    auto state = manager->acquire_draw_snapshot_reference();
    auto bindings = VKUtils::create_gl_context_state_binding_references(m_frontend_ptr, state.get());
    const auto& program = bindings->program_payload;
    SPIRVBlobID spirv = UINT_MAX;
    if (!m_spirv_manager_ptr->get_spirv_blob_id_for_program_reference(program.id, program.time_marker, &spirv) ||
        !update_texture_reference_for_uniform_resources(spirv, manager->get_state(state->get_payload().time_marker), bindings.get())) return;
    auto command = new DrawElementsCommand(ranges.front().count, 0, mode, std::move(state), std::move(bindings), type);
    command->ranges = std::move(ranges);
    m_scheduler_ptr->submit(CommandBaseUniquePtr(command, std::default_delete<CommandBase>()));
}

VkBool32 OpenGL::VKBackend::on_debug_callback_received(Anvil::DebugMessageSeverityFlags in_severity,
                                                       const char*                      in_message_ptr) const
{
    VkBool32 result = VK_SUCCESS;

    if ((in_severity & Anvil::DebugMessageSeverityFlagBits::ERROR_BIT)   != 0  ||
        (in_severity & Anvil::DebugMessageSeverityFlagBits::WARNING_BIT) != 0)
    {
        #if defined(_WIN32)
        {
            std::stringstream error_sstream;

            error_sstream << "[VALIDATION ERROR]: "
                          << in_message_ptr
                          << "\n";

            ::OutputDebugStringA(error_sstream.str().c_str() );
        }
        #else
        {
            printf("[VKGL][VALIDATION ERROR]: " "%s" "\n", in_message_ptr);
            
            //#error Unsupported OS
        }
        #endif
    }

    return false;

}

void OpenGL::VKBackend::on_objects_created(const OpenGL::ObjectType& in_object_type,
                                           const uint32_t&           in_n_ids,
                                           const GLuint*             in_ids_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* NOTE: Called from application's rendering thread. */

    switch (in_object_type)
    {
        case OpenGL::ObjectType::Buffer:
        {
            auto gl_buffer_manager_ptr = m_frontend_ptr->get_buffer_manager_ptr();

            for (uint32_t n_id = 0;
                          n_id < in_n_ids;
                        ++n_id)
            {
                const auto object_id            = in_ids_ptr[n_id];
                const auto object_creation_time = gl_buffer_manager_ptr->get_object_creation_time(object_id);
                bool       result;

                result = m_buffer_manager_ptr->create_object(object_id,
                                                             object_creation_time);

                vkgl_assert(result);
            }

            break;
        }

        case OpenGL::ObjectType::Program:
        {
            /* This backend impl doesn't care */

            break;
        }

        case OpenGL::ObjectType::Shader:
        {
            /* This backend impl doesn't care */

            break;
        }

        case OpenGL::ObjectType::Texture:
        {
            auto gl_texture_manager_ptr = m_frontend_ptr->get_texture_manager_ptr();

            for (uint32_t n_id = 0;
                          n_id < in_n_ids;
                        ++n_id)
            {
                const auto object_id            = in_ids_ptr[n_id];
                const auto object_creation_time = gl_texture_manager_ptr->get_object_creation_time(object_id);
                bool       result;

                result = m_image_manager_ptr->create_object(object_id,
                                                             object_creation_time,
                                                             OpenGL::ObjectType::Texture);

                vkgl_assert(result);
            }
            
            break;
        }

        case OpenGL::ObjectType::Vertex_Array_Object:
        {
            /* This backend impl doesn't care */

            break;
        }

        case OpenGL::ObjectType::Framebuffer:
        {
            /* This backend impl doesn't care */

            break;
        }

        case OpenGL::ObjectType::Renderbuffer:
        {
            auto gl_renderbuffer_manager_ptr = m_frontend_ptr->get_renderbuffer_manager_ptr();

            for (uint32_t n_id = 0;
                          n_id < in_n_ids;
                        ++n_id)
            {
                const auto object_id            = in_ids_ptr[n_id];
                const auto object_creation_time = gl_renderbuffer_manager_ptr->get_object_creation_time(object_id);
                bool       result;

                result = m_image_manager_ptr->create_object(object_id,
                                                             object_creation_time,
                                                             OpenGL::ObjectType::Renderbuffer);

                vkgl_assert(result);
            }
            
            break;
        }

        default:
        {
            vkgl_assert_fail();
        }
    }
}

void OpenGL::VKBackend::on_objects_destroyed(const OpenGL::ObjectType& in_object_type,
                                             const uint32_t&           in_n_ids,
                                             const GLuint*             in_ids_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    switch (in_object_type)
    {
        case OpenGL::ObjectType::Buffer:
        {
            for (uint32_t n_id = 0;
                          n_id < in_n_ids;
                        ++n_id)
            {
                const auto object_id            = in_ids_ptr[n_id];
                m_mapped_buffers.erase(object_id);
                m_buffer_shadow.erase(object_id);
            }

            break;
        }

        case OpenGL::ObjectType::Program:
        {
            for (uint32_t n_id = 0;
                          n_id < in_n_ids;
                        ++n_id)
            {
                m_spirv_manager_ptr->unregister_program(in_ids_ptr[n_id]);
            }

            break;
        }

        case OpenGL::ObjectType::Shader:
        {
            /* This backend impl doesn't care */

            break;
        }

        case OpenGL::ObjectType::Texture:
        {
            auto gl_texture_manager_ptr = m_frontend_ptr->get_texture_manager_ptr();

            for (uint32_t n_id = 0;
                          n_id < in_n_ids;
                        ++n_id)
            {
                const auto object_id            = in_ids_ptr[n_id];
                const auto object_creation_time = gl_texture_manager_ptr->get_object_creation_time(object_id);
                bool       result;

                result = m_image_manager_ptr->destroy_object(object_id,
                                                             object_creation_time);

                vkgl_assert(result);
            }
            
            break;
        }

        case OpenGL::ObjectType::Vertex_Array_Object:
        {
            /* This backend impl doesn't care */

            break;
        }

        case OpenGL::ObjectType::Framebuffer:
        {
            /* This backend impl doesn't care */

            break;
        }

        case OpenGL::ObjectType::Renderbuffer:
        {
            auto gl_renderbuffer_manager_ptr = m_frontend_ptr->get_renderbuffer_manager_ptr();

            for (uint32_t n_id = 0;
                          n_id < in_n_ids;
                        ++n_id)
            {
                const auto object_id            = in_ids_ptr[n_id];
                const auto object_creation_time = gl_renderbuffer_manager_ptr->get_object_creation_time(object_id);
                bool       result;

                result = m_image_manager_ptr->destroy_object(object_id,
                                                             object_creation_time);

                vkgl_assert(result);
            }
            
            break;
        }

        default:
        {
            vkgl_assert_fail();
        }
    }
}

void OpenGL::VKBackend::present()
{
    FUN_ENTRY(DEBUG_DEPTH);

    const auto now = std::chrono::steady_clock::now();
    const auto window_ms = std::chrono::duration<double, std::milli>(now - m_profile_frame_start).count();
    ++m_profile_frames;
    if (window_ms >= 5000) {
        fprintf(stderr, "[VKGL frames] build=draw-pass-v2 frames=%u window_ms=%.2f finish_ms=%.2f uploads=%u upload_ms=%.2f maps=%u map_ms=%.2f\n",
            m_profile_frames, window_ms, m_profile_finish_ms, m_profile_uploads, m_profile_upload_ms, m_profile_maps, m_profile_map_ms);
        m_profile_frame_start = now;
        m_profile_frames = m_profile_uploads = m_profile_maps = 0;
        m_profile_finish_ms = m_profile_upload_ms = m_profile_map_ms = 0;
    }

    // Wait only for the oldest frame when all swapchain slots are occupied.
    const auto n_swapchain_images = m_swapchain_manager_ptr->get_n_swapchain_images();
    if (m_enqueued_present_fence_ptrs.size() >= n_swapchain_images) {
        VKGL::Fence completion;
        m_scheduler_ptr->submit(CommandBaseUniquePtr(new RetirePresentCommand(
            m_enqueued_present_fence_ptrs.front().get(), &completion), std::default_delete<CommandBase>()));
        completion.wait();
        m_enqueued_present_fence_ptrs.erase(m_enqueued_present_fence_ptrs.begin());
    }
    
    {
        /* Submit the request to the backend thread. */
        OpenGL::CommandBaseUniquePtr cmd_ptr(new OpenGL::PresentCommand(),
                                             std::default_delete<OpenGL::CommandBase>() );
        vkgl_assert(cmd_ptr != nullptr);

        m_scheduler_ptr->submit(std::move(cmd_ptr) );
    }

    /* ALSO, make sure to flush the command stream, to ensure the frame is actually presented to the end user!
     *
     * NOTE: Since backend lives in a separate thread, we need to manually ensure app's rendering thread never gets
     *       to issue more present requests than there are swapchain images available. Doing so prevents the backend
     *       from getting too much behind the frontend.
     */
    VKGL::FenceUniquePtr new_fence_ptr      = VKGL::FenceUniquePtr(nullptr,
                                                                   std::default_delete<VKGL::Fence>() );
    VKGL::Fence*         new_fence_raw_ptr  = nullptr;

    new_fence_ptr.reset(new VKGL::Fence() );
    vkgl_assert(new_fence_ptr != nullptr);

    new_fence_raw_ptr = new_fence_ptr.get();

    m_enqueued_present_fence_ptrs.push_back(std::move(new_fence_ptr) );
    flush                                  (new_fence_raw_ptr);
}

void OpenGL::VKBackend::read_pixels(const int32_t&             in_x,
                                    const int32_t&             in_y,
                                    const size_t&              in_width,
                                    const size_t&              in_height,
                                    const OpenGL::PixelFormat& in_format,
                                    const OpenGL::PixelType&   in_type,
                                    void*                      out_pixels_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto manager = m_frontend_ptr->get_state_manager_ptr();
    if (!in_width || !in_height) return;
    if (in_width > INT32_MAX || in_height > INT32_MAX || in_width > SIZE_MAX / in_height / 16) {
        manager->set_error(ErrorCode::Invalid_Value); return;
    }
    const auto& pack = manager->get_pixel_store_state();
    TextureUpload::Unpack layout = {pack.pack_alignment, pack.pack_row_length, pack.pack_skip_rows,
        pack.pack_skip_pixels, pack.pack_swap_bytes};
    const unsigned channels = in_format == PixelFormat::Depth_Component ? 1 : TextureUpload::components(in_format);
    const unsigned bytes = in_type == PixelType::Float || in_type == PixelType::Unsigned_Int ? 4 :
        in_type == PixelType::Unsigned_Short ? 2 : in_type == PixelType::Unsigned_Byte ? 1 : 0;
    size_t stride, offset, required;
    if (!channels || !bytes || !TextureUpload::source_layout(in_width, in_height, channels * bytes, layout, stride, offset, required)) {
        manager->set_error(ErrorCode::Invalid_Enum); return;
    }
    auto state = manager->get_state();
    const auto& binding = state->nonindexed_buffer_proxy_binding_ptrs[static_cast<size_t>(BufferTarget::Pixel_Pack_Buffer)];
    const GLuint pbo = binding ? binding->get_payload().id : 0;
    const auto pointer_offset = reinterpret_cast<uintptr_t>(out_pixels_ptr);
    if (pbo) {
        const auto buffers = m_frontend_ptr->get_buffer_manager_ptr();
        const auto size = buffers->get_buffer_size(pbo, nullptr);
        if (pointer_offset > size || required > size - pointer_offset || buffers->get_buffer_map_pointer(pbo, nullptr)) {
            manager->set_error(ErrorCode::Invalid_Operation); return;
        }
    } else if (!out_pixels_ptr) { manager->set_error(ErrorCode::Invalid_Value); return; }
    auto result = std::make_shared<ReadPixelsCommand::Result>();
    auto command = new ReadPixelsCommand(in_format, in_height, ReadBuffer::Unknown, out_pixels_ptr, in_type, in_width, in_x, in_y);
    command->state = manager->acquire_current_latest_snapshot_reference();
    command->result = result;
    m_scheduler_ptr->submit(CommandBaseUniquePtr(command, std::default_delete<CommandBase>()));
    finish();
    if (!result->success) { manager->set_error(ErrorCode::Invalid_Operation); return; }
    PixelReadback::Storage storage;
    switch (Anvil::Format(result->format)) {
        case Anvil::Format::D16_UNORM: case Anvil::Format::D16_UNORM_S8_UINT: storage = PixelReadback::Storage::Depth16; break;
        case Anvil::Format::D24_UNORM_S8_UINT: case Anvil::Format::X8_D24_UNORM_PACK32: storage = PixelReadback::Storage::Depth24; break;
        case Anvil::Format::D32_SFLOAT: case Anvil::Format::D32_SFLOAT_S8_UINT: storage = PixelReadback::Storage::Depth32F; break;
        case Anvil::Format::B8G8R8A8_UNORM: case Anvil::Format::B8G8R8A8_SRGB: storage = PixelReadback::Storage::BGRA8; break;
        default: storage = PixelReadback::Storage::RGBA8; break;
    }
    std::vector<uint8_t> converted;
    if (!PixelReadback::convert(result->bytes, in_width, in_height, storage, result->flip_rows, in_format, in_type, layout, converted)) {
        manager->set_error(ErrorCode::Invalid_Operation); return;
    }
    const size_t row_bytes = in_width * channels * bytes;
    for (size_t row = 0; row < in_height; ++row) {
        const size_t at = offset + row * stride;
        if (pbo) buffer_sub_data(pbo, pointer_offset + at, row_bytes, converted.data() + at);
        else memcpy(static_cast<uint8_t*>(out_pixels_ptr) + at, converted.data() + at, row_bytes);
    }
}

void OpenGL::VKBackend::renderbuffer_storage(const GLuint&                 in_id,
                                             const OpenGL::InternalFormat& in_internalformat,
                                             const uint32_t&               in_width,
                                             const uint32_t&               in_height,
                                             const uint32_t&               in_samples)

{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (!in_width || !in_height) return;
    finish();
    auto reference = m_frontend_ptr->get_renderbuffer_manager_ptr()->acquire_current_latest_snapshot_reference(in_id);
    const auto& payload = reference->get_payload();
    auto image = m_image_manager_ptr->acquire_object(payload.id, payload.object_creation_time, payload.time_marker);
    if (!image) m_frontend_ptr->get_state_manager_ptr()->set_error(OpenGL::ErrorCode::Out_Of_Memory);
}

void OpenGL::VKBackend::set_frontend_callback(const OpenGL::IContextObjectManagers* in_callback_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_assert(in_callback_ptr != nullptr);
    vkgl_assert(m_frontend_ptr  == nullptr);
    vkgl_assert(m_scheduler_ptr == nullptr);

    m_frontend_ptr = in_callback_ptr;

    /* Create the frame graph, now that we know where the frontend is. */
    m_frame_graph_ptr = OpenGL::VKFrameGraph::create(m_frontend_ptr,
                                                     this);

    if (m_frame_graph_ptr == nullptr)
    {
        vkgl_assert(m_frame_graph_ptr != nullptr);

        goto end;
    }

    /* Continue with other managers.. */
    m_buffer_manager_ptr = OpenGL::VKBufferManager::create(m_frontend_ptr,
                                                           this);

    if (m_buffer_manager_ptr == nullptr)
    {
        vkgl_assert(m_buffer_manager_ptr != nullptr);

        goto end;
    }

    m_image_manager_ptr = OpenGL::VKImageManager::create(m_frontend_ptr,
                                                           this);

    if (m_image_manager_ptr == nullptr)
    {
        vkgl_assert(m_image_manager_ptr != nullptr);

        goto end;
    }

    m_frontend_ptr->get_texture_manager_ptr()->set_deletion_callback([this](GLuint id, TimeMarker creation) {
        m_image_manager_ptr->destroy_object(id, creation);
    });
    m_frontend_ptr->get_buffer_manager_ptr()->set_deletion_callback([this](GLuint id, TimeMarker creation) {
        if (m_buffer_manager_ptr)
            m_buffer_manager_ptr->destroy_object(id, creation);
    });
    m_frontend_ptr->get_renderbuffer_manager_ptr()->set_deletion_callback([this](GLuint id, TimeMarker creation) {
        m_image_manager_ptr->destroy_object(id, creation);
    });

    m_gfx_pipeline_manager_ptr = OpenGL::VKGFXPipelineManager::create(this,
                                                                      m_frontend_ptr);

    if (m_gfx_pipeline_manager_ptr == nullptr)
    {
        vkgl_assert(m_gfx_pipeline_manager_ptr != nullptr);

        goto end;
    }

    m_spirv_manager_ptr = OpenGL::VKSPIRVManager::create(this,
                                                         m_frontend_ptr);

    if (m_spirv_manager_ptr == nullptr)
    {
        vkgl_assert(m_spirv_manager_ptr != nullptr);

        goto end;
    }

    /* OK, go ahead and proceed with kicking off the scheduler. */
    m_scheduler_ptr = OpenGL::VKScheduler::create(in_callback_ptr,
                                                  this);

    if (m_scheduler_ptr == nullptr)
    {
        vkgl_assert(m_scheduler_ptr != nullptr);
    }

end:
    ;
}

void OpenGL::VKBackend::set_target_window(void* in_opt_window_handle)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* Forward the notification to swapchain manager. */
    vkgl_assert(m_swapchain_manager_ptr != nullptr);

    m_swapchain_manager_ptr->set_target_window(in_opt_window_handle);
}

void OpenGL::VKBackend::tex_image_1d(const GLuint&                 in_id,
                                     const int32_t&                in_level,
                                     const OpenGL::InternalFormat& in_internalformat,
                                     const int32_t&                in_width,
                                     const int32_t&                in_border,
                                     const OpenGL::PixelFormat&    in_format,
                                     const OpenGL::PixelType&      in_type,
                                     const void*                   in_pixels_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_not_implemented();
}

void OpenGL::VKBackend::tex_image_2d(const GLuint&                 in_id,
                                     const GLint&                  in_level,
                                     const OpenGL::InternalFormat& in_internalformat,
                                     const GLsizei&                in_width,
                                     const GLsizei&                in_height,
                                     const GLint&                  in_border,
                                     const OpenGL::PixelFormat&    in_format,
                                     const OpenGL::PixelType&      in_type,
                                     const void*                   in_pixels_ptr,
                              uint32_t in_layer)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    upload_texture_2d(in_id, in_level, 0, 0, in_width, in_height, in_format, in_type, in_pixels_ptr, true, in_layer);
}

void OpenGL::VKBackend::upload_texture_2d(GLuint id, GLint level, GLint x, GLint y, GLsizei width,
                                          GLsizei height, PixelFormat format, PixelType type, const void* pixels,
                                          bool allocate_only, uint32_t layer)
{
    PerfScope profile("texture_upload", &m_profile_upload_ms);
    ++m_profile_uploads;
    auto state_manager = m_frontend_ptr->get_state_manager_ptr();
    auto error = [&](ErrorCode code) { state_manager->set_error(code); };
    if (level < 0 || x < 0 || y < 0 || width < 0 || height < 0) { error(ErrorCode::Invalid_Value); return; }
    if (!width || !height) return;
    auto textures = m_frontend_ptr->get_texture_manager_ptr();
    TextureTarget target;
    textures->get_texture_target(id, &target);
    if (target != TextureTarget::_2D && target != TextureTarget::Rectangle && target != TextureTarget::Cube_Map) {
        error(ErrorCode::Invalid_Operation); return;
    }
    auto reference = textures->acquire_current_latest_snapshot_reference(id);
    const auto& payload = reference->get_payload();
    const std::vector<TextureMipStateUniquePtr>* mips = nullptr;
    textures->get_texture_mip_state_ptr(id, &payload.time_marker, nullptr, &mips, layer);
    if (!mips || size_t(level) >= mips->size() || !mips->at(level) ||
        !mips->at(0)->width || !mips->at(0)->height) { error(ErrorCode::Invalid_Operation); return; }
    const auto& mip = *mips->at(level);
    if (uint64_t(x) + width > mip.width || uint64_t(y) + height > mip.height) {
        error(ErrorCode::Invalid_Value); return;
    }
    // Vulkan has a fixed mip chain. Reject an inconsistent GL definition explicitly.
    if (mip.width != std::max(1u, mips->at(0)->width >> std::min(level, 31)) ||
        mip.height != std::max(1u, mips->at(0)->height >> std::min(level, 31)) ||
        mip.internal_format != mips->at(0)->internal_format) { error(ErrorCode::Invalid_Operation); return; }
    Anvil::FormatFeatureFlags features = Anvil::FormatFeatureFlagBits::SAMPLED_IMAGE_BIT;
    const auto usage = VKUtils::get_image_usage_flags_for_gl_internal_format(mips->at(0)->internal_format);
    if ((usage & Anvil::ImageUsageFlagBits::COLOR_ATTACHMENT_BIT) != 0)
        features |= Anvil::FormatFeatureFlagBits::COLOR_ATTACHMENT_BIT;
    else if ((usage & Anvil::ImageUsageFlagBits::DEPTH_STENCIL_ATTACHMENT_BIT) != 0)
        features |= Anvil::FormatFeatureFlagBits::DEPTH_STENCIL_ATTACHMENT_BIT;
    const auto destination_format = m_format_manager_ptr->get_best_fit_anvil_format(mips->at(0)->internal_format, features);
    const auto* state = state_manager->get_state();
    const auto* pbo = state->nonindexed_buffer_proxy_binding_ptrs[static_cast<size_t>(BufferTarget::Pixel_Unpack_Buffer)].get();
    const bool has_pbo = pbo && pbo->get_payload().id != 0;
    if (!has_pbo && !pixels) {
        if (!allocate_only) { error(ErrorCode::Invalid_Value); return; }
        m_scheduler_ptr->submit(CommandBaseUniquePtr(new UploadTexture2DCommand(
            std::move(reference), level, x, y, width, height, {}, layer)));
        return;
    }
    unsigned channels = 0; bool bgra = false;
    switch (destination_format) {
        case Anvil::Format::R8_UNORM: channels = 1; break;
        case Anvil::Format::R8G8_UNORM: channels = 2; break;
        case Anvil::Format::R8G8B8_UNORM: case Anvil::Format::R8G8B8_SRGB: channels = 3; break;
        case Anvil::Format::B8G8R8_UNORM: case Anvil::Format::B8G8R8_SRGB: channels = 3; bgra = true; break;
        case Anvil::Format::R8G8B8A8_UNORM: case Anvil::Format::R8G8B8A8_SRGB: channels = 4; break;
        case Anvil::Format::B8G8R8A8_UNORM: case Anvil::Format::B8G8R8A8_SRGB: channels = 4; bgra = true; break;
        default: error(ErrorCode::Invalid_Operation); return;
    }
    const auto& pixel_store = state_manager->get_pixel_store_state();
    TextureUpload::Unpack unpack = {pixel_store.unpack_alignment, pixel_store.unpack_row_length,
        pixel_store.unpack_skip_rows, pixel_store.unpack_skip_pixels, pixel_store.unpack_swap_bytes};
    std::vector<uint8_t> pbo_data, converted;
    VKBufferReferenceUniquePtr buffer_ref(nullptr, [](VKBufferReference* ptr) { delete ptr; });
    if (has_pbo) {
        // A pointer is a byte offset when GL_PIXEL_UNPACK_BUFFER is bound.
        finish();
        const auto& buffer_payload = pbo->get_payload();
        size_t stride, offset, required;
        if (!TextureUpload::source_layout(width, height, TextureUpload::components(format), unpack, stride, offset, required)) {
            error(ErrorCode::Invalid_Operation); return;
        }
        const auto pointer_offset = reinterpret_cast<uintptr_t>(pixels);
        const auto buffer_size = m_frontend_ptr->get_buffer_manager_ptr()->get_buffer_size(buffer_payload.id, nullptr);
        if (pointer_offset > buffer_size || required > buffer_size - pointer_offset ||
            m_frontend_ptr->get_buffer_manager_ptr()->get_buffer_map_pointer(buffer_payload.id, nullptr)) {
            error(ErrorCode::Invalid_Operation); return;
        }
        auto latest = m_frontend_ptr->get_buffer_manager_ptr()->acquire_current_latest_snapshot_reference(buffer_payload.id);
        const auto& latest_payload = latest->get_payload();
        buffer_ref = m_buffer_manager_ptr->acquire_object(latest_payload.id, latest_payload.object_creation_time, latest_payload.time_marker);
        pbo_data.resize(required);
        if (!buffer_ref || !buffer_ref->get_payload().buffer_ptr->read(pointer_offset, required, pbo_data.data(), m_device_ptr->get_queue(Anvil::QueueFamilyType::UNIVERSAL, 0))) {
            error(ErrorCode::Invalid_Operation); return;
        }
        pixels = pbo_data.data();
    }
    if (!TextureUpload::convert(pixels, width, height, format, type, unpack, channels, bgra, converted)) {
        error(ErrorCode::Invalid_Operation); return;
    }
    // Copy client bytes before returning; the scheduler preserves upload/draw order.
    m_scheduler_ptr->submit(CommandBaseUniquePtr(new UploadTexture2DCommand(
        std::move(reference), level, x, y, width, height, std::move(converted), layer)));
}

void OpenGL::VKBackend::upload_texture_3d(GLuint id, GLint level, GLint x, GLint y, GLint z,
                                         GLsizei width, GLsizei height, GLsizei depth,
                                         PixelFormat format, PixelType type, const void* pixels,
                                         bool allocate_only)
{
    PerfScope profile("texture_upload", &m_profile_upload_ms);
    ++m_profile_uploads;
    auto state_manager = m_frontend_ptr->get_state_manager_ptr();
    auto error = [&](ErrorCode code) { state_manager->set_error(code); };
    if (level < 0 || x < 0 || y < 0 || z < 0 || width < 0 || height < 0 || depth < 0) {
        error(ErrorCode::Invalid_Value); return;
    }
    if (!width || !height || !depth) return;
    auto textures = m_frontend_ptr->get_texture_manager_ptr();
    TextureTarget target;
    textures->get_texture_target(id, &target);
    if (target != TextureTarget::_3D) { error(ErrorCode::Invalid_Operation); return; }
    auto reference = textures->acquire_current_latest_snapshot_reference(id);
    const auto& payload = reference->get_payload();
    const std::vector<TextureMipStateUniquePtr>* mips = nullptr;
    textures->get_texture_mip_state_ptr(id, &payload.time_marker, nullptr, &mips);
    if (!mips || size_t(level) >= mips->size() || !mips->at(level) || !mips->at(0) ||
        !mips->at(0)->width || !mips->at(0)->height || !mips->at(0)->depth) {
        error(ErrorCode::Invalid_Operation); return;
    }
    const auto& base = *mips->at(0);
    const auto& mip = *mips->at(level);
    if (uint64_t(x) + width > mip.width || uint64_t(y) + height > mip.height || uint64_t(z) + depth > mip.depth) {
        error(ErrorCode::Invalid_Value); return;
    }
    const auto shift = std::min(level, 31);
    if (mip.width != std::max(1u, base.width >> shift) || mip.height != std::max(1u, base.height >> shift) ||
        mip.depth != std::max(1u, base.depth >> shift) || mip.internal_format != base.internal_format) {
        error(ErrorCode::Invalid_Operation); return;
    }
    const auto destination_format = m_format_manager_ptr->get_best_fit_anvil_format(
        base.internal_format, Anvil::FormatFeatureFlagBits::SAMPLED_IMAGE_BIT);
    const auto* state = state_manager->get_state();
    const auto* pbo = state->nonindexed_buffer_proxy_binding_ptrs[static_cast<size_t>(BufferTarget::Pixel_Unpack_Buffer)].get();
    const bool has_pbo = pbo && pbo->get_payload().id != 0;
    std::vector<uint8_t> converted;
    if (!has_pbo && !pixels) {
        if (!allocate_only) { error(ErrorCode::Invalid_Value); return; }
    } else {
        unsigned channels = 0, component_bytes = 0;
        PixelType required_type = PixelType::Unknown;
        uint32_t alpha = 0;
        switch (destination_format) {
            case Anvil::Format::R8_UNORM: channels = 1; break;
            case Anvil::Format::R8G8_UNORM: channels = 2; break;
            case Anvil::Format::R8G8B8_UNORM: channels = 3; break;
            case Anvil::Format::R8G8B8A8_UNORM: channels = 4; break;
            case Anvil::Format::R16_SFLOAT: channels = 1; component_bytes = 2; break;
            case Anvil::Format::R16G16_SFLOAT: channels = 2; component_bytes = 2; break;
            case Anvil::Format::R16G16B16_SFLOAT: channels = 3; component_bytes = 2; break;
            case Anvil::Format::R16G16B16A16_SFLOAT: channels = 4; component_bytes = 2; break;
            case Anvil::Format::R32_SFLOAT: channels = 1; component_bytes = 4; break;
            case Anvil::Format::R32G32_SFLOAT: channels = 2; component_bytes = 4; break;
            case Anvil::Format::R32G32B32_SFLOAT: channels = 3; component_bytes = 4; break;
            case Anvil::Format::R32G32B32A32_SFLOAT: channels = 4; component_bytes = 4; break;
            default: error(ErrorCode::Invalid_Operation); return;
        }
        if (!component_bytes) { component_bytes = 1; required_type = PixelType::Unsigned_Byte; alpha = 255; }
        else if (component_bytes == 2) { required_type = PixelType::Half_Float; alpha = 0x3c00; }
        else { required_type = PixelType::Float; alpha = 0x3f800000; }
        const auto src_channels = TextureUpload::components(format);
        if (type != required_type || !src_channels || format == PixelFormat::BGR || format == PixelFormat::BGRA) {
            error(ErrorCode::Invalid_Operation); return;
        }
        const auto& pixel_store = state_manager->get_pixel_store_state();
        TextureUpload::Unpack unpack = {pixel_store.unpack_alignment, pixel_store.unpack_row_length,
            pixel_store.unpack_skip_rows, pixel_store.unpack_skip_pixels, pixel_store.unpack_swap_bytes};
        std::vector<uint8_t> pbo_data;
        if (has_pbo) {
            finish();
            size_t stride, image_stride, offset, required;
            if (!TextureUpload::volume_layout(width, height, depth, src_channels * component_bytes, unpack,
                    pixel_store.unpack_image_height, pixel_store.unpack_skip_images, stride, image_stride, offset, required)) {
                error(ErrorCode::Invalid_Operation); return;
            }
            const auto& buffer_payload = pbo->get_payload();
            const auto pointer_offset = reinterpret_cast<uintptr_t>(pixels);
            const auto buffer_size = m_frontend_ptr->get_buffer_manager_ptr()->get_buffer_size(buffer_payload.id, nullptr);
            if (pointer_offset > buffer_size || required > buffer_size - pointer_offset ||
                m_frontend_ptr->get_buffer_manager_ptr()->get_buffer_map_pointer(buffer_payload.id, nullptr)) {
                error(ErrorCode::Invalid_Operation); return;
            }
            auto latest = m_frontend_ptr->get_buffer_manager_ptr()->acquire_current_latest_snapshot_reference(buffer_payload.id);
            const auto& latest_payload = latest->get_payload();
            auto buffer = m_buffer_manager_ptr->acquire_object(latest_payload.id, latest_payload.object_creation_time, latest_payload.time_marker);
            pbo_data.resize(required);
            if (!buffer || !buffer->get_payload().buffer_ptr->read(pointer_offset, required, pbo_data.data(),
                    m_device_ptr->get_queue(Anvil::QueueFamilyType::UNIVERSAL, 0))) {
                error(ErrorCode::Invalid_Operation); return;
            }
            pixels = pbo_data.data();
        }
        if (!TextureUpload::copy_volume(pixels, width, height, depth, src_channels, channels, component_bytes, alpha,
                unpack, pixel_store.unpack_image_height, pixel_store.unpack_skip_images, converted)) {
            error(ErrorCode::Invalid_Operation); return;
        }
    }
    auto command = new UploadTexture2DCommand(std::move(reference), level, x, y, width, height, std::move(converted));
    command->z = z;
    command->depth = depth;
    m_scheduler_ptr->submit(CommandBaseUniquePtr(command));
}

void OpenGL::VKBackend::tex_image_3d(const GLuint&                 in_id,
                                     const GLint&                  in_level,
                                     const OpenGL::InternalFormat& in_internalformat,
                                     const GLsizei&                in_width,
                                     const GLsizei&                in_height,
                                     const GLsizei&                in_depth,
                                     const GLint&                  in_border,
                                     const OpenGL::PixelFormat&    in_format,
                                     const OpenGL::PixelType&      in_type,
                                     const void*                   in_pixels_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    upload_texture_3d(in_id, in_level, 0, 0, 0, in_width, in_height, in_depth, in_format, in_type, in_pixels_ptr, true);
}

void OpenGL::VKBackend::tex_sub_image_1d(const GLuint&              in_id,
                                         const GLint&               in_level,
                                         const GLint&               in_xoffset,
                                         const GLsizei&             in_width,
                                         const OpenGL::PixelFormat& in_format,
                                         const OpenGL::PixelType&   in_type,
                                         const void*                in_pixels)
{
    FUN_ENTRY(DEBUG_DEPTH);
    vkgl_not_implemented();
}

void OpenGL::VKBackend::tex_sub_image_2d(const GLuint&              in_id,
                                         const GLint&               in_level,
                                         const GLint&               in_xoffset,
                                         const GLint&               in_yoffset,
                                         const GLsizei&             in_width,
                                         const GLsizei&             in_height,
                                         const OpenGL::PixelFormat& in_format,
                                         const OpenGL::PixelType&   in_type,
                                         const void*                in_pixels,
                              uint32_t in_layer)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    upload_texture_2d(in_id, in_level, in_xoffset, in_yoffset, in_width, in_height, in_format, in_type, in_pixels, false, in_layer);
}

void OpenGL::VKBackend::tex_sub_image_3d(const GLuint&              in_id,
                                         const GLint&               in_level,
                                         const GLint&               in_xoffset,
                                         const GLint&               in_yoffset,
                                         const GLint&               in_zoffset,
                                         const GLsizei&             in_width,
                                         const GLsizei&             in_height,
                                         const GLsizei&             in_depth,
                                         const OpenGL::PixelFormat& in_format,
                                         const OpenGL::PixelType&   in_type,
                                         const void*                in_pixels)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    upload_texture_3d(in_id, in_level, in_xoffset, in_yoffset, in_zoffset, in_width, in_height, in_depth, in_format, in_type, in_pixels, false);
}

void OpenGL::VKBackend::generate_mipmap(const GLuint&              in_id)
{
    FUN_ENTRY(DEBUG_DEPTH);
    auto textures = m_frontend_ptr->get_texture_manager_ptr();
    auto errors = m_frontend_ptr->get_state_manager_ptr();
    const TextureState* state = nullptr;
    const std::vector<TextureMipStateUniquePtr>* mips = nullptr;
    uint32_t layers = 0;
    TextureTarget target;
    textures->get_texture_target(in_id, &target);
    textures->get_texture_state_ptr(in_id, nullptr, &state);
    textures->get_texture_mip_state_ptr(in_id, nullptr, &layers, &mips);
    if (target != TextureTarget::_2D || !state || !mips || state->base_level < 0 ||
        uint32_t(state->base_level) >= mips->size() || !mips->at(state->base_level)) {
        errors->set_error(ErrorCode::Invalid_Operation); return;
    }
    const auto base = uint32_t(state->base_level);
    const auto max_level = state->max_level;
    const auto mip = *mips->at(base);
    if (!mip.width || !mip.height || max_level < int32_t(base)) {
        errors->set_error(ErrorCode::Invalid_Operation); return;
    }
    auto reference = textures->acquire_current_latest_snapshot_reference(in_id);
    const auto& payload = reference->get_payload();
    auto image = m_image_manager_ptr->acquire_object(payload.id, payload.object_creation_time, payload.time_marker);
    if (!image) { errors->set_error(ErrorCode::Out_Of_Memory); return; }
    const auto vk_image = image->get_payload().image_ptr;
    const auto format = vk_image->get_create_info_ptr()->get_format();
    const auto features = m_device_ptr->get_physical_device_format_properties(format).optimal_tiling_capabilities;
    const auto aspects = vk_image->get_subresource_range().aspect_mask;
    const bool depth_draw = (aspects & Anvil::ImageAspectFlagBits::DEPTH_BIT) != 0 &&
        ((features & Anvil::FormatFeatureFlagBits::BLIT_SRC_BIT) == 0 || (features & Anvil::FormatFeatureFlagBits::BLIT_DST_BIT) == 0);
    if ((aspects & (Anvil::ImageAspectFlagBits::COLOR_BIT | Anvil::ImageAspectFlagBits::DEPTH_BIT)) == 0 ||
        vk_image->get_create_info_ptr()->get_sample_count() != Anvil::SampleCountFlagBits::_1_BIT ||
        (!depth_draw && ((features & Anvil::FormatFeatureFlagBits::BLIT_SRC_BIT) == 0 ||
                        (features & Anvil::FormatFeatureFlagBits::BLIT_DST_BIT) == 0))) {
        errors->set_error(ErrorCode::Invalid_Operation); return;
    }
    uint32_t last = base;
    for (auto size = std::max(mip.width, mip.height); size > 1 && last < uint32_t(max_level); size >>= 1) ++last;
    if (last >= vk_image->get_n_mipmaps()) { errors->set_error(ErrorCode::Invalid_Operation); return; }
    if (last == base) return;
    std::shared_ptr<DepthMipmapDraw> depth_mipmap;
    if (depth_draw) {
        auto& pipeline = m_depth_mipmap_pipelines[format];
        if (!pipeline) pipeline = DepthMipmapPipeline::create(m_device_ptr.get(), static_cast<VkFormat>(format));
        if (!pipeline) { errors->set_error(ErrorCode::Out_Of_Memory); return; }
        depth_mipmap = m_image_manager_ptr->get_depth_mipmap(image.get(), pipeline, base, last);
        if (!depth_mipmap) { errors->set_error(ErrorCode::Out_Of_Memory); return; }
    }
    for (uint32_t level = base + 1; level <= last; ++level)
        textures->set_texture_mip_properties(in_id, level, mip.internal_format,
            std::max(1u, mip.width >> (level - base)), std::max(1u, mip.height >> (level - base)),
            mip.depth, 0, mip.samples, mip.fixed_sample_locations);
    auto command = new GenerateMipmapCommand(textures->acquire_current_latest_snapshot_reference(in_id));
    command->image = std::move(image);
    command->depth_draw = std::move(depth_mipmap);
    command->base = base; command->last = last;
    const auto format_type = Anvil::Formats::get_format_type(format);
    command->linear = aspects == Anvil::ImageAspectFlagBits::COLOR_BIT &&
        format_type != Anvil::FormatType::SINT && format_type != Anvil::FormatType::UINT &&
        (features & Anvil::FormatFeatureFlagBits::SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
    m_scheduler_ptr->submit(CommandBaseUniquePtr(command, std::default_delete<CommandBase>()));
}

void OpenGL::VKBackend::update_uniform_data(const GLuint&              in_id,
                        						const GLint&				in_location,
                        						const GLsizei&				in_count,
                        						const void*					in_data_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    // GL explicitly permits updates to location -1 (an inactive uniform).
    if (in_location == -1 || in_count == 0) return;
    auto* state_manager = m_frontend_ptr->get_state_manager_ptr();
    if (in_id == 0 || in_count < 0) {
        state_manager->set_error(in_count < 0 ? ErrorCode::Invalid_Value : ErrorCode::Invalid_Operation);
        return;
    }
    
    bool result 						= false;
    uint32_t n_binding 					= UINT_MAX;
    auto 		frontend_program_reference_ptr = m_frontend_ptr->get_program_manager_ptr()->acquire_current_latest_snapshot_reference(in_id);
    vkgl_assert(frontend_program_reference_ptr != nullptr);
    
    const OpenGL::PostLinkData* post_link_data_ptr = nullptr;
    {
        m_frontend_ptr->get_program_manager_ptr()->get_program_post_link_data_ptr(frontend_program_reference_ptr->get_payload().id,
        																&frontend_program_reference_ptr->get_payload().time_marker,
        																&post_link_data_ptr);
        if (!post_link_data_ptr) {
            state_manager->set_error(ErrorCode::Invalid_Operation);
            return;
        }
    }
    
    OpenGL::SPIRVBlobID spirv_id = UINT32_MAX;
    {
        result = m_spirv_manager_ptr->get_spirv_blob_id_for_program_reference(frontend_program_reference_ptr->get_payload().id,
        																frontend_program_reference_ptr->get_payload().time_marker,
        																&spirv_id);
        if (!result) {
            state_manager->set_error(ErrorCode::Invalid_Operation);
            return;
        }
    }
	
	auto uniform_resources_ptr = m_spirv_manager_ptr->get_uniform_resources(spirv_id);
	if (!uniform_resources_ptr) {
        state_manager->set_error(ErrorCode::Invalid_Operation);
        return;
    }
	
    if (in_location < 0 || static_cast<size_t>(in_location) >= post_link_data_ptr->active_uniforms.size()) return;
    int32_t elements_num = std::min(in_count, static_cast<GLsizei>(post_link_data_ptr->active_uniforms.at(in_location).size));
    if (elements_num <= 0) return;
	
	{
		auto& current_active_uniform = post_link_data_ptr->active_uniforms.at(in_location);
    	{
			if (current_active_uniform.binding_point >= 0)
			{
				n_binding = current_active_uniform.binding_point;
			}
			else if (current_active_uniform.uniform_block_index >= 0)
			{
				auto& current_active_uniform_block = post_link_data_ptr->active_uniform_blocks.at(current_active_uniform.uniform_block_index);
				
				n_binding = current_active_uniform_block.binding_point;
    		}
            if (n_binding >= uniform_resources_ptr->size()) {
                state_manager->set_error(ErrorCode::Invalid_Operation);
                return;
            }
        }
	}
	
	
	auto is_sampler = uniform_resources_ptr->at(n_binding).is_sampler;
	if (is_sampler)
	{
    	auto& samplers = uniform_resources_ptr->at(n_binding).samplers;
    	elements_num = std::min((int)elements_num,
    							(int)samplers.size() );
    	
		int32_t* texture_units = new int32_t[elements_num];
		
		memcpy(texture_units,
				in_data_ptr,
				elements_num * sizeof(*texture_units));
		
		for (int n = 0;
				n < elements_num;
				++n)
		{
			auto& current_sampler = samplers.at(n);
			
			current_sampler.texture_unit = texture_units[n];
		}
		
		delete[] texture_units;
	}
	else
	{
        if (uniform_resources_ptr->at(n_binding).buffer_blocks.empty()) {
            state_manager->set_error(ErrorCode::Invalid_Operation);
            return;
        }
        auto& block = uniform_resources_ptr->at(n_binding).buffer_blocks.at(0);
        if (!block.is_default_uniform_buffer || !block.snapshot) return;
        const auto& uniform = post_link_data_ptr->active_uniforms.at(in_location);
        const auto& info = block.buffers.at(post_link_data_ptr->index_to_ub_and_uniform_index_pair.at(in_location).second);
        uint32_t columns = 1, rows = 1;
        switch (uniform.type) {
            case VariableType::Mat2: columns = rows = 2; break;
            case VariableType::Mat3: columns = rows = 3; break;
            case VariableType::Mat4: columns = rows = 4; break;
            case VariableType::Mat2x3: columns = 2; rows = 3; break;
            case VariableType::Mat2x4: columns = 2; rows = 4; break;
            case VariableType::Mat3x2: columns = 3; rows = 2; break;
            case VariableType::Mat3x4: columns = 3; rows = 4; break;
            case VariableType::Mat4x2: columns = 4; rows = 2; break;
            case VariableType::Mat4x3: columns = 4; rows = 3; break;
            default: break;
        }
        auto bytes = block.snapshot->bytes;
        if (!OpenGL::UniformData::write(bytes, info.buffer_offset, elements_num,
                info.buffer_element_size, uniform.array_stride > 0 ? uniform.array_stride : 0,
                columns, rows, in_data_ptr)) return;
        if (bytes != block.snapshot->bytes) {
            auto snapshot = std::make_shared<OpenGL::UniformBufferSnapshot>();
            snapshot->bytes = std::move(bytes);
            block.snapshot = std::move(snapshot);
        }
	}
}

bool OpenGL::VKBackend::unmap_buffer(const GLuint& in_id)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto it = m_mapped_buffers.find(in_id);
    if (it == m_mapped_buffers.end()) {
        m_frontend_ptr->get_state_manager_ptr()->set_error(ErrorCode::Invalid_Operation); return false;
    }
    auto& mapping = it->second;
    if ((mapping.flags & GL_MAP_WRITE_BIT) && !(mapping.flags & GL_MAP_FLUSH_EXPLICIT_BIT))
        buffer_sub_data(in_id, mapping.offset, mapping.bytes.size(), mapping.bytes.data());
    m_frontend_ptr->get_buffer_manager_ptr()->set_mapping(in_id, nullptr, 0, 0, mapping.access, 0);
    m_mapped_buffers.erase(it);
    return true;
}

void OpenGL::VKBackend::validate_program(const GLuint& in_program_id)
{
    FUN_ENTRY(DEBUG_DEPTH);
    auto programs = m_frontend_ptr->get_program_manager_ptr();
    auto state = m_frontend_ptr->get_state_manager_ptr();
    if (!programs->has_object(in_program_id)) { state->set_error(ErrorCode::Invalid_Value); return; }
    SPIRVBlobID blob = UINT32_MAX;
    bool linked = false;
    const PostLinkData* post = nullptr;
    if (!programs->get_program_backend_spirv_blob_id(in_program_id, nullptr, &blob) || blob == UINT32_MAX ||
        !m_spirv_manager_ptr->get_program_link_status(blob, &linked, nullptr) || !linked) {
        programs->set_validation_result(in_program_id, false, "Program has no successfully linked executable."); return;
    }
    programs->get_program_post_link_data_ptr(in_program_id, nullptr, &post);
    if (!post || !m_spirv_manager_ptr->build_uniform_resources(blob, post)) {
        programs->set_validation_result(in_program_id, false, "Program resources could not be allocated."); return;
    }
    auto resources = m_spirv_manager_ptr->get_uniform_resources(blob);
    std::unordered_map<uint32_t, VariableType> sampler_types;
    for (const auto& uniform : post->active_uniforms) {
        if (uniform.binding_point < 0 || uint32_t(uniform.binding_point) >= resources->size()) continue;
        const auto& resource = resources->at(uniform.binding_point);
        if (!resource.is_sampler) continue;
        for (const auto& sampler : resource.samplers) {
            if (sampler.texture_unit >= m_frontend_ptr->get_limits_ptr()->get_max_combined_texture_image_units()) {
                programs->set_validation_result(in_program_id, false, "Sampler texture unit exceeds the context limit."); return;
            }
            const auto previous = sampler_types.emplace(sampler.texture_unit, uniform.type);
            if (!previous.second && previous.first->second != uniform.type) {
                programs->set_validation_result(in_program_id, false, "Different sampler types use the same texture unit."); return;
            }
        }
    }
    programs->set_validation_result(in_program_id, true, "");
}

bool OpenGL::VKBackend::update_texture_reference_for_uniform_resources(const OpenGL::SPIRVBlobID& in_spirv_id, const OpenGL::ContextState* frontend_context_state_ptr, OpenGL::GLContextStateBindingReferences* bindings)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    const auto* resources = m_spirv_manager_ptr->get_uniform_resources(in_spirv_id);
    vkgl_assert(resources->empty() || frontend_context_state_ptr != nullptr);
    const bool captured = bindings->capture_uniform_resources(*resources, [this, frontend_context_state_ptr, bindings](TextureUnit texture_unit, uint32_t binding, TextureTarget target) -> std::shared_ptr<GLTextureReference> {
        if (texture_unit >= frontend_context_state_ptr->texture_image_units.size()) {
            fprintf(stderr, "VKGL invalid sampler unit=%u binding=%u program=%u\n", texture_unit, binding, frontend_context_state_ptr->program_proxy_reference_ptr->get_payload().id);
            m_frontend_ptr->get_state_manager_ptr()->set_error(OpenGL::ErrorCode::Invalid_Operation);
            return nullptr;
        }
        const auto& unit = frontend_context_state_ptr->texture_image_units[texture_unit];
        GLuint texture_id = 0;
        switch (target) {
            case TextureTarget::_1D: texture_id = unit.binding_1d; break;
            case TextureTarget::_1D_Array: texture_id = unit.binding_1d_array; break;
            case TextureTarget::_2D: texture_id = unit.binding_2d; break;
            case TextureTarget::_2D_Array: texture_id = unit.binding_2d_array; break;
            case TextureTarget::_2D_Multisample: texture_id = unit.binding_2d_multisample; break;
            case TextureTarget::_2D_Multisample_Array: texture_id = unit.binding_2d_multisample_array; break;
            case TextureTarget::_3D: texture_id = unit.binding_3d; break;
            case TextureTarget::Cube_Map: texture_id = unit.binding_cube_map; break;
            case TextureTarget::Rectangle: texture_id = unit.binding_rectangle; break;
            case TextureTarget::Texture_Buffer: texture_id = unit.binding_texture_buffer; break;
            default: return nullptr;
        }
        if (texture_id == 0) return nullptr;
        auto* textures = m_frontend_ptr->get_texture_manager_ptr();
        auto sampler = textures->capture_sampler(texture_unit);
        if (sampler) {
            bindings->sampled_samplers.resize(bindings->sampled_textures.size() + 1);
            bindings->sampled_samplers.back() = std::move(sampler);
        }
        return textures->acquire_shared_latest_snapshot_reference(texture_id);
    });
    if (!captured) return false;
    for (size_t r = 0; r < resources->size(); ++r) {
        const auto& resource = resources->at(r);
        if (resource.binding == UINT32_MAX || !resource.is_sampler) continue;
        for (size_t i = 0; i < resource.samplers.size(); ++i) {
            if (resource.samplers[i].target != TextureTarget::Texture_Buffer) continue;
            if (bindings->texel_buffer_references.empty()) {
                bindings->texel_buffer_references.resize(bindings->sampled_textures.size());
                bindings->texel_buffer_formats.resize(bindings->sampled_textures.size(), InternalFormat::Unknown);
            }
            const auto slot = bindings->uniform_resource_ranges[r].offset + i;
            const auto& texture = bindings->sampled_textures[slot]->get_payload();
            const GLBufferReference* buffer = nullptr;
            m_frontend_ptr->get_texture_manager_ptr()->get_texture_buffer(texture.id, &texture.time_marker,
                &buffer, &bindings->texel_buffer_formats[slot]);
            if (!buffer || !buffer->get_payload().id) return false;
            bindings->texel_buffer_references[slot] = m_frontend_ptr->get_buffer_manager_ptr()->acquire_current_latest_snapshot_reference(buffer->get_payload().id);
        }
    }
    const auto& program = bindings->program_payload;
    const AttributeLocationBindingMap* attributes = nullptr;
    const FragDataLocationMap* fragments = nullptr;
    const std::unordered_map<uint32_t, uint32_t>* block_bindings = nullptr;
    m_frontend_ptr->get_program_manager_ptr()->get_program_link_time_properties(
        program.id, &program.time_marker, &attributes, &fragments, &block_bindings);
    for (size_t r = 0; r < resources->size(); ++r) {
        const auto& resource = resources->at(r);
        if (resource.binding == UINT32_MAX || resource.is_sampler) continue;
        for (size_t i = 0; i < resource.buffer_blocks.size(); ++i) {
            const auto& block = resource.buffer_blocks[i];
            if (block.is_default_uniform_buffer) continue;
            if (bindings->uniform_buffer_references.empty())
                bindings->uniform_buffer_references.resize(bindings->uniform_snapshots.size());
            uint32_t index = 0;
            if (block_bindings) {
                auto mapping = block_bindings->find(block.uniform_block_index);
                if (mapping != block_bindings->end()) index = mapping->second;
            }
            auto binding = frontend_context_state_ptr->indexed_buffer_proxy_binding_ptrs.find(
                IndexedBufferTarget(BufferTarget::Uniform_Buffer, index));
            if (binding == frontend_context_state_ptr->indexed_buffer_proxy_binding_ptrs.end() || !binding->second.reference_ptr) {
                return false;
            }
            const auto& source = binding->second;
            auto reference = source.reference_ptr->clone();
            const auto size = m_frontend_ptr->get_buffer_manager_ptr()->get_buffer_size(reference->get_payload().id, &reference->get_payload().time_marker);
            const size_t offset = source.start_offset == SIZE_MAX ? 0 : source.start_offset;
            if (offset > size || block.data_size > size - offset || (source.size != SIZE_MAX && block.data_size > source.size)) {
                return false;
            }
            const size_t slot = bindings->uniform_resource_ranges[r].offset + i;
            auto snapshot = std::make_shared<UniformBufferSnapshot>();
            snapshot->offset = offset;
            snapshot->range = block.data_size;
            bindings->uniform_snapshots[slot] = std::move(snapshot);
            bindings->uniform_buffer_references[slot] = std::move(reference);
        }
    }
    return true;
}
