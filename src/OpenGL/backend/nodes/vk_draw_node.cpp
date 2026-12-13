/* VKGL (c) 2018 Dominik Witczak
 *
 * This code is licensed under MIT license (see LICENSE.txt for details)
 */
#include "Anvil/include/misc/buffer_create_info.h"
#include "Anvil/include/misc/image_view_create_info.h"
#include "Anvil/include/misc/image_create_info.h"
#include "Anvil/include/wrappers/image.h"
#include "Anvil/include/wrappers/buffer.h"
#include "Anvil/include/wrappers/image_view.h"
#include "Anvil/include/wrappers/command_buffer.h"
#include "Anvil/include/wrappers/memory_block.h"
#include "Anvil/include/wrappers/swapchain.h"
#include "Anvil/include/wrappers/graphics_pipeline_manager.h"
#include "OpenGL/backend/nodes/vk_draw_node.h"
#include "OpenGL/perf_scope.h"
#include "OpenGL/backend/vk_buffer_manager.h"
#include "OpenGL/backend/vk_format_manager.h"
#include "Anvil/include/misc/buffer_view_create_info.h"
#include "Anvil/include/wrappers/buffer_view.h"
#include "OpenGL/backend/vk_image_manager.h"
#include "OpenGL/backend/vk_gfx_pipeline_manager.h"
#include "OpenGL/backend/vk_spirv_manager.h"
#include "OpenGL/frontend/gl_buffer_manager.h"
#include "OpenGL/frontend/gl_texture_manager.h"
#include "OpenGL/frontend/gl_framebuffer_manager.h"
#include "OpenGL/frontend/gl_program_manager.h"
#include "OpenGL/frontend/gl_state_manager.h"
#include "OpenGL/frontend/gl_vao_manager.h"
#include "OpenGL/frontend/gl_limits.h"
#include "OpenGL/types.h"
#include "OpenGL/utils_enum.h"
#include "OpenGL/draw_geometry.h"
#include "OpenGL/converters.h"
#include "OpenGL/uniform_data.h"

OpenGL::VKNodes::Draw::Draw(const DrawType&                                  in_type,
                            const IContextObjectManagers*                    in_frontend_ptr,
                            OpenGL::IBackend*                                in_backend_ptr,
                            OpenGL::GLContextStateReferenceUniquePtr         in_frontend_context_state_reference_ptr,
                            OpenGL::GLContextStateBindingReferencesUniquePtr in_frontend_context_state_binding_references_ptr)
    :m_backend_ptr                                  (in_backend_ptr),
     m_frontend_context_state_binding_references_ptr(std::move(in_frontend_context_state_binding_references_ptr) ),
     m_frontend_context_state_reference_ptr         (std::move(in_frontend_context_state_reference_ptr) ),
     m_frontend_ptr                                 (in_frontend_ptr),
     m_type                                         (in_type)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    m_info_ptr.reset(new OpenGL::VKFrameGraphNodeInfo() );
    vkgl_assert(m_info_ptr != nullptr);

    m_frontend_context_state_ptr = m_frontend_ptr->get_state_manager_ptr()->get_state(m_frontend_context_state_reference_ptr->get_payload().time_marker);
    vkgl_assert(m_frontend_context_state_ptr != nullptr);

}

OpenGL::VKNodes::Draw::~Draw()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* Stub */
}

OpenGL::VKFrameGraphNodeUniquePtr OpenGL::VKNodes::Draw::create(const DrawType&                                  in_type,
                                                                const IContextObjectManagers*                    in_frontend_ptr,
                                                                IBackend*                                        in_backend_ptr,
                                                                OpenGL::GLContextStateReferenceUniquePtr         in_frontend_context_state_reference_ptr,
                                                                OpenGL::GLContextStateBindingReferencesUniquePtr in_frontend_context_state_binding_references_ptr,
                                                                const GLint&                                     in_first,
                                                                const GLsizei&                                   in_count,
                                                                const OpenGL::DrawCallMode&                      in_mode,
                                                                const OpenGL::DrawCallIndexType&                 in_opt_index_data_type,
                                                                const GLuint&                                    in_opt_index_buffer_offset, GLsizei instances,
                                                                std::vector<DrawGeometry::IndexedRange> ranges)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    OpenGL::VKFrameGraphNodeUniquePtr result_ptr(nullptr,
                                                 std::default_delete<OpenGL::IVKFrameGraphNode>() );

    result_ptr.reset(new OpenGL::VKNodes::Draw(in_type,
                                               in_frontend_ptr,
                                               in_backend_ptr,
                                               std::move(in_frontend_context_state_reference_ptr),
                                               std::move(in_frontend_context_state_binding_references_ptr) ) );
    vkgl_assert(result_ptr != nullptr);

    {
        auto new_node_ptr = dynamic_cast<OpenGL::VKNodes::Draw*>(result_ptr.get() );

        if (in_type == DrawType::Indexed)
        {
            vkgl_assert(in_opt_index_data_type == OpenGL::DrawCallIndexType::Unsigned_Int    || //< todo: Add support for U8 indices.
                        in_opt_index_data_type == OpenGL::DrawCallIndexType::Unsigned_Short);
        }

        new_node_ptr->m_args.instances           = instances;
        new_node_ptr->m_args.count               = in_count;
        new_node_ptr->m_args.first               = in_first;
        new_node_ptr->m_args.index_buffer_offset = in_opt_index_buffer_offset;
        new_node_ptr->m_args.index_data_type     = in_opt_index_data_type;
        new_node_ptr->m_args.mode                = in_mode;
        new_node_ptr->m_ranges                   = std::move(ranges);
        if (!new_node_ptr->init_info()) return nullptr;
    }

    return result_ptr;
}

bool OpenGL::VKNodes::Draw::init_info()
{
    FUN_ENTRY(DEBUG_DEPTH);
    auto& constants = m_frontend_context_state_binding_references_ptr->vertex_constants;
    constants = m_frontend_context_state_ptr->vertex_constants;
    const auto& program = m_frontend_context_state_binding_references_ptr->program_payload;
    // The resolved context retains this program snapshot until the draw retires.
    auto& link = m_post_link_data;
    m_frontend_ptr->get_program_manager_ptr()->get_program_post_link_data_ptr(program.id, &program.time_marker, &link);
    const auto* frontend_vao_state_ptr = m_frontend_context_state_binding_references_ptr->vao_state;
    vkgl_assert(frontend_vao_state_ptr != nullptr);
    const auto& bindings = *m_frontend_context_state_binding_references_ptr;
    // Reserve the common vertex/index + color/depth + sampled image inputs once.
    const size_t attachments = 2;
    m_info_ptr->inputs.reserve(bindings.owned_vertex_buffer_references.size() + (m_type == DrawType::Indexed) +
                               bindings.uniform_buffer_references.size() + attachments + bindings.sampled_textures.size());
    m_info_ptr->outputs.reserve(attachments);
    m_backend_image_reference_ptrs.reserve(attachments);
    bool copied = false;
    if (link && constants) for (const auto& attribute : link->active_attributes) {
        const auto location = attribute.location;
        if (location < 0 || size_t(location) >= frontend_vao_state_ptr->vertex_attribute_arrays.size() || frontend_vao_state_ptr->vertex_attribute_arrays[location].enabled) continue;
        const auto type = attribute.type;
        const bool signed_input = type == VariableType::Int || type == VariableType::Ivec2 || type == VariableType::Ivec3 || type == VariableType::Ivec4;
        const bool unsigned_input = type == VariableType::Uint || type == VariableType::Uvec2 || type == VariableType::Uvec3 || type == VariableType::Uvec4;
        const auto target = signed_input ? GetSetArgumentType::Int : unsigned_input ? GetSetArgumentType::Unsigned_Int : GetSetArgumentType::Float;
        const auto source = m_frontend_context_state_ptr->vertex_constant_types.at(location);
        if (target == source) continue;
        if (!copied) {
            auto converted = std::make_shared<UniformBufferSnapshot>();
            converted->bytes = constants->bytes;
            constants = std::move(converted);
            copied = true;
        }
        OpenGL::Converters::convert(source, m_frontend_context_state_ptr->vertex_constants->bytes.data() + location * 16,
            4, target, constants->bytes.data() + location * 16);
    }
    
    /* NOTE: This function is called from app's rendering thread. */
    auto                                  backend_image_manager_ptr       = m_backend_ptr->get_image_manager_ptr              ();
    auto                                  backend_buffer_manager_ptr       = m_backend_ptr->get_buffer_manager_ptr              ();
    //auto                                  backend_spirv_manager_ptr       = m_backend_ptr->get_spirv_manager_ptr              ();
    //auto                                  backend_gfx_pipeline_manager_ptr = m_backend_ptr->get_gfx_pipeline_manager_ptr        ();
    //auto                                  frontend_texture_manager_ptr      = m_frontend_ptr->get_texture_manager_ptr             ();
    //auto                                  frontend_buffer_manager_ptr      = m_frontend_ptr->get_buffer_manager_ptr             ();
    auto                                  frontend_fb_manager_ptr          = m_frontend_ptr->get_framebuffer_manager_ptr        ();

    vkgl_assert(m_frontend_context_state_ptr != nullptr);


    /* Initialize the info structure:
     *
     * 1a. Expose as inputs any buffers the draw call uses for vertex array fetches. */
    {

        m_owned_buffer_reference_ptrs.reserve(bindings.owned_vertex_buffer_references.size() + bindings.uniform_buffer_references.size());
        m_vertex_buffer_reference_ptrs.resize(frontend_vao_state_ptr->vertex_attribute_arrays.size());
        for (size_t attribute_index = 0; attribute_index < frontend_vao_state_ptr->vertex_attribute_arrays.size(); ++attribute_index)
        {
            const auto& current_vaa = frontend_vao_state_ptr->vertex_attribute_arrays[attribute_index];
            OpenGL::VKBufferReference* backend_buffer_reference_ptr = nullptr;
            const auto& frontend_buffer_reference_ptr = m_frontend_context_state_binding_references_ptr->vertex_buffer_references[attribute_index];

            if (frontend_buffer_reference_ptr == nullptr)
            {
                continue;
            }

            for (size_t previous = 0; previous < attribute_index; ++previous)
            {
                if (m_frontend_context_state_binding_references_ptr->vertex_buffer_references[previous] == frontend_buffer_reference_ptr)
                {
                    backend_buffer_reference_ptr = m_vertex_buffer_reference_ptrs[previous];
                    break;
                }
            }
            if (backend_buffer_reference_ptr == nullptr)
            {
                auto reference = backend_buffer_manager_ptr->acquire_object(frontend_buffer_reference_ptr->get_payload().id,
                                                                            frontend_buffer_reference_ptr->get_payload().object_creation_time,
                                                                            frontend_buffer_reference_ptr->get_payload().time_marker);
                backend_buffer_reference_ptr = reference.get();
                m_owned_buffer_reference_ptrs.push_back(std::move(reference));
            }
            vkgl_assert(backend_buffer_reference_ptr != nullptr);

            const auto offset = reinterpret_cast<VkDeviceSize>(current_vaa.pointer);
            auto existing = std::find_if(m_info_ptr->inputs.begin(), m_info_ptr->inputs.end(),
                [backend_buffer_reference_ptr](const NodeIO& input) {
                    return input.buffer_reference_ptr == backend_buffer_reference_ptr;
                });
            if (existing != m_info_ptr->inputs.end()) {
                const auto start = std::min(existing->buffer_props.start_offset, offset);
                existing->buffer_props.start_offset = start;
                existing->buffer_props.size = backend_buffer_reference_ptr->get_payload().buffer_ptr->get_create_info_ptr()->get_size() - start;
            } else {
                m_info_ptr->inputs.emplace_back(backend_buffer_reference_ptr, offset,
                    backend_buffer_reference_ptr->get_payload().buffer_ptr->get_create_info_ptr()->get_size() - offset,
                    Anvil::PipelineStageFlagBits::VERTEX_INPUT_BIT,
                    Anvil::AccessFlagBits::VERTEX_ATTRIBUTE_READ_BIT);
            }

            m_vertex_buffer_reference_ptrs[attribute_index] = backend_buffer_reference_ptr;
        }
    }

    /* 1b. Same goes for index buffers */
    if (m_type == DrawType::Indexed)
    {
        const auto& index_payload = m_frontend_context_state_binding_references_ptr->index_buffer_reference->get_payload();
        auto backend_index_buffer_reference_ptr = backend_buffer_manager_ptr->acquire_object(index_payload.id,
                                                                                           index_payload.object_creation_time,
                                                                                           index_payload.time_marker);
        const auto  index_size                         = OpenGL::Utils::get_draw_call_index_type_size_per_index(m_args.index_data_type);
        const auto index_buffer_binding_size = m_ranges.empty() ? m_args.count * index_size :
            backend_index_buffer_reference_ptr->get_payload().buffer_ptr->get_create_info_ptr()->get_size();

        vkgl_assert(backend_index_buffer_reference_ptr != nullptr);

        m_info_ptr->inputs.push_back(
            OpenGL::NodeIO(backend_index_buffer_reference_ptr.get(),
                           m_args.index_buffer_offset,
                           index_buffer_binding_size,
                           Anvil::PipelineStageFlagBits::VERTEX_INPUT_BIT,
                           Anvil::AccessFlagBits::INDEX_READ_BIT)
        );

        m_index_buffer_reference_ptr = std::move(backend_index_buffer_reference_ptr);
    }


    for (size_t i = 0; i < m_frontend_context_state_binding_references_ptr->uniform_buffer_references.size(); ++i) {
        const auto& frontend = m_frontend_context_state_binding_references_ptr->uniform_buffer_references[i];
        if (!frontend) continue;
        const auto& payload = frontend->get_payload();
        auto reference = backend_buffer_manager_ptr->acquire_object(payload.id, payload.object_creation_time, payload.time_marker);
        if (!reference) continue;
        const auto& snapshot = m_frontend_context_state_binding_references_ptr->uniform_snapshots[i];
        snapshot->buffer = std::shared_ptr<Anvil::Buffer>(reference->get_payload().buffer_ptr, [](Anvil::Buffer*) {});
        m_info_ptr->inputs.emplace_back(reference.get(), snapshot->offset, snapshot->range,
            Anvil::PipelineStageFlagBits::VERTEX_SHADER_BIT | Anvil::PipelineStageFlagBits::FRAGMENT_SHADER_BIT,
            Anvil::AccessFlagBits::UNIFORM_READ_BIT);
        m_owned_buffer_reference_ptrs.push_back(std::move(reference));
    }

    const auto& texels = m_frontend_context_state_binding_references_ptr->texel_buffer_references;
    m_texel_buffer_views.resize(texels.size());
    for (size_t i = 0; i < texels.size(); ++i) {
        if (!texels[i]) continue;
        const auto& payload = texels[i]->get_payload();
        auto reference = backend_buffer_manager_ptr->acquire_object(payload.id, payload.object_creation_time, payload.time_marker);
        const auto format = m_backend_ptr->get_format_manager_ptr()->get_best_fit_anvil_format(
            m_frontend_context_state_binding_references_ptr->texel_buffer_formats[i], Anvil::FormatFeatureFlagBits::UNIFORM_TEXEL_BUFFER_BIT);
        auto* buffer = reference->get_payload().buffer_ptr;
        m_texel_buffer_views[i] = Anvil::BufferView::create(Anvil::BufferViewCreateInfo::create(
            m_backend_ptr->get_device_ptr(), buffer, format, 0, VK_WHOLE_SIZE));
        m_info_ptr->inputs.emplace_back(reference.get(), 0, buffer->get_create_info_ptr()->get_size(),
            Anvil::PipelineStageFlagBits::VERTEX_SHADER_BIT | Anvil::PipelineStageFlagBits::FRAGMENT_SHADER_BIT,
            Anvil::AccessFlagBits::SHADER_READ_BIT);
        m_owned_buffer_reference_ptrs.push_back(std::move(reference));
    }

    /* 2. Expose any render-targets we modify with the draw call as outputs. They also need to be marked as inputs,
     *    if they need to be read back from prior to being modified (ie. blending is on, etc.)
     */
    {
        auto           fb_state_ptr              = frontend_fb_manager_ptr->get_framebuffer_state(m_frontend_context_state_ptr->draw_framebuffer_proxy_reference_ptr->get_payload().id,
                                                                                                 &m_frontend_context_state_ptr->draw_framebuffer_proxy_reference_ptr->get_payload().time_marker);
        const auto draw_framebuffer_id = m_frontend_context_state_ptr->draw_framebuffer_proxy_reference_ptr->get_payload().id;
        
        if (draw_framebuffer_id == 0)
        {
            const uint32_t n_draw_buffers            			= static_cast<uint32_t>(fb_state_ptr->draw_buffer_per_color_output.size() );
            uint32_t       swapchain_output_location 			= UINT32_MAX;
    
            vkgl_assert(fb_state_ptr != nullptr);
    
            for (uint32_t n_draw_buffer = 0;
                          n_draw_buffer < n_draw_buffers;
                        ++n_draw_buffer)
            {
                const auto& current_draw_buffer = fb_state_ptr->draw_buffer_per_color_output.at(n_draw_buffer);
    
                if (current_draw_buffer == OpenGL::DrawBuffer::None)
                {
                    continue;
                }
    
                switch (current_draw_buffer)
                {
                    case OpenGL::DrawBuffer::Back:
                    {
                        swapchain_output_location = n_draw_buffer;
                        
                        break;
                    }
    
                    case OpenGL::DrawBuffer::Color_Attachment0:
                    case OpenGL::DrawBuffer::Color_Attachment1:
                    case OpenGL::DrawBuffer::Color_Attachment2:
                    case OpenGL::DrawBuffer::Color_Attachment3:
                    case OpenGL::DrawBuffer::Color_Attachment4:
                    case OpenGL::DrawBuffer::Color_Attachment5:
                    case OpenGL::DrawBuffer::Color_Attachment6:
                    case OpenGL::DrawBuffer::Color_Attachment7:
                    {
                        vkgl_not_implemented();
    
                        swapchain_output_location = n_draw_buffer;
                        
                        break;
                    }
    
                    default:
                    {
                        vkgl_assert_fail();
    
                        continue;
                    }
                }
                
                break;
            }
    
            if (swapchain_output_location != UINT32_MAX)
            {
                const bool uses_color_reads    =  (std::any_of(m_frontend_context_state_ptr->draw_buffer_blend.begin(),
                                                    m_frontend_context_state_ptr->draw_buffer_blend.end(), [](const DrawBufferBlendState& b) { return b.enabled; }) ||
                                                   m_frontend_context_state_ptr->is_color_logic_op_enabled);
                const bool uses_color_writes   = ((m_frontend_context_state_ptr->color_writemask_for_draw_buffers) != 0);
                const bool uses_depth_reads    =  (m_frontend_context_state_ptr->is_depth_test_enabled);
                const bool uses_depth_writes   =  (m_frontend_context_state_ptr->is_depth_test_enabled         &&
                                                   m_frontend_context_state_ptr->depth_writemask);
                const bool uses_stencil_reads  =  (m_frontend_context_state_ptr->is_stencil_test_enabled);
                const bool uses_stencil_writes =  (m_frontend_context_state_ptr->is_stencil_test_enabled       &&
                                                  (m_frontend_context_state_ptr->stencil_writemask_back  != 0 ||
                                                   m_frontend_context_state_ptr->stencil_writemask_front != 0));
    
                const auto ds_layout = (uses_depth_writes || uses_stencil_writes) ? Anvil::ImageLayout::DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                                     : (uses_depth_reads || uses_stencil_reads) ? Anvil::ImageLayout::DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                     : Anvil::ImageLayout::UNKNOWN;
    
                const Anvil::PipelineStageFlags pipeline_stages  = (Anvil::PipelineStageFlagBits::COLOR_ATTACHMENT_OUTPUT_BIT)                                                                                                   |
                                                                   ((uses_depth_reads || uses_stencil_reads || uses_depth_writes || uses_stencil_writes) ? Anvil::PipelineStageFlagBits::EARLY_FRAGMENT_TESTS_BIT | Anvil::PipelineStageFlagBits::LATE_FRAGMENT_TESTS_BIT
                                                                                                                : Anvil::PipelineStageFlagBits::NONE);
                const auto                      access_mask      = ((uses_color_reads)                          ? Anvil::AccessFlagBits::COLOR_ATTACHMENT_READ_BIT          : Anvil::AccessFlagBits::NONE)      |
                                                                   ((uses_color_writes)                         ? Anvil::AccessFlagBits::COLOR_ATTACHMENT_WRITE_BIT         : Anvil::AccessFlagBits::NONE)      |
                                                                   ((uses_depth_reads   || uses_stencil_reads)  ? Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_READ_BIT  : Anvil::AccessFlagBits::NONE)      |
                                                                   ((uses_depth_writes  || uses_stencil_writes) ? Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : Anvil::AccessFlagBits::NONE);
                const Anvil::ImageAspectFlags   aspects_accessed = ((uses_color_reads   || uses_color_writes)   ? Anvil::ImageAspectFlagBits::COLOR_BIT                     : Anvil::ImageAspectFlagBits::NONE) |
                                                                   ((uses_depth_reads   || uses_depth_writes)   ? Anvil::ImageAspectFlagBits::DEPTH_BIT                     : Anvil::ImageAspectFlagBits::NONE) |
                                                                   ((uses_stencil_reads || uses_stencil_writes) ? Anvil::ImageAspectFlagBits::STENCIL_BIT                   : Anvil::ImageAspectFlagBits::NONE);
    
                auto new_node_io = OpenGL::NodeIO(nullptr, /* in_alwaysnull_vk_swapchain_reference_ptr */
                                                  aspects_accessed,
                                                  Anvil::ImageLayout::COLOR_ATTACHMENT_OPTIMAL, /* in_color_image_layout */
                                                  ds_layout,
                                                  pipeline_stages,
                                                  access_mask,
                                                  swapchain_output_location);
    
                m_info_ptr->inputs.push_back(new_node_io);
    
                if (uses_color_writes)
                {
                    m_info_ptr->outputs.push_back(new_node_io);
                }
            }
        }
        else
        {
                const bool uses_color_reads    =  (std::any_of(m_frontend_context_state_ptr->draw_buffer_blend.begin(),
                                                    m_frontend_context_state_ptr->draw_buffer_blend.end(), [](const DrawBufferBlendState& b) { return b.enabled; }) ||
                                                   m_frontend_context_state_ptr->is_color_logic_op_enabled);
                const bool uses_color_writes   = ((m_frontend_context_state_ptr->color_writemask_for_draw_buffers) != 0);
                const bool uses_depth_reads    =  (m_frontend_context_state_ptr->is_depth_test_enabled);
                const bool uses_depth_writes   =  (m_frontend_context_state_ptr->is_depth_test_enabled         &&
                                                   m_frontend_context_state_ptr->depth_writemask);
                const bool uses_stencil_reads  =  (m_frontend_context_state_ptr->is_stencil_test_enabled);
                const bool uses_stencil_writes =  (m_frontend_context_state_ptr->is_stencil_test_enabled       &&
                                                  (m_frontend_context_state_ptr->stencil_writemask_back  != 0 ||
                                                   m_frontend_context_state_ptr->stencil_writemask_front != 0));
    
                const auto ds_layout = (uses_depth_writes || uses_stencil_writes) ? Anvil::ImageLayout::DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                                     : (uses_depth_reads || uses_stencil_reads) ? Anvil::ImageLayout::DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                     : Anvil::ImageLayout::UNKNOWN;
    
                const Anvil::PipelineStageFlags pipeline_stages  = (Anvil::PipelineStageFlagBits::COLOR_ATTACHMENT_OUTPUT_BIT)                                                                                                   |
                                                                   ((uses_depth_reads || uses_stencil_reads || uses_depth_writes || uses_stencil_writes) ? Anvil::PipelineStageFlagBits::EARLY_FRAGMENT_TESTS_BIT | Anvil::PipelineStageFlagBits::LATE_FRAGMENT_TESTS_BIT
                                                                                                                : Anvil::PipelineStageFlagBits::NONE);
                const auto                      access_mask      = ((uses_color_reads)                          ? Anvil::AccessFlagBits::COLOR_ATTACHMENT_READ_BIT          : Anvil::AccessFlagBits::NONE)      |
                                                                   ((uses_color_writes)                         ? Anvil::AccessFlagBits::COLOR_ATTACHMENT_WRITE_BIT         : Anvil::AccessFlagBits::NONE)      |
                                                                   ((uses_depth_reads   || uses_stencil_reads)  ? Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_READ_BIT  : Anvil::AccessFlagBits::NONE)      |
                                                                   ((uses_depth_writes  || uses_stencil_writes) ? Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : Anvil::AccessFlagBits::NONE);
                const Anvil::ImageAspectFlags   aspects_accessed = ((uses_color_reads   || uses_color_writes)   ? Anvil::ImageAspectFlagBits::COLOR_BIT                     : Anvil::ImageAspectFlagBits::NONE) |
                                                                   ((uses_depth_reads   || uses_depth_writes)   ? Anvil::ImageAspectFlagBits::DEPTH_BIT                     : Anvil::ImageAspectFlagBits::NONE) |
                                                                   ((uses_stencil_reads || uses_stencil_writes) ? Anvil::ImageAspectFlagBits::STENCIL_BIT                   : Anvil::ImageAspectFlagBits::NONE);
            
            Anvil::ImageSubresourceRange subresource_range;
            
            {
                for (uint32_t n_draw_buffer = 0;
                              n_draw_buffer < static_cast<uint32_t>(fb_state_ptr->draw_buffer_per_color_output.size() );
                            ++n_draw_buffer)
                {
                    const auto& current_draw_buffer = fb_state_ptr->draw_buffer_per_color_output.at(n_draw_buffer);
                    if (current_draw_buffer == OpenGL::DrawBuffer::None) continue;
                    uint32_t n_attachment				= (static_cast<uint32_t>(current_draw_buffer) - static_cast<uint32_t>(OpenGL::DrawBuffer::Color_Attachment0) );
                    if (n_attachment >= fb_state_ptr->color_attachments.size() )
                    {
                        continue;
                    }
                    
                    auto gl_attachment_type				= fb_state_ptr->color_attachments.at(n_attachment).type;
                    if (gl_attachment_type == OpenGL::FramebufferAttachmentObjectType::None) continue;
                    vkgl_assert(gl_attachment_type != OpenGL::FramebufferAttachmentObjectType::Framebuffer_Default);
                    if (gl_attachment_type != OpenGL::FramebufferAttachmentObjectType::Framebuffer_Default)
                    {
                        OpenGL::ReferenceBase<GLPayload>* gl_object_reference_ptr 		= nullptr;
                        if (gl_attachment_type == OpenGL::FramebufferAttachmentObjectType::Renderbuffer)
                        {
                            gl_object_reference_ptr 		= fb_state_ptr->color_attachments.at(n_attachment).renderbuffer_reference_ptr.get();
                        }
                        else if (gl_attachment_type == OpenGL::FramebufferAttachmentObjectType::Texture_2D)
                        {
                            gl_object_reference_ptr 		= fb_state_ptr->color_attachments.at(n_attachment).texture_reference_ptr.get();
                        }
                        else
                        {
                        	vkgl_assert_fail();
                        }
                        
                        if (gl_object_reference_ptr != nullptr)
                        {
                            const auto& gl_object_creation_time = gl_object_reference_ptr->get_payload().object_creation_time;
                            const auto& gl_object_id            = gl_object_reference_ptr->get_payload().id;
                            const auto& gl_object_snapshot_time = gl_object_reference_ptr->get_payload().time_marker;
                            auto vk_image_reference_ptr 		= backend_image_manager_ptr->acquire_object(gl_object_id,
                                                                                                                      gl_object_creation_time,
                                                                                                                      gl_object_snapshot_time);
                            if (!vk_image_reference_ptr) {
                                m_frontend_ptr->get_state_manager_ptr()->set_error(OpenGL::ErrorCode::Out_Of_Memory);
                                return false;
                            }
                    
                            /* Prepare subresource range struct. */
                            {
                                subresource_range.aspect_mask      = Anvil::ImageAspectFlagBits::COLOR_BIT;
                                subresource_range.base_array_layer = gl_attachment_type == OpenGL::FramebufferAttachmentObjectType::Renderbuffer ? 0 : fb_state_ptr->color_attachments.at(n_attachment).texture_layer;
                                subresource_range.base_mip_level = gl_attachment_type == OpenGL::FramebufferAttachmentObjectType::Renderbuffer ? 0 : fb_state_ptr->color_attachments.at(n_attachment).texture_level;
                                subresource_range.layer_count = 1;
                                subresource_range.level_count = 1;
                            }
                            
                            switch (current_draw_buffer)
                            {
                                case OpenGL::DrawBuffer::Back:
                                {
                                    /* TODO: We don't have backend-side image & image view manager available yet */
                                    //vkgl_not_implemented();
                                    auto new_node_io = OpenGL::NodeIO(vk_image_reference_ptr.get(),
                                                                      subresource_range,
                                                                      (aspects_accessed & subresource_range.aspect_mask),
                                                                      Anvil::ImageLayout::COLOR_ATTACHMENT_OPTIMAL, /* in_color_image_layout */
                                                                      pipeline_stages,
                                                                      ((access_mask & Anvil::AccessFlagBits::COLOR_ATTACHMENT_READ_BIT) |
                                                                      (access_mask & Anvil::AccessFlagBits::COLOR_ATTACHMENT_WRITE_BIT) ),
                                                                      n_draw_buffer);
                
                                    m_info_ptr->inputs.push_back(new_node_io);
                
                                    if (uses_color_writes)
                                    {
                                        m_info_ptr->outputs.push_back(new_node_io);
                                    }
                                    
                                    m_backend_image_reference_ptrs.push_back(std::move(vk_image_reference_ptr) );
                                    
                                    continue;
                                }
                
                                case OpenGL::DrawBuffer::Color_Attachment0:
                                case OpenGL::DrawBuffer::Color_Attachment1:
                                case OpenGL::DrawBuffer::Color_Attachment2:
                                case OpenGL::DrawBuffer::Color_Attachment3:
                                case OpenGL::DrawBuffer::Color_Attachment4:
                                case OpenGL::DrawBuffer::Color_Attachment5:
                                case OpenGL::DrawBuffer::Color_Attachment6:
                                case OpenGL::DrawBuffer::Color_Attachment7:
                                {
                                    /* TODO: We don't have backend-side image & image view manager available yet */
                                    //vkgl_not_implemented();
                                    auto new_node_io = OpenGL::NodeIO(vk_image_reference_ptr.get(),
                                                                      subresource_range,
                                                                      (aspects_accessed & subresource_range.aspect_mask),
                                                                      Anvil::ImageLayout::COLOR_ATTACHMENT_OPTIMAL, /* in_color_image_layout */
                                                                      pipeline_stages,
                                                                      ((access_mask & Anvil::AccessFlagBits::COLOR_ATTACHMENT_READ_BIT) |
                                                                      (access_mask & Anvil::AccessFlagBits::COLOR_ATTACHMENT_WRITE_BIT) ),
                                                                      n_draw_buffer);
                
                                    m_info_ptr->inputs.push_back(new_node_io);
                
                                    if (uses_color_writes)
                                    {
                                        m_info_ptr->outputs.push_back(new_node_io);
                                    }
                                    
                                    m_backend_image_reference_ptrs.push_back(std::move(vk_image_reference_ptr) );
                                    
                                    continue;
                                }
                
                                case OpenGL::DrawBuffer::None:
                                {
                                    continue;
                                }
                
                                default:
                                {
                                    vkgl_assert_fail();
                                    
                                    continue;
                                }
                            }
                            
                            break;
                        }
                    }
                }
            }
            
            if (uses_depth_reads ||
            	uses_depth_writes)
            {
                auto gl_attachment_type				= fb_state_ptr->depth_attachment.type;
                vkgl_assert(gl_attachment_type != OpenGL::FramebufferAttachmentObjectType::Framebuffer_Default);
                if (gl_attachment_type != OpenGL::FramebufferAttachmentObjectType::Framebuffer_Default)
                {
                    OpenGL::ReferenceBase<GLPayload>* gl_object_reference_ptr 		= nullptr;
                    if (gl_attachment_type == OpenGL::FramebufferAttachmentObjectType::Renderbuffer)
                    {
                        gl_object_reference_ptr 		= fb_state_ptr->depth_attachment.renderbuffer_reference_ptr.get();
                    }
                    else if (gl_attachment_type == OpenGL::FramebufferAttachmentObjectType::Texture_2D)
                    {
                        gl_object_reference_ptr 		= fb_state_ptr->depth_attachment.texture_reference_ptr.get();
                    }
                    else
                    {
                    	vkgl_assert_fail();
                    }
                    
                    if (gl_object_reference_ptr != nullptr)
                    {
                        const auto& gl_object_creation_time = gl_object_reference_ptr->get_payload().object_creation_time;
                        const auto& gl_object_id            = gl_object_reference_ptr->get_payload().id;
                        const auto& gl_object_snapshot_time = gl_object_reference_ptr->get_payload().time_marker;
                        auto vk_image_reference_ptr 		= m_backend_ptr->get_image_manager_ptr()->acquire_object(gl_object_id,
                                                                                                                          gl_object_creation_time,
                                                                                                                          gl_object_snapshot_time);
                        if (!vk_image_reference_ptr) {
                                m_frontend_ptr->get_state_manager_ptr()->set_error(OpenGL::ErrorCode::Out_Of_Memory);
                                return false;
                            }
                    
                        /* Prepare subresource range struct. */
                        {
                            subresource_range.aspect_mask      = Anvil::ImageAspectFlagBits::DEPTH_BIT;
                            subresource_range.base_array_layer = gl_attachment_type == OpenGL::FramebufferAttachmentObjectType::Renderbuffer ? 0 : fb_state_ptr->depth_attachment.texture_layer;
                            subresource_range.base_mip_level = gl_attachment_type == OpenGL::FramebufferAttachmentObjectType::Renderbuffer ? 0 : fb_state_ptr->depth_attachment.texture_level;
                            subresource_range.layer_count = 1;
                            subresource_range.level_count = 1;
                        }
                    	
                        auto new_node_io = OpenGL::NodeIO(vk_image_reference_ptr.get(),
                                                          subresource_range,
                                                          (aspects_accessed & subresource_range.aspect_mask),
                                                          ds_layout,
                                                          pipeline_stages,
                                                          ((access_mask & Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_READ_BIT) |
                                                          (access_mask & Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_WRITE_BIT) ),
                                                          UINT32_MAX); //< in_fs_output_location - irrelevant
                    	
                    if (uses_depth_reads || uses_depth_writes)
                    	{
                        	m_info_ptr->inputs.push_back(new_node_io);
                    	}
                    	
                    	if (uses_depth_writes)
                    	{
                        	m_info_ptr->outputs.push_back(new_node_io);
                    	}
                    	
                    	m_backend_image_reference_ptrs.push_back(std::move(vk_image_reference_ptr) );
                	}
            	}
            }
        
            if (uses_stencil_reads ||
            	uses_stencil_writes)
            {
                auto gl_attachment_type				= fb_state_ptr->stencil_attachment.type;
                vkgl_assert(gl_attachment_type != OpenGL::FramebufferAttachmentObjectType::Framebuffer_Default);
                if (gl_attachment_type != OpenGL::FramebufferAttachmentObjectType::Framebuffer_Default)
                {
                    OpenGL::ReferenceBase<GLPayload>* gl_object_reference_ptr 		= nullptr;
                    if (gl_attachment_type == OpenGL::FramebufferAttachmentObjectType::Renderbuffer)
                    {
                        gl_object_reference_ptr 		= fb_state_ptr->stencil_attachment.renderbuffer_reference_ptr.get();
                    }
                    else if (gl_attachment_type == OpenGL::FramebufferAttachmentObjectType::Texture_2D)
                    {
                        gl_object_reference_ptr 		= fb_state_ptr->stencil_attachment.texture_reference_ptr.get();
                    }
                    else
                    {
                    	vkgl_assert_fail();
                    }
                    
                    if (gl_object_reference_ptr != nullptr)
                    {
                        const auto& gl_object_creation_time = gl_object_reference_ptr->get_payload().object_creation_time;
                        const auto& gl_object_id            = gl_object_reference_ptr->get_payload().id;
                        const auto& gl_object_snapshot_time = gl_object_reference_ptr->get_payload().time_marker;
                        auto vk_image_reference_ptr 		= m_backend_ptr->get_image_manager_ptr()->acquire_object(gl_object_id,
                                                                                                                          gl_object_creation_time,
                                                                                                                          gl_object_snapshot_time);
                        if (!vk_image_reference_ptr) {
                                m_frontend_ptr->get_state_manager_ptr()->set_error(OpenGL::ErrorCode::Out_Of_Memory);
                                return false;
                            }
                    
                        /* Prepare subresource range struct. */
                        {
                            subresource_range.aspect_mask      = Anvil::ImageAspectFlagBits::STENCIL_BIT;
                            subresource_range.base_array_layer = gl_attachment_type == OpenGL::FramebufferAttachmentObjectType::Renderbuffer ? 0 : fb_state_ptr->stencil_attachment.texture_layer;
                            subresource_range.base_mip_level = gl_attachment_type == OpenGL::FramebufferAttachmentObjectType::Renderbuffer ? 0 : fb_state_ptr->stencil_attachment.texture_level;
                            subresource_range.layer_count = 1;
                            subresource_range.level_count = 1;
                        }
                    	
                        auto new_node_io = OpenGL::NodeIO(vk_image_reference_ptr.get(),
                                                          subresource_range,
                                                          (aspects_accessed & subresource_range.aspect_mask),
                                                          ds_layout,
                                                          pipeline_stages,
                                                          ((access_mask & Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_READ_BIT) |
                                                          (access_mask & Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_WRITE_BIT) ),
                                                          UINT32_MAX); //< in_fs_output_location - irrelevant
                    	
                    if (uses_stencil_reads || uses_stencil_writes)
                    	{
                        	m_info_ptr->inputs.push_back(new_node_io);
                    	}
                    	
                    	if (uses_stencil_writes)
                    	{
                        	m_info_ptr->outputs.push_back(new_node_io);
                    	}
                    	
                    	m_backend_image_reference_ptrs.push_back(std::move(vk_image_reference_ptr) );
                	}
            	}
            }
        }
    }
    return true;
}

bool OpenGL::VKNodes::Draw::reuse_descriptors(const Draw& source)
{
    if (!source.m_resources_valid || !source.m_dynamic_uniform) return false;
    const auto& bindings = *m_frontend_context_state_binding_references_ptr;
    const auto& previous = *source.m_frontend_context_state_binding_references_ptr;
    if (bindings.program_payload != previous.program_payload || !bindings.texel_buffer_references.empty() ||
        bindings.sampled_textures != previous.sampled_textures || bindings.sampled_samplers != previous.sampled_samplers ||
        bindings.uniform_snapshots.size() != 1) return false;

    const auto& snapshot = bindings.uniform_snapshots.front();
    const auto& other = previous.uniform_snapshots.front();
    if (!snapshot || snapshot->buffer != other->buffer || snapshot->bytes.size() != other->bytes.size() ||
        snapshot->offset > UINT32_MAX || other->offset > UINT32_MAX) return false;

    // Sampling a read-only depth attachment depends on this draw's framebuffer and depth state.
    // Only copy GENERAL sampled inputs, and let the normal path resolve possible aliases.
    const auto& inputs = source.m_info_ptr->inputs;
    if (bindings.sampled_textures.size() > inputs.size()) return false;
    const auto first = inputs.end() - bindings.sampled_textures.size();
    for (auto it = first; it != inputs.end(); ++it)
        if (it->type != NodeIOType::Image || it->image_props.image_layout != Anvil::ImageLayout::GENERAL) return false;
    for (const auto& input : m_info_ptr->inputs)
        if (input.type == NodeIOType::Image && input.image_props.image_layout == Anvil::ImageLayout::DEPTH_STENCIL_READ_ONLY_OPTIMAL)
            return false;

    m_info_ptr->inputs.insert(m_info_ptr->inputs.end(), first, inputs.end());
    m_descriptor_set_group_ptr = source.m_descriptor_set_group_ptr;
    m_descriptor_set = source.m_descriptor_set;
    m_uniform_offset = static_cast<uint32_t>(snapshot->offset);
    m_dynamic_uniform = true;
    m_resources_valid = true;
    return true;
}

void OpenGL::VKNodes::Draw::do_cpu_prepass(IVKFrameGraphNodeCallback* in_callback_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto                                  backend_image_manager_ptr       = m_backend_ptr->get_image_manager_ptr              ();
    //auto                                  backend_buffer_manager_ptr       = m_backend_ptr->get_buffer_manager_ptr              ();
    auto                                  backend_spirv_manager_ptr       = m_backend_ptr->get_spirv_manager_ptr              ();
    //auto                                  backend_gfx_pipeline_manager_ptr = m_backend_ptr->get_gfx_pipeline_manager_ptr        ();
    //auto                                  frontend_texture_manager_ptr      = m_frontend_ptr->get_texture_manager_ptr             ();
    //auto                                  frontend_buffer_manager_ptr      = m_frontend_ptr->get_buffer_manager_ptr             ();
    //auto                                  frontend_fb_manager_ptr          = m_frontend_ptr->get_framebuffer_manager_ptr        ();
    //auto                                  frontend_vao_manager_ptr         = m_frontend_ptr->get_vao_manager_ptr                ();
    const auto& program_payload = m_frontend_context_state_binding_references_ptr->program_payload;
    SPIRVBlobID 						spirv_id 							= UINT_MAX;

    vkgl_assert(backend_spirv_manager_ptr != nullptr);
    
    backend_spirv_manager_ptr->get_spirv_blob_id_for_program_reference(program_payload.id,
    																		program_payload.time_marker,
    																		&spirv_id);
    vkgl_assert(spirv_id != UINT_MAX);

    {
        const auto draw_framebuffer_id = m_frontend_context_state_ptr->draw_framebuffer_proxy_reference_ptr->get_payload().id;
        
        if (draw_framebuffer_id == 0)
        {
            const auto acquired_swapchain_image_index = in_callback_ptr->get_acquired_swapchain_image_index();
            bool       needs_swapchain_image 			= false;
            
            for (const auto& current_input : m_info_ptr->inputs)
            {
                if (current_input.type == NodeIOType::Swapchain_Image)
                {
                    needs_swapchain_image = true;

                    break;
                }
            }

            if (!needs_swapchain_image)
            {
                for (const auto& current_output : m_info_ptr->outputs)
                {
                    if (current_output.type == NodeIOType::Swapchain_Image)
                    {
                        needs_swapchain_image = true;

                        break;
                    }
                }
            }

            if (needs_swapchain_image)
            {
            	vkgl_assert(acquired_swapchain_image_index != UINT32_MAX);
            }
        }
    }

    /* TODO: Buffer support, texture support .. */

    /* TODO: Descriptor sets .. */
    auto uniform_resources_ptr = backend_spirv_manager_ptr->get_uniform_resources(spirv_id);
    m_dynamic_uniform = UniformData::uses_dynamic_offset(*uniform_resources_ptr);
    m_descriptor_set_group_ptr = in_callback_ptr->allocate_descriptor_set_group(backend_spirv_manager_ptr->get_descriptor_set_group(spirv_id));
    if (!m_descriptor_set_group_ptr) { m_resources_valid = false; return; }
    auto descriptor_set_group_ptr = m_descriptor_set_group_ptr.get();
    
    if (uniform_resources_ptr->size() > 0)
    {
     		{
            	std::vector<Anvil::DescriptorSet::CombinedImageSamplerBindingElement> sampler_binding_items;
            	
            	for (uint32_t n_uniform_resource = 0;
            				n_uniform_resource < uniform_resources_ptr->size();
            				++n_uniform_resource)
            	{
            		auto& current_uniform_resource = uniform_resources_ptr->at(n_uniform_resource);
            		
            		auto& is_sampler = current_uniform_resource.is_sampler;
            		auto& n_binding = current_uniform_resource.binding;
            		
            		if (n_binding == UINT_MAX)
            		{
                		continue;
            		}
            		
            		if (is_sampler)
            		{
            			for (int i = 0;
            					i < current_uniform_resource.samplers.size();
            					i++)
            			{
                        const auto& range = m_frontend_context_state_binding_references_ptr->uniform_resource_ranges.at(n_uniform_resource);
                        if (current_uniform_resource.samplers[i].target == TextureTarget::Texture_Buffer) {
                            auto* view = m_texel_buffer_views.at(range.offset + i).get();
                            if (!view) return;
                            const Anvil::DescriptorSet::UniformTexelBufferBindingElement item(view);
                            if (!descriptor_set_group_ptr->set_binding_array_items(0, n_binding,
                                    Anvil::BindingElementArrayRange(i, 1), &item)) return;
                            continue;
                        }
                        const auto& gl_texture_reference_ptr = m_frontend_context_state_binding_references_ptr->sampled_textures.at(range.offset + i);
                        if (!gl_texture_reference_ptr) return;
                        const auto& payload = gl_texture_reference_ptr->get_payload();
                        auto vk_image_reference_ptr = backend_image_manager_ptr->acquire_object(payload.id, payload.object_creation_time, payload.time_marker);
                        if (!vk_image_reference_ptr) {
                            fprintf(stderr, "VKGL draw missing texture id=%u binding=%u element=%d\n", payload.id, n_binding, i);
                            return;
                        }
                        auto image_view_ptr = vk_image_reference_ptr->get_payload().image_view_ptr;
                        auto sampler_ptr = vk_image_reference_ptr->get_payload().sampler_ptr;
                        const auto slot = range.offset + i;
                        if (slot < m_frontend_context_state_binding_references_ptr->sampled_samplers.size()) {
                            const auto& sampler = m_frontend_context_state_binding_references_ptr->sampled_samplers[slot];
                            if (sampler) {
                                auto retained = backend_image_manager_ptr->get_sampler(sampler);
                                sampler_ptr = retained.get();
                                m_samplers.push_back(std::move(retained));
                                image_view_ptr = backend_image_manager_ptr->get_sampling_view(vk_image_reference_ptr.get(), *sampler);
                            }
                        }
                        if (!image_view_ptr || !sampler_ptr) return;
                            Anvil::ImageSubresourceRange sampled_range;
                            sampled_range.aspect_mask = image_view_ptr->get_create_info_ptr()->get_aspect();
                            sampled_range.base_array_layer = image_view_ptr->get_create_info_ptr()->get_base_layer();
                            sampled_range.layer_count = image_view_ptr->get_create_info_ptr()->get_n_layers();
                            sampled_range.base_mip_level = image_view_ptr->get_create_info_ptr()->get_base_mipmap_level();
                            sampled_range.level_count = image_view_ptr->get_create_info_ptr()->get_n_mipmaps();
                            auto sampled_layout = Anvil::ImageLayout::GENERAL;
                            for (const auto& input : m_info_ptr->inputs) {
                                if (input.type == NodeIOType::Image &&
                                    input.image_reference_ptr->get_payload().image_ptr == vk_image_reference_ptr->get_payload().image_ptr &&
                                    input.image_props.image_layout == Anvil::ImageLayout::DEPTH_STENCIL_READ_ONLY_OPTIMAL) {
                                    sampled_layout = Anvil::ImageLayout::DEPTH_STENCIL_READ_ONLY_OPTIMAL;
                                    break;
                                }
                            }
                            m_info_ptr->inputs.emplace_back(vk_image_reference_ptr.get(), sampled_range,
                                sampled_range.aspect_mask, sampled_layout,
                                Anvil::PipelineStageFlagBits::VERTEX_SHADER_BIT | Anvil::PipelineStageFlagBits::FRAGMENT_SHADER_BIT,
                                Anvil::AccessFlagBits::SHADER_READ_BIT, UINT32_MAX);
                            m_backend_image_reference_ptrs.push_back(std::move(vk_image_reference_ptr));
                			
            		    	vkgl_assert(image_view_ptr != nullptr);
            		    	vkgl_assert(sampler_ptr 	!= nullptr);
            		    	
                        if (current_uniform_resource.samplers.size() == 1) {
                            const Anvil::DescriptorSet::CombinedImageSamplerBindingElement item(sampled_layout, image_view_ptr, sampler_ptr);
                            if (!descriptor_set_group_ptr->set_binding_item(0, n_binding, item)) return;
                            continue;
                        }
                        sampler_binding_items.emplace_back(sampled_layout, image_view_ptr, sampler_ptr);
        		    	}
        		    	
                        if (current_uniform_resource.samplers.size() == 1 ||
                            current_uniform_resource.samplers.front().target == TextureTarget::Texture_Buffer) continue;
                        if (!descriptor_set_group_ptr->set_binding_array_items(0, /* in_n_set */
                        												n_binding,
                        												Anvil::BindingElementArrayRange(0,
                        																			sampler_binding_items.size() ),
                                                                        sampler_binding_items.data() )) return;
            			
            			sampler_binding_items.clear();
            		}
                else
                {
                    const auto& range = m_frontend_context_state_binding_references_ptr->uniform_resource_ranges.at(n_uniform_resource);
                    const auto& snapshots = m_frontend_context_state_binding_references_ptr->uniform_snapshots;
                    if (range.count == 1) {
                        const auto& snapshot = snapshots.at(range.offset);
                        if (!snapshot || !snapshot->buffer) return;
                        if (m_dynamic_uniform) {
                            m_uniform_offset = static_cast<uint32_t>(snapshot->offset);
                            const Anvil::DescriptorSet::DynamicUniformBufferBindingElement item(
                                snapshot->buffer.get(), snapshot->offset - m_uniform_offset, snapshot->bytes.size());
                            if (!descriptor_set_group_ptr->set_binding_item(0, n_binding, item)) return;
                            continue;
                        }
                        const Anvil::DescriptorSet::UniformBufferBindingElement item(snapshot->buffer.get(), snapshot->offset, snapshot->range ? snapshot->range : snapshot->bytes.size());
                        if (!descriptor_set_group_ptr->set_binding_item(0, n_binding, item)) return;
                        continue;
                    }
                    std::vector<Anvil::DescriptorSet::UniformBufferBindingElement> items;
                    items.reserve(range.count);
                    for (size_t i = 0; i < range.count; ++i) {
                        const auto& snapshot = snapshots.at(range.offset + i);
                        if (!snapshot || !snapshot->buffer) return;
                        items.emplace_back(snapshot->buffer.get(), snapshot->offset, snapshot->range ? snapshot->range : snapshot->bytes.size());
                    }
                    if (!descriptor_set_group_ptr->set_binding_array_items(0, n_binding,
                        Anvil::BindingElementArrayRange(0, items.size()), items.data())) return;
                }
    		}
    		
            }
        m_descriptor_set = descriptor_set_group_ptr->get_descriptor_set(0);
        if (!m_descriptor_set || !m_descriptor_set->update()) return;
    }
    m_resources_valid = true;
}

void OpenGL::VKNodes::Draw::record_commands(Anvil::CommandBufferBase*  in_cmd_buffer_ptr,
                                            const bool&                in_inside_renderpass,
                                            IVKFrameGraphNodeCallback* in_graph_callback_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    if (!m_resources_valid) return;
    
    Anvil::PipelineID pipeline_id = UINT32_MAX;
    const auto* program_post_link_data_ptr = m_post_link_data;

    if (program_post_link_data_ptr == nullptr)
    {
        vkgl_assert(program_post_link_data_ptr != nullptr);

        return;
    }

    /* Fetch the GFX pipeline instance we're going to use for the draw call. */
    vkgl_assert(in_inside_renderpass);

    PerfScope profile("draw_record");
    pipeline_id = in_graph_callback_ptr->get_pipeline_id(m_args.mode);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
    vkgl_assert(pipeline_id != UINT32_MAX);

    /* Update pipeline states */
    {
        Anvil::PipelineID bound_pipeline_id = UINT32_MAX;

        if (!in_graph_callback_ptr->get_bound_pipeline_id(&bound_pipeline_id)                ||
             bound_pipeline_id                                                != pipeline_id)
        {vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
            if (!in_cmd_buffer_ptr->record_bind_pipeline(Anvil::PipelineBindPoint::GRAPHICS,
                                                    pipeline_id)) return;vkgl_printf("line = %d file = %s", __LINE__, __FILE__);

            in_graph_callback_ptr->set_bound_pipeline_id(pipeline_id);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
        }
    }

    {
        float      bound_dynamic_blend_color_state[4];
        const bool needs_blend_constants = std::any_of(m_frontend_context_state_ptr->draw_buffer_blend.begin(),
            m_frontend_context_state_ptr->draw_buffer_blend.end(), [](const DrawBufferBlendState& blend) { return blend.enabled; });

        if (needs_blend_constants                                                                            &&
            (!in_graph_callback_ptr->get_bound_dynamic_blend_color_state(bound_dynamic_blend_color_state)    ||
              fabs(bound_dynamic_blend_color_state[0] - m_frontend_context_state_ptr->blend_color[0]) > 1e-4 ||
              fabs(bound_dynamic_blend_color_state[1] - m_frontend_context_state_ptr->blend_color[1]) > 1e-4 ||
              fabs(bound_dynamic_blend_color_state[2] - m_frontend_context_state_ptr->blend_color[2]) > 1e-4 ||
              fabs(bound_dynamic_blend_color_state[3] - m_frontend_context_state_ptr->blend_color[3]) ))
        {
            in_cmd_buffer_ptr->record_set_blend_constants(m_frontend_context_state_ptr->blend_color);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);

            in_graph_callback_ptr->set_bound_dynamic_blend_color_state(m_frontend_context_state_ptr->blend_color);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
        }
    }

    {
        /* TODO: Exclude if final vertex stage does not generate one of the line primitive types. */
        float bound_line_width_state = 0.0f;

        if (!in_graph_callback_ptr->get_bound_dynamic_line_width_state(&bound_line_width_state)         ||
             fabs(bound_line_width_state - m_frontend_context_state_ptr->line_width)            > 1e-4)
        {
            const float& line_width = m_frontend_context_state_ptr->line_width;

            in_cmd_buffer_ptr->record_set_line_width(line_width);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);

            in_graph_callback_ptr->set_bound_dynamic_line_width_state(m_frontend_context_state_ptr->line_width);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
        }
    }

    const bool presenting = m_frontend_context_state_ptr->draw_framebuffer_proxy_reference_ptr->get_payload().id == 0;
    uint32_t target_width = 0, target_height = 0;
    if (presenting) {
        const auto* swapchain = in_graph_callback_ptr->get_acquired_swapchain_reference_raw_ptr()->get_payload().swapchain_ptr;
        target_width = swapchain->get_width(); target_height = swapchain->get_height();
    } else {
        for (const auto& io : m_info_ptr->inputs) {
            if (io.type == NodeIOType::Image &&
                (io.image_props.image_layout == Anvil::ImageLayout::COLOR_ATTACHMENT_OPTIMAL ||
                 io.image_props.image_layout == Anvil::ImageLayout::DEPTH_STENCIL_ATTACHMENT_OPTIMAL ||
                 io.image_props.image_layout == Anvil::ImageLayout::DEPTH_STENCIL_READ_ONLY_OPTIMAL)) {
                const auto* image = io.image_reference_ptr->get_payload().image_ptr;
                const auto width = std::max(1u, image->get_create_info_ptr()->get_base_mip_width() >> io.image_props.subresource_range.base_mip_level);
                const auto height = std::max(1u, image->get_create_info_ptr()->get_base_mip_height() >> io.image_props.subresource_range.base_mip_level);
                target_width = target_width == 0 ? width : std::min(target_width, width);
                target_height = target_height == 0 ? height : std::min(target_height, height);
            }
        }
    }
    {
        VkRect2D   bound_scissor_state;
        const auto rect = OpenGL::DrawGeometry::scissor(target_width, target_height, presenting,
            m_frontend_context_state_ptr->is_scissor_test_enabled, m_frontend_context_state_ptr->scissor_box);
        const int32_t ref_data[4] = {rect.x, rect.y, static_cast<int32_t>(rect.width), static_cast<int32_t>(rect.height)};

        if (!in_graph_callback_ptr->get_bound_dynamic_scissor_state(&bound_scissor_state)                ||
             bound_scissor_state.extent.height                                            != ref_data[3] ||
             bound_scissor_state.extent.width                                             != ref_data[2] ||
             bound_scissor_state.offset.x                                                 != ref_data[0] ||
             bound_scissor_state.offset.y                                                 != ref_data[1])
        {
            VkRect2D scissor;

            scissor.extent.height = ref_data[3];
            scissor.extent.width  = ref_data[2];
            scissor.offset.x      = ref_data[0];
            scissor.offset.y      = ref_data[1];

            in_cmd_buffer_ptr->record_set_scissor(0, /* in_first_scissor */
                                                  1, /* in_scissor_count */
                                                 &scissor);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);

            in_graph_callback_ptr->set_bound_dynamic_scissor_state(scissor);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
        }
    }

    {
        const bool needs_stencil_state = m_frontend_context_state_ptr->is_stencil_test_enabled;

        if (needs_stencil_state)
        {
            /* Compare masks */
            {
                int32_t bound_stencil_compare_mask_back = 0;

                if (!in_graph_callback_ptr->get_bound_dynamic_stencil_compare_mask_back_state(&bound_stencil_compare_mask_back) ||
                     bound_stencil_compare_mask_back                                                                            != m_frontend_context_state_ptr->stencil_value_mask_back)
                {
                    const auto& stencil_compare_mask_back = m_frontend_context_state_ptr->stencil_value_mask_back;

                    in_cmd_buffer_ptr->record_set_stencil_compare_mask(Anvil::StencilFaceFlagBits::BACK_BIT,
                                                                       stencil_compare_mask_back);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);

                    in_graph_callback_ptr->set_bound_dynamic_stencil_compare_mask_back_state(stencil_compare_mask_back);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
                }
            }

            {
                int32_t bound_stencil_compare_mask_front = 0;

                if (!in_graph_callback_ptr->get_bound_dynamic_stencil_compare_mask_front_state(&bound_stencil_compare_mask_front) ||
                     bound_stencil_compare_mask_front                                                                             != m_frontend_context_state_ptr->stencil_value_mask_front)
                {
                    const auto& stencil_compare_mask_front = m_frontend_context_state_ptr->stencil_value_mask_front;

                    in_cmd_buffer_ptr->record_set_stencil_compare_mask(Anvil::StencilFaceFlagBits::FRONT_BIT,
                                                                       stencil_compare_mask_front);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);

                    in_graph_callback_ptr->set_bound_dynamic_stencil_compare_mask_front_state(stencil_compare_mask_front);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
                }
            }

            /* Reference values */
            {
                int32_t bound_stencil_reference_back = 0;

                if (!in_graph_callback_ptr->get_bound_dynamic_stencil_reference_back_state(&bound_stencil_reference_back)                                                                ||
                     bound_stencil_reference_back                                                                         != m_frontend_context_state_ptr->stencil_reference_value_back)
                {
                    const auto& stencil_reference_back = m_frontend_context_state_ptr->stencil_reference_value_back;

                    in_cmd_buffer_ptr->record_set_stencil_reference(Anvil::StencilFaceFlagBits::BACK_BIT,
                                                                    stencil_reference_back);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);

                    in_graph_callback_ptr->set_bound_dynamic_stencil_reference_back_state(stencil_reference_back);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
                }
            }

            {
                int32_t bound_stencil_reference_front = 0;

                if (!in_graph_callback_ptr->get_bound_dynamic_stencil_reference_front_state(&bound_stencil_reference_front)                                                              ||
                     bound_stencil_reference_front                                                                        != m_frontend_context_state_ptr->stencil_reference_value_front)
                {
                    const auto& stencil_reference_front = m_frontend_context_state_ptr->stencil_reference_value_front;

                    in_cmd_buffer_ptr->record_set_stencil_reference(Anvil::StencilFaceFlagBits::FRONT_BIT,
                                                                    stencil_reference_front);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);

                    in_graph_callback_ptr->set_bound_dynamic_stencil_reference_front_state(stencil_reference_front);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
                }
            }

            /* Write masks */
            {
                int32_t bound_stencil_write_mask_back = 0;

                if (!in_graph_callback_ptr->get_bound_dynamic_stencil_write_mask_back_state(&bound_stencil_write_mask_back)                                                          ||
                    bound_stencil_write_mask_back                                                                           != m_frontend_context_state_ptr->stencil_writemask_back)
                {
                    const auto& stencil_write_mask_back  = m_frontend_context_state_ptr->stencil_writemask_back;

                    in_cmd_buffer_ptr->record_set_stencil_write_mask(Anvil::StencilFaceFlagBits::BACK_BIT,
                                                                     stencil_write_mask_back);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);

                    in_graph_callback_ptr->set_bound_dynamic_stencil_write_mask_back_state(stencil_write_mask_back);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
                }
            }

            {
                int32_t bound_stencil_write_mask_front = 0;

                if (!in_graph_callback_ptr->get_bound_dynamic_stencil_write_mask_front_state(&bound_stencil_write_mask_front)                                                          ||
                    bound_stencil_write_mask_front                                                                            != m_frontend_context_state_ptr->stencil_writemask_front)
                {
                    const auto& stencil_write_mask_front = m_frontend_context_state_ptr->stencil_writemask_front;

                    in_cmd_buffer_ptr->record_set_stencil_write_mask(Anvil::StencilFaceFlagBits::FRONT_BIT,
                                                                     stencil_write_mask_front);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);

                    in_graph_callback_ptr->set_bound_dynamic_stencil_write_mask_front_state(stencil_write_mask_front);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
                }
            }
        }
    }

    {
        VkViewport bound_viewport;
        // Texture row zero represents GL's bottom row. Only presentation flips Y.

        const float viewport_height = m_frontend_context_state_ptr->viewport[3] * (presenting ? -1.f : 1.f);
        const float viewport_y = OpenGL::DrawGeometry::viewport_y(target_height,
            m_frontend_context_state_ptr->viewport[1], presenting);

        if (!in_graph_callback_ptr->get_bound_dynamic_viewport_state(&bound_viewport)                                                                                              ||
            bound_viewport.height                                                     != viewport_height                                                                          ||
            bound_viewport.maxDepth                                                   !=  m_frontend_context_state_ptr->depth_range[1]                                             ||
            bound_viewport.minDepth                                                   !=  m_frontend_context_state_ptr->depth_range[0]                                             ||
            bound_viewport.width                                                      !=  m_frontend_context_state_ptr->viewport   [2]                                             ||
            bound_viewport.x                                                          !=  m_frontend_context_state_ptr->viewport   [0]                                             ||
            bound_viewport.y                                                          != viewport_y)
        {
            VkViewport viewport;

            viewport.height   = viewport_height;
            viewport.maxDepth =  m_frontend_context_state_ptr->depth_range[1];
            viewport.minDepth =  m_frontend_context_state_ptr->depth_range[0];
            viewport.width    =  m_frontend_context_state_ptr->viewport   [2];
            viewport.x        =  m_frontend_context_state_ptr->viewport   [0];
            viewport.y        = viewport_y;

            in_cmd_buffer_ptr->record_set_viewport(0, /* in_first_viewport */
                                                   1, /* in_viewport_count */
                                                  &viewport);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);

            in_graph_callback_ptr->set_bound_dynamic_viewport_state(viewport);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
        }
    }

    if (program_post_link_data_ptr->active_attributes.size() > 0)
    {vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
        const uint32_t n_max_vertex_buffer_bindings = m_frontend_ptr->get_limits_ptr()->get_max_vertex_attribs();

        VkDeviceSize                          buffer_offsets[n_max_vertex_buffer_bindings];
        Anvil::Buffer*                        buffer_ptrs   [n_max_vertex_buffer_bindings];
        const auto* vao_state_ptr = m_frontend_context_state_binding_references_ptr->vao_state;

        vkgl_assert(n_max_vertex_buffer_bindings > program_post_link_data_ptr->max_active_attribute_location);

		{
    		for (int i = 0;
    				i < n_max_vertex_buffer_bindings;
    				++i)
    		{
    			buffer_offsets[i] = 0;
    			buffer_ptrs[i] = nullptr;
    		}
		}

        vkgl_assert(vao_state_ptr != nullptr);

        for (const auto& current_active_attribute : program_post_link_data_ptr->active_attributes)
        {
            const auto backend_buffer_reference_ptr = m_vertex_buffer_reference_ptrs.at(current_active_attribute.location);
            const auto&                        current_active_attribute_location = current_active_attribute.location;
            const auto&                        vaa_props                        = vao_state_ptr->vertex_attribute_arrays.at(current_active_attribute_location);

            if (!vaa_props.enabled) {
                const auto& constants = m_frontend_context_state_binding_references_ptr->vertex_constants;
                if (!constants || !constants->buffer) continue;
                buffer_ptrs[current_active_attribute_location] = constants->buffer.get();
                buffer_offsets[current_active_attribute_location] = constants->offset + current_active_attribute_location * 16;
                continue;
            }
            if (
                 vaa_props.buffer_binding_ptr == nullptr)
            {
                continue;
            }

            vkgl_assert(backend_buffer_reference_ptr != nullptr);

            buffer_ptrs   [current_active_attribute_location] = backend_buffer_reference_ptr->get_payload().buffer_ptr;
            buffer_offsets[current_active_attribute_location] = reinterpret_cast<VkDeviceSize>(vaa_props.pointer);
        }
        // Split at unused locations so each bound range contains valid buffers.
        for (uint32_t first = 0; first < n_max_vertex_buffer_bindings;)
        {
            if (buffer_ptrs[first] == nullptr) { ++first; continue; }
            uint32_t end = first + 1;
            while (end < n_max_vertex_buffer_bindings && buffer_ptrs[end] != nullptr) ++end;
            in_cmd_buffer_ptr->record_bind_vertex_buffers(first, end - first,
                &buffer_ptrs[first], &buffer_offsets[first]);
            first = end;
        }
vkgl_printf("line = %d file = %s", __LINE__, __FILE__);

    }

    if (m_args.index_data_type != OpenGL::DrawCallIndexType::Unknown)
    {
        auto index_buffer_ptr = m_index_buffer_reference_ptr->get_payload().buffer_ptr;

        vkgl_assert(m_args.index_data_type == OpenGL::DrawCallIndexType::Unsigned_Int    ||
                    m_args.index_data_type == OpenGL::DrawCallIndexType::Unsigned_Short);

        in_cmd_buffer_ptr->record_bind_index_buffer(index_buffer_ptr,
                                                    m_args.index_buffer_offset,
                                                    (m_args.index_data_type == OpenGL::DrawCallIndexType::Unsigned_Int) ? Anvil::IndexType::UINT32
                                                                                                                        : Anvil::IndexType::UINT16);vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
    }

    if (m_descriptor_set)
    {
        in_cmd_buffer_ptr->record_bind_descriptor_sets(Anvil::PipelineBindPoint::GRAPHICS,
            m_backend_ptr->get_device_ptr()->get_graphics_pipeline_manager()->get_pipeline_layout(pipeline_id),
            0, 1, &m_descriptor_set, m_dynamic_uniform ? 1 : 0, m_dynamic_uniform ? &m_uniform_offset : nullptr);
    }

    /* Issue the draw call */
    switch (m_type)
    {
        case DrawType::Indexed:
        {vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
            if (!m_ranges.empty()) {
                const auto index_size = OpenGL::Utils::get_draw_call_index_type_size_per_index(m_args.index_data_type);
                for (const auto& range : m_ranges)
                    in_cmd_buffer_ptr->record_draw_indexed(range.count, 1, range.offset / index_size, range.base_vertex, 0);
                break;
            }
            in_cmd_buffer_ptr->record_draw_indexed(m_args.count,
                                                   m_args.instances,
                                                   0,  /* in_first_index    */
                                                   m_args.first,
                                                   0); /* in_first_instance */vkgl_printf("line = %d file = %s", __LINE__, __FILE__);

            break;
        }

        case DrawType::Regular:
        {vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
            in_cmd_buffer_ptr->record_draw(m_args.count,
                                           1, /* in_instance_count */
                                           m_args.first,
                                           0); /* in_first_instance */vkgl_printf("line = %d file = %s", __LINE__, __FILE__);

            break;
        }

        default:
        {
            vkgl_assert_fail();
        }
    }
vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
end:
    ;
}
