/* VKGL (c) 2018 Dominik Witczak
 *
 * This code is licensed under MIT license (see LICENSE.txt for details)
 */
#include "Anvil/include/misc/fence_create_info.h"
#include "Anvil/include/misc/buffer_create_info.h"
#include "Anvil/include/wrappers/buffer.h"
#include "Anvil/include/wrappers/image.h"
#include "Anvil/include/wrappers/descriptor_set_group.h"
#include "Anvil/include/wrappers/descriptor_pool.h"
#include <unordered_set>
#include <chrono>
#include <cstdio>
#include "Anvil/include/misc/framebuffer_create_info.h"
#include "Anvil/include/misc/image_create_info.h"
#include "Anvil/include/misc/render_pass_create_info.h"
#include "Anvil/include/misc/semaphore_create_info.h"
#include "Anvil/include/misc/swapchain_create_info.h"
#include "Anvil/include/wrappers/command_buffer.h"
#include "Anvil/include/wrappers/command_pool.h"
#include "Anvil/include/wrappers/device.h"
#include "Anvil/include/wrappers/fence.h"
#include "Anvil/include/wrappers/queue.h"
#include "Anvil/include/wrappers/semaphore.h"
#include "Anvil/include/wrappers/swapchain.h"
#include "Common/fence.h"
#include "OpenGL/backend/nodes/vk_acquire_swapchain_image_node.h"
#include "OpenGL/backend/nodes/vk_image_upload_node.h"
#include "OpenGL/backend/nodes/vk_draw_node.h"
#include "OpenGL/backend/vk_framebuffer_manager.h"
#include "OpenGL/backend/vk_gfx_pipeline_manager.h"
#include "OpenGL/backend/vk_renderpass_manager.h"
#include "OpenGL/backend/vk_swapchain_manager.h"
#include "OpenGL/backend/vk_utils.h"
#include "OpenGL/submission_batch.h"
#include "OpenGL/draw_pass_batch.h"
#include "OpenGL/perf_scope.h"

namespace {
    VkResult wait_for_graph_fence(VkDevice device, const VkFence* fence) {
        OpenGL::PerfScope profile("gpu_fence");
        uint32_t seconds = 0;
        VkResult result;
        do {
            result = Anvil::Vulkan::vkWaitForFences(device, 1, fence, VK_TRUE, 1000000000ull);
            if (result == VK_TIMEOUT) {
                ++seconds;
                if ((seconds & (seconds - 1)) == 0)
                    fprintf(stderr, "[VKGL wait] operation=gpu_fence elapsed_s=%u\n", seconds);
            }
        } while (result == VK_TIMEOUT);
        if (result != VK_SUCCESS) fprintf(stderr, "[VKGL wait] operation=gpu_fence result=%d\n", result);
        return result;
    }

    void describe_draw(const OpenGL::IVKFrameGraphNode* node, OpenGL::DrawPassBatch::Draw& result) {
        using namespace OpenGL;
        result.eligible = false;
        result.attachments.clear();
        result.sampled_images.clear();
        if (node->get_type() != FrameGraphNodeType::Draw) return;
        result.eligible = true;
        const auto info = node->get_info_ptr();
        for (const auto& input : info->inputs) {
            if (input.opt_post_sync_event_ptr || input.opt_post_sync_fence_ptr || input.opt_post_sync_semaphore_ptr) {
                result.eligible = false;
                break;
            }
            if (input.type == NodeIOType::Buffer) {
                const auto reads = Anvil::AccessFlagBits::INDEX_READ_BIT |
                    Anvil::AccessFlagBits::VERTEX_ATTRIBUTE_READ_BIT | Anvil::AccessFlagBits::UNIFORM_READ_BIT;
                if ((input.buffer_props.access & ~reads) != Anvil::AccessFlagBits::NONE) result.eligible = false;
                continue;
            }
            DrawPassBatch::Attachment attachment = {};
            if (input.type == NodeIOType::Swapchain_Image) {
                const auto& props = input.swapchain_image_props;
                attachment.swapchain = true;
                attachment.layout = static_cast<uint32_t>(props.color_image_layout);
                attachment.depth_layout = static_cast<uint32_t>(props.ds_image_layout);
                attachment.aspects = props.aspects_touched.get_vk();
                attachment.location = props.fs_output_location;
            } else if (input.type == NodeIOType::Image) {
                const auto& props = input.image_props;
                const auto image = input.image_reference_ptr->get_payload().image_ptr;
                if (props.access == Anvil::AccessFlagBits::SHADER_READ_BIT ||
                    (props.image_layout != Anvil::ImageLayout::COLOR_ATTACHMENT_OPTIMAL &&
                    props.image_layout != Anvil::ImageLayout::DEPTH_STENCIL_ATTACHMENT_OPTIMAL &&
                    props.image_layout != Anvil::ImageLayout::DEPTH_STENCIL_READ_ONLY_OPTIMAL)) {
                    if (props.access != Anvil::AccessFlagBits::SHADER_READ_BIT) result.eligible = false;
                    result.sampled_images.push_back(image);
                    continue;
                }
                attachment.image = image;
                attachment.layout = static_cast<uint32_t>(props.image_layout);
                attachment.aspects = props.aspects_touched.get_vk();
                attachment.location = props.fs_output_location;
                attachment.base_mip = props.subresource_range.base_mip_level;
                attachment.mip_count = props.subresource_range.level_count;
                attachment.base_layer = props.subresource_range.base_array_layer;
                attachment.layer_count = props.subresource_range.layer_count;
            } else {
                result.eligible = false;
                continue;
            }
            result.attachments.push_back(attachment);
        }
        // Only framebuffer writes have implicit ordering within the shared subpass.
        for (const auto& output : info->outputs) {
            bool found = false;
            for (const auto& attachment : result.attachments) {
                if (output.type == NodeIOType::Swapchain_Image && attachment.swapchain) found = true;
                if (output.type == NodeIOType::Image && !attachment.swapchain &&
                    attachment.image == output.image_reference_ptr->get_payload().image_ptr &&
                    attachment.layout == static_cast<uint32_t>(output.image_props.image_layout)) found = true;
            }
            if (!found || output.opt_post_sync_event_ptr || output.opt_post_sync_fence_ptr || output.opt_post_sync_semaphore_ptr)
                result.eligible = false;
        }
    }
}

#ifdef max
    #undef max
#endif

#ifdef min
    #undef min
#endif

OpenGL::VKFrameGraph::CommandBufferDynamicState::CommandBufferDynamicState()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    is_gfx_pipeline_id_bound                          = false;
    is_dynamic_blend_color_state_bound                = false;
    is_dynamic_line_width_state_bound                 = false;
    is_dynamic_scissor_state_bound                    = false;
    is_dynamic_stencil_compare_mask_back_state_bound  = false;
    is_dynamic_stencil_compare_mask_front_state_bound = false;
    is_dynamic_stencil_reference_back_state_bound     = false;
    is_dynamic_stencil_reference_front_state_bound    = false;
    is_dynamic_stencil_write_mask_back_state_bound    = false;
    is_dynamic_stencil_write_mask_front_state_bound   = false;
    is_dynamic_viewport_state_bound                   = false;
}

OpenGL::VKFrameGraph::GroupNode::~GroupNode()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    graph_node_ptrs.clear                     ();
    input_ptrs.clear                          ();
    node_io_ptr_to_group_node_io_ptr_map.clear();
    output_ptrs.clear                         ();
}

void OpenGL::VKFrameGraph::GroupNode::add_io(const OpenGL::NodeIO& in_io,
                                             const bool&           in_is_input)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto& ios = in_is_input ? input_ptrs : output_ptrs;
    auto& index = in_is_input ? input_index : output_index;
    OpenGL::NodeIO** indexed_io = nullptr;
    switch (in_io.type) {
        case OpenGL::NodeIOType::Buffer:
            indexed_io = &index.buffers[in_io.buffer_reference_ptr->get_payload().buffer_ptr];
            break;
        case OpenGL::NodeIOType::Image:
            indexed_io = &index.images[in_io.image_reference_ptr->get_payload().image_ptr];
            break;
        case OpenGL::NodeIOType::Swapchain_Image:
            indexed_io = &index.swapchain;
            break;
        default:
            vkgl_assert_fail();
            break;
    }
    auto* io = indexed_io ? *indexed_io : nullptr;
    if (io) {
        if (io->type == OpenGL::NodeIOType::Buffer) {
            const auto end = std::max(io->buffer_props.start_offset + io->buffer_props.size,
                                      in_io.buffer_props.start_offset + in_io.buffer_props.size);
            io->buffer_props.start_offset = std::min(io->buffer_props.start_offset, in_io.buffer_props.start_offset);
            io->buffer_props.size = end - io->buffer_props.start_offset;
            io->buffer_props.access |= in_io.buffer_props.access;
            io->buffer_props.pipeline_stages |= in_io.buffer_props.pipeline_stages;
        } else if (io->type == OpenGL::NodeIOType::Image) {
            auto& range = io->image_props.subresource_range;
            const auto& other = in_io.image_props.subresource_range;
            auto layer_end = std::max(range.base_array_layer + range.layer_count, other.base_array_layer + other.layer_count);
            auto mip_end = std::max(range.base_mip_level + range.level_count, other.base_mip_level + other.level_count);
            range.base_array_layer = std::min(range.base_array_layer, other.base_array_layer);
            range.base_mip_level = std::min(range.base_mip_level, other.base_mip_level);
            range.layer_count = layer_end - range.base_array_layer;
            range.level_count = mip_end - range.base_mip_level;
            range.aspect_mask |= other.aspect_mask;
            io->image_props.aspects_touched |= in_io.image_props.aspects_touched;
            io->image_props.access |= in_io.image_props.access;
            io->image_props.pipeline_stages |= in_io.image_props.pipeline_stages;
        } else {
            auto& props = io->swapchain_image_props;
            const auto& other = in_io.swapchain_image_props;
            props.aspects_touched |= other.aspects_touched;
            props.access |= other.access;
            props.pipeline_stages |= other.pipeline_stages;
            if (other.color_image_layout != Anvil::ImageLayout::UNKNOWN) props.color_image_layout = other.color_image_layout;
            if (other.ds_image_layout != Anvil::ImageLayout::UNKNOWN) props.ds_image_layout = other.ds_image_layout;
        }
        node_io_ptr_to_group_node_io_ptr_map[&in_io] = io;
        return;
    }
    ios.push_back(NodeIOUniquePtr(new NodeIO(in_io), std::default_delete<NodeIO>()));
    if (indexed_io) *indexed_io = ios.back().get();
    node_io_ptr_to_group_node_io_ptr_map[&in_io] = ios.back().get();
}

OpenGL::VKFrameGraph::VKFrameGraph(const OpenGL::IContextObjectManagers* in_frontend_ptr,
                                   const OpenGL::IBackend*               in_backend_ptr)
    :m_active_graph_node_ptr           (nullptr),
     m_active_group_node_ptr           (nullptr),
     m_active_subpass_id               (UINT32_MAX),
     m_acquired_swapchain_image_index  (UINT32_MAX),
     m_acquired_swapchain_reference_ptr(nullptr),
     m_backend_ptr                     (in_backend_ptr),
     m_frontend_ptr                    (in_frontend_ptr),
     m_swapchain_acquire_sem_ptr       (nullptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_assert(in_backend_ptr != nullptr);
}

OpenGL::VKFrameGraph::~VKFrameGraph()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* Stub */
}

void OpenGL::VKFrameGraph::add_node(OpenGL::VKFrameGraphNodeUniquePtr in_node_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    if (!in_node_ptr) return;
    
    std::lock_guard<std::mutex> lock(m_general_mutex);

    if (!m_node_ptrs.empty() && in_node_ptr->get_type() == FrameGraphNodeType::Image_Upload &&
        m_node_ptrs.back()->get_type() == FrameGraphNodeType::Image_Upload &&
        static_cast<VKNodes::ImageUpload*>(m_node_ptrs.back().get())->append(
            *static_cast<VKNodes::ImageUpload*>(in_node_ptr.get()))) return;

    m_node_ptrs.push_back(
        std::move(in_node_ptr)
    );
}

bool OpenGL::VKFrameGraph::bake_barriers(const std::vector<GroupNodeUniquePtr>& in_group_nodes_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto const device_ptr            = m_backend_ptr->get_device_ptr();
    bool       result                = false;
    auto const swapchain_manager_ptr = m_backend_ptr->get_swapchain_manager_ptr();

    for (uint32_t n_current_group_node = 0;
                  n_current_group_node < in_group_nodes_ptr.size();
                ++n_current_group_node)
    {
        /* Each group node is built of multiple "regular" nodes. Command stream generated by executing these nodes in order
         * defines what group node's command buffer does.
         * Regular nodes may use objects for various purposes, which implies we need to take care of layout transitions and
         * memory barriers in here. Group nodes may use different queue families, meaning we also need to handle ownership transfers,
         * every time a resource being accessed by the node was used on a different queue family by the preceding node.
         */
        const auto& current_group_node_ptr          = in_group_nodes_ptr.at(n_current_group_node);
        auto        current_group_node_queue_family = current_group_node_ptr->queue_family;

        current_group_node_ptr->intra_graph_node_pre_barriers.resize(static_cast<uint32_t>(current_group_node_ptr->graph_node_ptrs.size() ));

        /* 0. Determine which queue family this cmd buffer submission is being created for:
         *
         * a) Queue family is defined as anything != UNDEFINED under group_node::queue_family - straightforward.
         * b) Queue family is defined as UNDEFINED             under group_node::queue_family - two subcases:

         * b.1) Group node has no inputs and outputs          - no need for a queue
         * b.2) Group node has at least 1 input and/or output - need to use a queue coming from previous node's queue family (repeat the algo from the start using the new start queue fam value);
          *                                                     If unavailable, use universal queue fam.
         */
        {
            uint32_t temp_group_node_index = n_current_group_node;
            auto     temp_group_node_ptr   = in_group_nodes_ptr.at(temp_group_node_index).get();

            while (current_group_node_queue_family == Anvil::QueueFamilyType::UNDEFINED) /* a) */
            {
                if (temp_group_node_ptr->input_ptrs.size () == 0 &&
                    temp_group_node_ptr->output_ptrs.size() == 0)
                {
                    /* b.1) */
                    break;
                }

                if (temp_group_node_index == 0)
                {
                    current_group_node_queue_family = Anvil::QueueFamilyType::UNIVERSAL;

                    break;
                }

                temp_group_node_index--;
                temp_group_node_ptr   = in_group_nodes_ptr.at(temp_group_node_index).get();

                current_group_node_queue_family = temp_group_node_ptr->queue_family;
            }
        }

        /* 1. Cache the queue instance to be used for this group node. */
        {
            vkgl_assert(current_group_node_ptr->queue_ptr == nullptr);

            if (current_group_node_queue_family != Anvil::QueueFamilyType::UNDEFINED)
            {
                current_group_node_ptr->queue_ptr = m_backend_ptr->get_device_ptr()->get_universal_queue(0);
                vkgl_assert(current_group_node_ptr->queue_ptr != nullptr);
            }
        }

        /* 2. Determine what barriers need to injected at the beginning of group node's command buffer.
         *
         *    While we iterate over group node-level inputs and outputs, also fill out dst & src pipeline stage masks.
         */
        for (uint32_t n_current_input = 0;
                      n_current_input < static_cast<uint32_t>(current_group_node_ptr->input_ptrs.size() );
                    ++n_current_input)
        {
            const auto& current_input_ptr = current_group_node_ptr->input_ptrs.at(n_current_input);

            switch (current_input_ptr->type)
            {
                case OpenGL::NodeIOType::Buffer:
                {
                    /* Source access mask is determined by:
                    *
                    * 1) If there are incoming connections: ORing all access flags defined for connections where outputs of group nodes touching the buffer
                    *    are connected to the processed input.
                    * 2) If no incoming connections are defined: Assuming no access flags are required.
                    *
                    * TODO: Define barriers for buffer memory ranges, instead of buffer instances.
                    */
                    std::vector<std::vector<Anvil::BufferBarrier>* > post_buffer_barrier_vec_ptrs_vec;
                    Anvil::AccessFlags                               src_access_mask                  = Anvil::AccessFlagBits::NONE;

                    for (const auto& current_incoming_connection_ptr : current_group_node_ptr->incoming_group_node_connections_ptr)
                    {
                        if (current_incoming_connection_ptr->n_dst_group_node_input == n_current_input)
                        {
                            const auto src_access         = current_incoming_connection_ptr->src_group_node_io_ptr->buffer_props.access;
                            auto       src_group_node_ptr = current_incoming_connection_ptr->src_group_node_ptr;

                            vkgl_assert(current_incoming_connection_ptr->src_group_node_io_ptr->type == OpenGL::NodeIOType::Buffer);

                            src_access_mask                                                     |= current_incoming_connection_ptr->src_group_node_io_ptr->buffer_props.access;
                            current_group_node_ptr->group_node_pre_barriers.src_pipeline_stages |= current_incoming_connection_ptr->src_group_node_io_ptr->buffer_props.pipeline_stages;
                            src_group_node_ptr->group_node_post_barriers.src_pipeline_stages    |= current_incoming_connection_ptr->src_group_node_io_ptr->buffer_props.pipeline_stages;

                            post_buffer_barrier_vec_ptrs_vec.push_back(&src_group_node_ptr->group_node_post_barriers.buffer_barriers);
                        }
                    }

                    {
                        Anvil::PipelineStageFlags src_pipeline_stages = Anvil::PipelineStageFlagBits::NONE;

                        process_buffer_node_input(current_group_node_ptr->group_node_pre_barriers.buffer_barriers,
                                                  post_buffer_barrier_vec_ptrs_vec,
                                                  current_input_ptr.get(),
                                                  current_group_node_ptr->queue_ptr,
                                                  src_access_mask,
                                                  src_pipeline_stages);

                        current_group_node_ptr->group_node_pre_barriers.src_pipeline_stages  |= src_pipeline_stages;
                        current_group_node_ptr->group_node_post_barriers.src_pipeline_stages |= src_pipeline_stages;

                        current_group_node_ptr->group_node_pre_barriers.dst_pipeline_stages  |= current_input_ptr->buffer_props.pipeline_stages;
                        current_group_node_ptr->group_node_post_barriers.dst_pipeline_stages |= current_input_ptr->buffer_props.pipeline_stages;
                    }

                    continue;
                }

                case OpenGL::NodeIOType::Image:
                {
                    /* Source access mask is determined by:
                    *
                    * 1) If there are incoming connections: ORing all access flags defined for connections where outputs of group nodes touching the image
                    *    are connected to the processed input.
                    * 2) If no incoming connections are defined: Assuming no access flags are required.
                    */
                    Anvil::AccessFlags src_access_mask = Anvil::AccessFlagBits::NONE;

                    {
                        for (const auto& current_incoming_connection_ptr : current_group_node_ptr->incoming_group_node_connections_ptr)
                        {
                            if (current_incoming_connection_ptr->n_dst_group_node_input == n_current_input)
                            {
                                const auto src_access = current_incoming_connection_ptr->src_group_node_io_ptr->image_props.access;

                                vkgl_assert(current_incoming_connection_ptr->src_group_node_io_ptr->type == OpenGL::NodeIOType::Image);

                                src_access_mask                                                     |= current_incoming_connection_ptr->src_group_node_io_ptr->image_props.access;
                                current_group_node_ptr->group_node_pre_barriers.src_pipeline_stages |= current_incoming_connection_ptr->src_group_node_io_ptr->image_props.pipeline_stages;
                            }
                        }
                    }

                    /* Create & append the image memory barriers.. */
                    process_image_node_input(current_group_node_ptr->group_node_pre_barriers.image_barriers,
                                               current_input_ptr.get(),
                                               current_group_node_ptr->queue_ptr,
                                               src_access_mask,
                                               current_group_node_ptr->group_node_pre_barriers.src_pipeline_stages,
                                               current_group_node_ptr->uses_renderpass);

                    current_group_node_ptr->group_node_pre_barriers.dst_pipeline_stages |= current_input_ptr->image_props.pipeline_stages;

                    continue;
                }

                case OpenGL::NodeIOType::Swapchain_Image:
                {
                    /* Source access mask is determined by:
                     *
                     * 1) If there are incoming connections: ORing all access flags defined for connections where outputs of group nodes touching the swapcain image
                     *    are connected to the processed input.
                     * 2) If no incoming connections are defined: Assuming no access flags are required (ie. acquisition happened)
                     *
                     * TODO: 2) breaks if frame graph does not encapsulate both acquire and present nodes for the same swapchain image !!
                     *         (ie. acquire, draw draw draw, flush, draw draw draw, present). NEEDS MORE THOUGHT.
                     */
                    Anvil::AccessFlags color_src_access_mask = Anvil::AccessFlagBits::NONE;
                    Anvil::AccessFlags ds_src_access_mask    = Anvil::AccessFlagBits::NONE;

                    {
                        Anvil::AccessFlags src_access_mask               = Anvil::AccessFlagBits::NONE;

                        // Acquisition and layout state survive glFlush/glFinish submissions.

                        for (const auto& current_incoming_connection_ptr : current_group_node_ptr->incoming_group_node_connections_ptr)
                        {
                            if (current_incoming_connection_ptr->n_dst_group_node_input == n_current_input)
                            {
                                const auto src_access = current_incoming_connection_ptr->src_group_node_io_ptr->swapchain_image_props.access;

                                vkgl_assert(current_incoming_connection_ptr->src_group_node_io_ptr->type == OpenGL::NodeIOType::Swapchain_Image);

                                src_access_mask                                                     |= current_incoming_connection_ptr->src_group_node_io_ptr->swapchain_image_props.access;
                                current_group_node_ptr->group_node_pre_barriers.src_pipeline_stages |= current_incoming_connection_ptr->src_group_node_io_ptr->swapchain_image_props.pipeline_stages;
                            }
                        }

                        /* NOTE: Access mask needs to be split correctly between color & DS images the default FB is built of. */
                        split_access_mask_to_color_and_ds_access_masks(src_access_mask,
                                                                      &color_src_access_mask,
                                                                      &ds_src_access_mask);
                    }

                    /* Create & append the image memory barriers.. */
                    process_swapchain_image_node_input(current_group_node_ptr->group_node_pre_barriers.image_barriers,
                                                       current_input_ptr.get(),
                                                       current_group_node_ptr->queue_ptr,
                                                       color_src_access_mask,
                                                       ds_src_access_mask,
                                                       current_group_node_ptr->group_node_pre_barriers.src_pipeline_stages,
                                                       current_group_node_ptr->uses_renderpass);

                    current_group_node_ptr->group_node_pre_barriers.dst_pipeline_stages |= current_input_ptr->swapchain_image_props.pipeline_stages;

                    break;
                }

                default:
                {
                    vkgl_assert_fail();
                }
            }
        }

        /* Ditto for situations when we move from node (N-1) to (N), both located within the same group node. */
        for (const auto& current_connection : current_group_node_ptr->intra_graph_node_connections)
        {
            auto&       dst_graph_node_pre_barriers = current_group_node_ptr->intra_graph_node_pre_barriers.at(current_connection.n_dst_graph_node);
            const auto& dst_io                      = current_group_node_ptr->graph_node_ptrs.at(current_connection.n_dst_graph_node)->get_info_ptr()->inputs.at (current_connection.n_dst_graph_node_input);
            const auto& src_io                      = current_group_node_ptr->graph_node_ptrs.at(current_connection.n_src_graph_node)->get_info_ptr()->outputs.at(current_connection.n_src_graph_node_output);

            /* NOTE: Ignore events/fences/sems requested for node IOs. These should've been handled in previous step. */
            vkgl_assert(src_io.type == dst_io.type);

            switch (dst_io.type)
            {
                case OpenGL::NodeIOType::Buffer:
                {
                    std::vector<std::vector<Anvil::BufferBarrier>* > post_buffer_barrier_vec_ptrs_vec;
                    Anvil::AccessFlags                               dst_access_mask                  = src_io.buffer_props.access;

                    {
                        process_buffer_node_input(dst_graph_node_pre_barriers.buffer_barriers,
                                                  post_buffer_barrier_vec_ptrs_vec,
                                                  &dst_io,
                                                  current_group_node_ptr->queue_ptr,
                                                  dst_access_mask,
                                                  dst_graph_node_pre_barriers.src_pipeline_stages);

                        dst_graph_node_pre_barriers.dst_pipeline_stages |= dst_io.buffer_props.pipeline_stages;
                        dst_graph_node_pre_barriers.src_pipeline_stages |= src_io.buffer_props.pipeline_stages;
                    }

                    continue;
                }

                case OpenGL::NodeIOType::Image:
                {
                    const auto         dst_access_mask       = src_io.image_props.access;

                    /* Create & append the image memory barriers.. */

                    process_image_node_input(dst_graph_node_pre_barriers.image_barriers,
                                                  &dst_io,
                                                   current_group_node_ptr->queue_ptr,
                                                   dst_access_mask,
                                                   dst_graph_node_pre_barriers.src_pipeline_stages,
                                                   current_group_node_ptr->uses_renderpass);

                    dst_graph_node_pre_barriers.dst_pipeline_stages |= dst_io.image_props.pipeline_stages;
                    dst_graph_node_pre_barriers.src_pipeline_stages |= src_io.image_props.pipeline_stages;

                    continue;
                }

                case OpenGL::NodeIOType::Swapchain_Image:
                {
                    const auto         dst_access_mask       = src_io.swapchain_image_props.access;
                    Anvil::AccessFlags dst_access_mask_color = Anvil::AccessFlagBits::NONE;
                    Anvil::AccessFlags dst_access_mask_ds    = Anvil::AccessFlagBits::NONE;

                    split_access_mask_to_color_and_ds_access_masks(dst_access_mask,
                                                                  &dst_access_mask_color,
                                                                  &dst_access_mask_ds);

                    /* Create & append the image memory barriers.. */

                    process_swapchain_image_node_input(dst_graph_node_pre_barriers.image_barriers,
                                                      &dst_io,
                                                       current_group_node_ptr->queue_ptr,
                                                       dst_access_mask_color,
                                                       dst_access_mask_ds,
                                                       dst_graph_node_pre_barriers.src_pipeline_stages,
                                                       current_group_node_ptr->uses_renderpass);

                    dst_graph_node_pre_barriers.dst_pipeline_stages |= dst_io.swapchain_image_props.pipeline_stages;
                    dst_graph_node_pre_barriers.src_pipeline_stages |= src_io.swapchain_image_props.pipeline_stages;

                    break;
                }

                default:
                {
                    vkgl_assert_fail();

                    goto end;
                }
            }
        }

        /* Now that all barriers have been stored for the group node, check if a queue fam has actually been assigned to this group node.
         * If not, make sure to force one - otherwise we wouldn't be able to actually execute the barriers!
         */
        if ((current_group_node_ptr->group_node_pre_barriers.buffer_barriers.size() >  0                                 ||
             current_group_node_ptr->group_node_pre_barriers.image_barriers.size () >  0)                                &&
             current_group_node_ptr->queue_family                                   == Anvil::QueueFamilyType::UNDEFINED)
        {
            current_group_node_ptr->queue_family = Anvil::QueueFamilyType::UNIVERSAL;
        }
    }

    result = true;
end:
    return result;
}

bool OpenGL::VKFrameGraph::bake_framebuffers(const std::vector<GroupNodeUniquePtr>& in_group_nodes_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto                           backend_fb_manager_ptr        = m_backend_ptr->get_framebuffer_manager_ptr();
    auto                           backend_image_manager_ptr 	= m_backend_ptr->get_image_manager_ptr  	();
    auto                           backend_swapchain_manager_ptr = m_backend_ptr->get_swapchain_manager_ptr  ();
    auto                           device_ptr                    = m_backend_ptr->get_device_ptr             ();
    std::vector<Anvil::ImageView*> fb_image_view_ptrs_vec;
    bool                           result                        = false;

    for (auto& current_group_node_ptr : in_group_nodes_ptr)
    {
        Anvil::Framebuffer* fb_ptr = nullptr;

        if (!current_group_node_ptr->uses_renderpass)
        {
            continue;
        }

        fb_image_view_ptrs_vec.clear();

        for (const auto current_output_ptr : current_group_node_ptr->renderpass_attachments)
        {
            switch (current_output_ptr->type)
            {
                case OpenGL::NodeIOType::Buffer:
                {
                    /* Don't care */
                    continue;
                }

                case OpenGL::NodeIOType::Image:
                {
                    const auto image_view_ptr = backend_image_manager_ptr->get_attachment_view(
                        current_output_ptr->image_reference_ptr,
                        current_output_ptr->image_props.subresource_range.base_mip_level,
                        current_output_ptr->image_props.subresource_range.base_array_layer);
                    
                    vkgl_assert(image_view_ptr != nullptr);
                    
                    fb_image_view_ptrs_vec.push_back(image_view_ptr);
                    
                    continue;
                }

                case OpenGL::NodeIOType::Swapchain_Image:
                {
                    auto        swapchain_color_image_view_ptr = m_acquired_swapchain_reference_ptr->get_payload().swapchain_ptr->get_image_view(m_acquired_swapchain_image_index);

                    vkgl_assert(swapchain_color_image_view_ptr != nullptr);

                    fb_image_view_ptrs_vec.push_back(swapchain_color_image_view_ptr);

                    if ((current_output_ptr->swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::DEPTH_BIT)   != 0 ||
                        (current_output_ptr->swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::STENCIL_BIT) != 0)
                    {
                        auto swapchain_ds_image_view_ptr = backend_swapchain_manager_ptr->get_ds_image_view(m_acquired_swapchain_reference_ptr->get_payload().time_marker,
                                                                                                            m_acquired_swapchain_image_index);
                        vkgl_assert(swapchain_ds_image_view_ptr != nullptr);

                        fb_image_view_ptrs_vec.push_back(swapchain_ds_image_view_ptr);
                    }

                    break;
                }

                default:
                {
                    vkgl_assert_fail();

                    continue;
                }
            }
        }

        vkgl_assert(current_group_node_ptr->framebuffer_n_layers != 0);
        vkgl_assert(current_group_node_ptr->framebuffer_size[0]  != 0);
        vkgl_assert(current_group_node_ptr->framebuffer_size[1]  != 0);
        vkgl_assert(current_group_node_ptr->renderpass_ptr       != nullptr);

        fb_ptr = backend_fb_manager_ptr->get_framebuffer(fb_image_view_ptrs_vec,
                                                         current_group_node_ptr->framebuffer_size[0], /* in_width  */
                                                         current_group_node_ptr->framebuffer_size[1], /* in_height */
                                                         current_group_node_ptr->framebuffer_n_layers,
                                                         current_group_node_ptr->renderpass_ptr);
        vkgl_assert(fb_ptr != nullptr);

        current_group_node_ptr->framebuffer_ptr = fb_ptr;
    }

    result = true;
end:
    return result;
}

bool OpenGL::VKFrameGraph::bake_renderpasses(const std::vector<GroupNodeUniquePtr>&                                                            in_group_nodes_ptr,
                                             const std::unordered_map<const GroupNode*, std::vector<GroupNodeToGroupNodeSquashedConnection> >* in_src_dst_group_node_connections_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    bool result                = false;
    auto rp_manager_ptr        = m_backend_ptr->get_renderpass_manager_ptr();
    auto swapchain_manager_ptr = m_backend_ptr->get_swapchain_manager_ptr ();

    typedef struct DependencyData
    {
        Anvil::AccessFlags        dst_access_mask;
        Anvil::PipelineStageFlags dst_pipeline_stages;
        Anvil::AccessFlags        src_access_mask;
        Anvil::PipelineStageFlags src_pipeline_stages;

        DependencyData()
            :dst_access_mask    (Anvil::AccessFlagBits::NONE),
             dst_pipeline_stages(Anvil::PipelineStageFlagBits::NONE),
             src_access_mask    (Anvil::AccessFlagBits::NONE),
             src_pipeline_stages(Anvil::PipelineStageFlagBits::NONE)
        {
            /* Stub */
        }

        DependencyData& operator|=(const DependencyData& in_data)
        {
            dst_access_mask     |= in_data.dst_access_mask;
            dst_pipeline_stages |= in_data.dst_pipeline_stages;
            src_access_mask     |= in_data.src_access_mask;
            src_pipeline_stages |= in_data.src_pipeline_stages;

            return *this;
        }
    } DependencyData;

    for (uint32_t n_current_group_node = 0;
                  n_current_group_node < static_cast<uint32_t>(in_group_nodes_ptr.size() );
                ++n_current_group_node)
    {
        auto&                                current_group_node_ptr          (in_group_nodes_ptr.at(n_current_group_node) );
        Anvil::RenderPassCreateInfoUniquePtr rp_create_info_ptr              (new Anvil::RenderPassCreateInfo(m_backend_ptr->get_device_ptr() ));
        std::unordered_map<Anvil::Image*, Anvil::RenderPassAttachmentID> image_attachment_ids;
        Anvil::RenderPassAttachmentID        rp_swapchain_color_attachment_id(UINT32_MAX);
        Anvil::RenderPassAttachmentID        rp_swapchain_ds_attachment_id   (UINT32_MAX);

        if (!current_group_node_ptr->uses_renderpass)
        {
            continue;
        }

        /* Each group node is allotted a unique RP. RP manager handles potential RP reuse across group nodes.
         *
         * 1. Any output used by the group node = RP attachment.
         * 2. Compatible consecutive draws share subpass zero.
         * 3. Each regular node's image output is associated with a RP attachment by means of a subpass attachment. Image layouts need to be deduced
         *    using context state assocaited with the node.
         * 4. Any intra-graph node dependency needs to be translated to subpass dependencies.
         * 5. Any pipeline stage+access mask dependencies defined for graph node inputs may need to be translated to external->subpass dependencies.
         * 6. Any pipeline stage+access mask dependencies defined for graph node outputs may need to be translated to subpass->external dependencies.
         * 7. TODO: (Not a concern for GL 3.2) Any feedback loops require self-subpass dependencies.
         *
         * TODO: Aliasing support. Need an actual use case to verify implementation.
         */

        /* 1) */
        Anvil::ImageLayout initial_swapchain_color_layout            = Anvil::ImageLayout::UNKNOWN;
        Anvil::ImageLayout initial_swapchain_ds_layout               = Anvil::ImageLayout::UNKNOWN;
        bool               is_swapchain_color_aspect_input_defined   = false;
        bool               is_swapchain_depth_aspect_input_defined   = false;
        bool               is_swapchain_stencil_aspect_input_defined = false;

        for (const auto& current_input_ptr : current_group_node_ptr->input_ptrs)
        {
            switch (current_input_ptr->type)
            {
                case OpenGL::NodeIOType::Buffer:
                {
                    /* Not a texture - get out. */
                    continue;
                }
                
                case OpenGL::NodeIOType::Image:
                    break;

            	case OpenGL::NodeIOType::Swapchain_Image:
            	{
                    vkgl_assert(current_input_ptr->swapchain_image_props.aspects_touched != Anvil::ImageAspectFlagBits::NONE);
        
                    if ((current_input_ptr->swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::COLOR_BIT) != 0)
                    {
                        is_swapchain_color_aspect_input_defined  = true;
                        initial_swapchain_color_layout           = current_input_ptr->swapchain_image_props.color_image_layout; 
                    }
        
                    if (((current_input_ptr->swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::DEPTH_BIT)   != 0) ||
                        ((current_input_ptr->swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::STENCIL_BIT) != 0))
                    {
                        vkgl_assert(initial_swapchain_ds_layout == Anvil::ImageLayout::UNKNOWN); //< todo? likely to fire if both depth and stencil aspects are touched.
        
                        is_swapchain_depth_aspect_input_defined   |= ((current_input_ptr->swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::DEPTH_BIT)   != 0);
                        is_swapchain_stencil_aspect_input_defined |= ((current_input_ptr->swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::STENCIL_BIT) != 0);
                        initial_swapchain_ds_layout                = current_input_ptr->swapchain_image_props.ds_image_layout;
                    }
                    
                    continue;
                }
                
                default:
                {
                    vkgl_assert_fail();

                    continue;
                }
            }
        }

        auto& attachments = current_group_node_ptr->renderpass_attachments;
        auto add_attachment = [&](const OpenGL::NodeIO* io) {
            if (io->type == OpenGL::NodeIOType::Buffer) return;
            if (io->type == OpenGL::NodeIOType::Image &&
                io->image_props.image_layout != Anvil::ImageLayout::COLOR_ATTACHMENT_OPTIMAL &&
                io->image_props.image_layout != Anvil::ImageLayout::DEPTH_STENCIL_ATTACHMENT_OPTIMAL &&
                io->image_props.image_layout != Anvil::ImageLayout::DEPTH_STENCIL_READ_ONLY_OPTIMAL) return;
            for (auto existing : attachments) {
                if (existing->type == io->type && (io->type == OpenGL::NodeIOType::Swapchain_Image ||
                    existing->image_reference_ptr->get_payload().image_ptr == io->image_reference_ptr->get_payload().image_ptr)) return;
            }
            attachments.push_back(io);
        };
        for (const auto& io : current_group_node_ptr->output_ptrs) add_attachment(io.get());
        for (const auto& io : current_group_node_ptr->input_ptrs) add_attachment(io.get());

        for (const auto current_output_ptr : attachments)
        {
            switch (current_output_ptr->type)
            {
                case OpenGL::NodeIOType::Buffer:
                {
                    /* Not a texture - get out. */
                    continue;
                }

                case OpenGL::NodeIOType::Image:
                {
                    auto image = current_output_ptr->image_reference_ptr->get_payload().image_ptr;
                    const auto info = image->get_create_info_ptr();
                    Anvil::ImageAspectFlags inputs = Anvil::ImageAspectFlagBits::NONE;
                    Anvil::ImageAspectFlags outputs = Anvil::ImageAspectFlagBits::NONE;
                    auto initial_layout = current_output_ptr->image_props.image_layout;
                    for (const auto& io : current_group_node_ptr->input_ptrs) {
                        if (io->type == OpenGL::NodeIOType::Image && io->image_reference_ptr->get_payload().image_ptr == image) {
                            inputs |= io->image_props.aspects_touched;
                            initial_layout = io->image_props.image_layout;
                        }
                    }
                    for (const auto& io : current_group_node_ptr->output_ptrs) {
                        if (io->type == OpenGL::NodeIOType::Image && io->image_reference_ptr->get_payload().image_ptr == image)
                            outputs |= io->image_props.aspects_touched;
                    }
                    auto& id = image_attachment_ids[image];
                    if ((current_output_ptr->image_props.aspects_touched & Anvil::ImageAspectFlagBits::COLOR_BIT) != 0) {
                        rp_create_info_ptr->add_color_attachment(info->get_format(), info->get_sample_count(),
                            (inputs & Anvil::ImageAspectFlagBits::COLOR_BIT) != 0 ? Anvil::AttachmentLoadOp::LOAD : Anvil::AttachmentLoadOp::DONT_CARE,
                            Anvil::AttachmentStoreOp::STORE, initial_layout, current_output_ptr->image_props.image_layout, false, &id);
                    } else {
                        rp_create_info_ptr->add_depth_stencil_attachment(info->get_format(), info->get_sample_count(),
                            (inputs & Anvil::ImageAspectFlagBits::DEPTH_BIT) != 0 ? Anvil::AttachmentLoadOp::LOAD : Anvil::AttachmentLoadOp::DONT_CARE,
                            Anvil::AttachmentStoreOp::STORE,
                            (inputs & Anvil::ImageAspectFlagBits::STENCIL_BIT) != 0 ? Anvil::AttachmentLoadOp::LOAD : Anvil::AttachmentLoadOp::DONT_CARE,
                            Anvil::AttachmentStoreOp::STORE, initial_layout, current_output_ptr->image_props.image_layout, false, &id);
                    }
                    continue;
                }

                case OpenGL::NodeIOType::Swapchain_Image:
                {
                    const auto& swapchain_payload           = m_acquired_swapchain_reference_ptr->get_payload();
                    auto        color_image_create_info_ptr = swapchain_payload.swapchain_ptr->get_image              (0 /* in_n_swapchain_image */)->get_create_info_ptr();
                    auto        ds_image_ptr                = swapchain_manager_ptr->get_ds_image                     (swapchain_payload.time_marker,
                                                                                                                       0 /* in_n_swapchain_image */);
                    auto        ds_image_create_info_ptr    = (ds_image_ptr != nullptr) ? (ds_image_ptr->get_create_info_ptr() )
                                                                                        : nullptr;

                    vkgl_assert(color_image_create_info_ptr      != nullptr);
                    vkgl_assert(rp_swapchain_color_attachment_id == UINT32_MAX);
                    vkgl_assert(rp_swapchain_ds_attachment_id    == UINT32_MAX);

                    const bool is_swapchain_color_aspect_output_defined   = (current_output_ptr->swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::COLOR_BIT)   != 0;
                    const bool is_swapchain_depth_aspect_output_defined   = (current_output_ptr->swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::DEPTH_BIT)   != 0;
                    const bool is_swapchain_stencil_aspect_output_defined = (current_output_ptr->swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::STENCIL_BIT) != 0;

                    rp_create_info_ptr->add_color_attachment(color_image_create_info_ptr->get_format      (),
                                                             color_image_create_info_ptr->get_sample_count(),
                                                             (is_swapchain_color_aspect_input_defined)  ? Anvil::AttachmentLoadOp::LOAD
                                                                                                        : Anvil::AttachmentLoadOp::DONT_CARE,
                                                             (is_swapchain_color_aspect_output_defined) ? Anvil::AttachmentStoreOp::STORE
                                                                                                        : Anvil::AttachmentStoreOp::DONT_CARE,
                                                             initial_swapchain_color_layout,
                                                             current_output_ptr->swapchain_image_props.color_image_layout,
                                                             false, /* in_may_alias */
                                                            &rp_swapchain_color_attachment_id);

                    if (is_swapchain_depth_aspect_input_defined    ||
                        is_swapchain_depth_aspect_output_defined   ||
                        is_swapchain_stencil_aspect_input_defined  ||
                        is_swapchain_stencil_aspect_output_defined)
                    {
                        rp_create_info_ptr->add_depth_stencil_attachment(ds_image_create_info_ptr->get_format      (),
                                                                         ds_image_create_info_ptr->get_sample_count(),
                                                                         (is_swapchain_depth_aspect_input_defined)    ? Anvil::AttachmentLoadOp::LOAD
                                                                                                                      : Anvil::AttachmentLoadOp::DONT_CARE,
                                                                         (is_swapchain_depth_aspect_output_defined)   ? Anvil::AttachmentStoreOp::STORE
                                                                                                                      : Anvil::AttachmentStoreOp::DONT_CARE,
                                                                         (is_swapchain_stencil_aspect_input_defined)  ? Anvil::AttachmentLoadOp::LOAD
                                                                                                                      : Anvil::AttachmentLoadOp::DONT_CARE,
                                                                         (is_swapchain_stencil_aspect_output_defined) ? Anvil::AttachmentStoreOp::STORE
                                                                                                                      : Anvil::AttachmentStoreOp::DONT_CARE,
                                                                         initial_swapchain_ds_layout,
                                                                         current_output_ptr->swapchain_image_props.ds_image_layout,
                                                                         false, /* in_may_alias */
                                                                        &rp_swapchain_ds_attachment_id);
                    }

                    continue;
                }

                default:
                {
                    vkgl_assert_fail();

                    continue;
                }
            }
        }

        /* 2) and 3) */
        for (uint32_t n_graph_node = 0;
                      n_graph_node < (current_group_node_ptr->uses_single_subpass ? 1u : static_cast<uint32_t>(current_group_node_ptr->graph_node_ptrs.size()));
                    ++n_graph_node)
        {
            /* Create the subpass. */
            const auto&      current_graph_node_ptr      = current_group_node_ptr->graph_node_ptrs.at(n_graph_node);
            const auto       current_graph_node_info_ptr = current_graph_node_ptr->get_info_ptr      ();
            Anvil::SubPassID subpass_id                  = UINT32_MAX;

            vkgl_assert(current_graph_node_ptr->get_renderpass_support_scope() == OpenGL::RenderpassSupportScope::Required  ||
                        current_graph_node_ptr->get_renderpass_support_scope() == OpenGL::RenderpassSupportScope::Supported);

            if (!rp_create_info_ptr->add_subpass(&subpass_id) )
            {
                vkgl_assert_fail();

                goto end;
            }

            vkgl_assert(subpass_id == n_graph_node);

            /* Traverse node outputs. For image attachments, add a corresponding subpass attachment */
            std::vector<OpenGL::NodeIO> subpass_attachments = current_graph_node_info_ptr->outputs;
            for (const auto& input : current_graph_node_info_ptr->inputs) {
                if (input.type != OpenGL::NodeIOType::Swapchain_Image &&
                    (input.type != OpenGL::NodeIOType::Image || image_attachment_ids.count(input.image_reference_ptr->get_payload().image_ptr) == 0)) continue;
                bool found = false;
                for (const auto& output : subpass_attachments)
                    if (output.type == input.type && (input.type == OpenGL::NodeIOType::Swapchain_Image ||
                        output.image_reference_ptr->get_payload().image_ptr == input.image_reference_ptr->get_payload().image_ptr)) found = true;
                if (!found) subpass_attachments.push_back(input);
            }
            std::unordered_map<Anvil::Image*, bool> ds_added;
            for (const auto& current_output : subpass_attachments)
            {
                switch (current_output.type)
                {
                    case OpenGL::NodeIOType::Buffer:
                    {
                        /* Not a texture - get out. */
                        continue;
                    }

                    case OpenGL::NodeIOType::Image:
                    {
                        if ((current_output.image_props.aspects_touched & Anvil::ImageAspectFlagBits::COLOR_BIT) != 0)
                        {
                            vkgl_assert(current_output.image_props.image_layout != Anvil::ImageLayout::UNDEFINED &&
                                        current_output.image_props.image_layout != Anvil::ImageLayout::UNKNOWN);
                            vkgl_assert(current_output.image_props.fs_output_location != UINT32_MAX);

                            rp_create_info_ptr->add_subpass_color_attachment(subpass_id,
                                                                             current_output.image_props.image_layout,
                                                                             image_attachment_ids.at(current_output.image_reference_ptr->get_payload().image_ptr),
                                                                             current_output.image_props.fs_output_location,
                                                                             nullptr); /* in_opt_attachment_resolve_id_ptr */
                        }

                        if ((current_output.image_props.aspects_touched & Anvil::ImageAspectFlagBits::DEPTH_BIT)   != 0 ||
                            (current_output.image_props.aspects_touched & Anvil::ImageAspectFlagBits::STENCIL_BIT) != 0)
                        {
                            vkgl_assert(current_output.image_props.image_layout != Anvil::ImageLayout::UNDEFINED &&
                                        current_output.image_props.image_layout != Anvil::ImageLayout::UNKNOWN);

                            if (ds_added[current_output.image_reference_ptr->get_payload().image_ptr]) continue;
                            ds_added[current_output.image_reference_ptr->get_payload().image_ptr] = true;
                            rp_create_info_ptr->add_subpass_depth_stencil_attachment(subpass_id,
                                                                                     current_output.image_props.image_layout,
                                                                                     image_attachment_ids.at(current_output.image_reference_ptr->get_payload().image_ptr));
                        }

                        continue;
                    }

                    case OpenGL::NodeIOType::Swapchain_Image:
                    {
                        if ((current_output.swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::COLOR_BIT) != 0)
                        {
                            vkgl_assert(current_output.swapchain_image_props.color_image_layout != Anvil::ImageLayout::UNDEFINED &&
                                        current_output.swapchain_image_props.color_image_layout != Anvil::ImageLayout::UNKNOWN);
                            vkgl_assert(current_output.swapchain_image_props.fs_output_location != UINT32_MAX);

                            rp_create_info_ptr->add_subpass_color_attachment(subpass_id,
                                                                             current_output.swapchain_image_props.color_image_layout,
                                                                             rp_swapchain_color_attachment_id,
                                                                             current_output.swapchain_image_props.fs_output_location,
                                                                             nullptr); /* in_opt_attachment_resolve_id_ptr */
                        }

                        if ((current_output.swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::DEPTH_BIT)   != 0 ||
                            (current_output.swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::STENCIL_BIT) != 0)
                        {
                            vkgl_assert(current_output.swapchain_image_props.ds_image_layout != Anvil::ImageLayout::UNDEFINED &&
                                        current_output.swapchain_image_props.ds_image_layout != Anvil::ImageLayout::UNKNOWN);

                            rp_create_info_ptr->add_subpass_depth_stencil_attachment(subpass_id,
                                                                                     current_output.swapchain_image_props.ds_image_layout,
                                                                                     rp_swapchain_ds_attachment_id);
                        }

                        continue;
                    }

                    default:
                    {
                        vkgl_assert_fail();

                        continue;
                    }
                }
            }
        }

        /* 4)
         *
         * NOTE: We first ORify properties of intra-graph node connections defined for each graph node, before using the coalesced information
         *       to add subpass connections. The reason is VK 1.0 spec does not appear to define if it is legal to define multiple subpass dependencies
         *       for the same <src subpass, dst subpass> pair and - if so - how such redefinitions should be interpreted.
         */
        {
            std::map<std::pair<Anvil::SubPassID, Anvil::SubPassID>, DependencyData> subpass_pair_to_dep_map;

            for (const auto& current_connection : current_group_node_ptr->intra_graph_node_connections)
            {
                const auto&            dst_graph_node_ptr    = current_group_node_ptr->graph_node_ptrs.at   (current_connection.n_dst_graph_node);
                const auto&            dst_graph_node_input  = dst_graph_node_ptr->get_info_ptr()->inputs.at(current_connection.n_dst_graph_node_input);
                const Anvil::SubPassID dst_subpass_id        = static_cast<Anvil::SubPassID>(current_connection.n_dst_graph_node);
                DependencyData         new_dep;
                const auto&            src_graph_node_ptr    = current_group_node_ptr->graph_node_ptrs.at    (current_connection.n_src_graph_node);
                const auto&            src_graph_node_output = src_graph_node_ptr->get_info_ptr()->outputs.at(current_connection.n_src_graph_node_output);
                const Anvil::SubPassID src_subpass_id        = static_cast<Anvil::SubPassID>(current_connection.n_src_graph_node);

                vkgl_assert(src_graph_node_output.type == dst_graph_node_input.type);

                switch (src_graph_node_output.type)
                {
                    case OpenGL::NodeIOType::Buffer:
                    {
                        /* Not a texture - get out. */
                        continue;
                    }

                    case OpenGL::NodeIOType::Image:
                    {
                        new_dep.dst_access_mask     = dst_graph_node_input.image_props.access;
                        new_dep.dst_pipeline_stages = dst_graph_node_input.image_props.pipeline_stages;
                        new_dep.src_access_mask     = src_graph_node_output.image_props.access;
                        new_dep.src_pipeline_stages = src_graph_node_output.image_props.pipeline_stages;

                        break;
                    }

                    case OpenGL::NodeIOType::Swapchain_Image:
                    {
                        new_dep.dst_access_mask     = dst_graph_node_input.swapchain_image_props.access;
                        new_dep.dst_pipeline_stages = dst_graph_node_input.swapchain_image_props.pipeline_stages;
                        new_dep.src_access_mask     = src_graph_node_output.swapchain_image_props.access;
                        new_dep.src_pipeline_stages = src_graph_node_output.swapchain_image_props.pipeline_stages;

                        break;
                    }

                    default:
                    {
                        vkgl_assert_fail();

                        continue;
                    }
                }

                subpass_pair_to_dep_map[std::pair<Anvil::SubPassID, Anvil::SubPassID>(src_subpass_id, dst_subpass_id)] |= new_dep;
            }

            for (const auto& current_dep_data : subpass_pair_to_dep_map)
            {
                const auto& dst_subpass_id   = current_dep_data.first.second;
                const auto& src_subpass_id   = current_dep_data.first.first;
                const auto& subpass_dep_data = current_dep_data.second;

                /* Note: GL 3.2 does not support by-region dependencies */
                rp_create_info_ptr->add_subpass_to_subpass_dependency(src_subpass_id,
                                                                      dst_subpass_id,
                                                                      subpass_dep_data.src_pipeline_stages,
                                                                      subpass_dep_data.dst_pipeline_stages,
                                                                      subpass_dep_data.src_access_mask,
                                                                      subpass_dep_data.dst_access_mask,
                                                                      Anvil::DependencyFlagBits::NONE);
            }
        }

        /* 5) and 6)
         *
         * Same OR rules as above apply.
         */
        {
            std::map<Anvil::SubPassID, DependencyData> external_to_subpass_deps;
            std::map<Anvil::SubPassID, DependencyData> subpass_to_external_deps;

            /* external->subpass deps. */
            for (const auto& current_connection_data_ptr : current_group_node_ptr->incoming_group_node_connections_ptr)
            {
                const OpenGL::NodeIO* dst_group_node_io_ptr = nullptr;
                DependencyData        new_input_dep;
                const auto&           src_group_node_io_ptr = current_connection_data_ptr->src_group_node_io_ptr;
                const auto&           src_group_node_ptr    = current_connection_data_ptr->src_group_node_ptr;

                if (current_connection_data_ptr->n_dst_group_node != n_current_group_node)
                {
                    continue;
                }

                dst_group_node_io_ptr = current_group_node_ptr->input_ptrs.at(current_connection_data_ptr->n_dst_group_node_input).get();

                vkgl_assert(dst_group_node_io_ptr       != nullptr);
                vkgl_assert(dst_group_node_io_ptr->type == src_group_node_io_ptr->type);
                vkgl_assert(src_group_node_io_ptr       != nullptr);
                vkgl_assert(src_group_node_ptr          != nullptr);

                switch (dst_group_node_io_ptr->type)
                {
                    case OpenGL::NodeIOType::Buffer:
                    {
                        /* Not a texture - get out. */
                        continue;
                    }

                    case OpenGL::NodeIOType::Image:
                    {
                        new_input_dep.dst_access_mask     = dst_group_node_io_ptr->image_props.access;
                        new_input_dep.dst_pipeline_stages = dst_group_node_io_ptr->image_props.pipeline_stages;
                        new_input_dep.src_access_mask     = src_group_node_io_ptr->image_props.access;
                        new_input_dep.src_pipeline_stages = src_group_node_io_ptr->image_props.pipeline_stages;

                        continue;
                    }

                    case OpenGL::NodeIOType::Swapchain_Image:
                    {
                        new_input_dep.dst_access_mask     = dst_group_node_io_ptr->swapchain_image_props.access;
                        new_input_dep.dst_pipeline_stages = dst_group_node_io_ptr->swapchain_image_props.pipeline_stages;
                        new_input_dep.src_access_mask     = src_group_node_io_ptr->swapchain_image_props.access;
                        new_input_dep.src_pipeline_stages = src_group_node_io_ptr->swapchain_image_props.pipeline_stages;

                        break;
                    }

                    default:
                    {
                        vkgl_assert_fail();

                        continue;
                    }
                }

                /* Exclude access flags which are assumed by default for renderpasses */
                new_input_dep.dst_access_mask     &= ~(Anvil::AccessFlagBits::INPUT_ATTACHMENT_READ_BIT           |
                                                       Anvil::AccessFlagBits::COLOR_ATTACHMENT_READ_BIT           |
                                                       Anvil::AccessFlagBits::COLOR_ATTACHMENT_WRITE_BIT          |
                                                       Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_READ_BIT   |
                                                       Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
                new_input_dep.dst_pipeline_stages &= ~(Anvil::PipelineStageFlagBits::COLOR_ATTACHMENT_OUTPUT_BIT |
                                                       Anvil::PipelineStageFlagBits::EARLY_FRAGMENT_TESTS_BIT    |
                                                       Anvil::PipelineStageFlagBits::LATE_FRAGMENT_TESTS_BIT);

                if (new_input_dep.dst_access_mask != Anvil::AccessFlagBits::NONE)
                {
                    /* Cache the new dep *if* non-zero dst access flags exist . */
                    vkgl_assert(new_input_dep.dst_pipeline_stages != Anvil::PipelineStageFlagBits::NONE);

                    external_to_subpass_deps[0] |= new_input_dep;
                }
            }

            /* subpass->external deps */
            const auto outgoing = in_src_dst_group_node_connections_ptr->find(current_group_node_ptr.get());
            if (outgoing != in_src_dst_group_node_connections_ptr->end())
            {
                const auto& dst_group_node_data_items_vec = outgoing->second;

                for (const auto& current_connection_data : dst_group_node_data_items_vec)
                {
                    DependencyData new_dep;

                    new_dep.dst_access_mask     = current_connection_data.dst_access_flags;
                    new_dep.dst_pipeline_stages = current_connection_data.dst_pipeline_stages;
                    new_dep.src_access_mask     = current_connection_data.src_access_flags;
                    new_dep.src_pipeline_stages = current_connection_data.src_pipeline_stages;

                    /* Exclude bits assumed by default by VK */
                    new_dep.src_access_mask     &= ~(Anvil::AccessFlagBits::INPUT_ATTACHMENT_READ_BIT           |
                                                     Anvil::AccessFlagBits::COLOR_ATTACHMENT_READ_BIT           |
                                                     Anvil::AccessFlagBits::COLOR_ATTACHMENT_WRITE_BIT          |
                                                     Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_READ_BIT   |
                                                     Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
                    new_dep.src_pipeline_stages &= ~(Anvil::PipelineStageFlagBits::COLOR_ATTACHMENT_OUTPUT_BIT  |
                                                     Anvil::PipelineStageFlagBits::EARLY_FRAGMENT_TESTS_BIT     |
                                                     Anvil::PipelineStageFlagBits::LATE_FRAGMENT_TESTS_BIT);

                    if (new_dep.src_access_mask != Anvil::AccessFlagBits::NONE)
                    {
                        /* TODO: There is no way at the moment to determine which graph node the output is originating from. This
                         *       is a problem since we need to specify source subpass for the dependency.
                         *
                         * This will need some refurbishing to get to work. Marking as TODO for now.
                         */
                        vkgl_not_implemented();
                    }
                }
            }

            /* Add the deps to RP */
            for (const auto& current_ets_dep : external_to_subpass_deps)
            {
                rp_create_info_ptr->add_external_to_subpass_dependency(current_ets_dep.first, /* in_destination_subpass_id */
                                                                       current_ets_dep.second.src_pipeline_stages,
                                                                       current_ets_dep.second.dst_pipeline_stages,
                                                                       current_ets_dep.second.src_access_mask,
                                                                       current_ets_dep.second.dst_access_mask,
                                                                       Anvil::DependencyFlagBits::NONE);
            }

            for (const auto& current_ste_dep : subpass_to_external_deps)
            {
                rp_create_info_ptr->add_subpass_to_external_dependency(current_ste_dep.first, /* in_source_subpass_id */
                                                                       current_ste_dep.second.src_pipeline_stages,
                                                                       current_ste_dep.second.dst_pipeline_stages,
                                                                       current_ste_dep.second.src_access_mask,
                                                                       current_ste_dep.second.dst_access_mask,
                                                                       Anvil::DependencyFlagBits::NONE);
            }
        }

        /* 7) irrelevant as GL 3.2 does not support by-region dependencies */

        /* Create the renderpass and associate it with the group node. */
        current_group_node_ptr->renderpass_ptr = rp_manager_ptr->get_render_pass(std::move(rp_create_info_ptr));
        vkgl_assert(current_group_node_ptr->renderpass_ptr != nullptr);
    }
    result = true;
end:
    return result;
}

bool OpenGL::VKFrameGraph::coalesce_to_group_nodes(const std::vector<VKFrameGraphNodeUniquePtr>&                                                in_node_ptrs,
                                                   std::vector<GroupNodeUniquePtr>*                                                             out_group_nodes_ptr,
                                                   std::unordered_map<const GroupNode*, std::vector<GroupNodeToGroupNodeSquashedConnection > >* out_src_dst_group_node_connections_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto current_group_node_ptr = GroupNodeUniquePtr(nullptr,
                                                     std::default_delete<GroupNode>() );
    bool result                 = false;

    DrawPassBatch::Draw group_draw, current_draw;
    for (const auto& current_node_ptr : in_node_ptrs)
    {
        bool draw_described = false;
        const auto& describe_current_draw = [&]() -> const DrawPassBatch::Draw& {
            if (!draw_described) {
                describe_draw(current_node_ptr.get(), current_draw);
                draw_described = true;
            }
            return current_draw;
        };
        const auto                        current_node_info_ptr                       = current_node_ptr->get_info_ptr                 ();
        const bool                        current_node_requires_cpu_side_execution    = current_node_ptr->requires_cpu_side_execution  ();
        const bool                        current_node_requires_gpu_side_execution    = current_node_ptr->requires_gpu_side_execution  ();
        const bool                        current_node_requires_manual_wait_sem_sync  = current_node_ptr->requires_manual_wait_sem_sync();
        const auto                        current_node_rp_support_scope               = (current_node_requires_gpu_side_execution) ? current_node_ptr->get_renderpass_support_scope()
                                                                                                                                   : OpenGL::RenderpassSupportScope::Not_Supported;
        const bool                        current_node_supports_1st_level_cmd_buffers = (current_node_requires_gpu_side_execution) ? current_node_ptr->supports_primary_command_buffers()
                                                                                                                                   : false;
        const bool                        current_node_supports_2nd_level_cmd_buffers = (current_node_requires_gpu_side_execution) ? current_node_ptr->supports_secondary_command_buffers()
                                                                                                                                   : false;
        const Anvil::QueueFamilyFlagBits* current_node_accepted_queue_fams_ptr        = nullptr;
        uint32_t                          current_node_n_accepted_queue_fams          = 0;
        bool                              current_node_supports_compute_queues        = false;
        bool                              current_node_supports_dma_queues            = false;
        bool                              current_node_supports_universal_queues      = false;

        if (current_node_requires_gpu_side_execution)
        {
            current_node_ptr->get_supported_queue_families(&current_node_n_accepted_queue_fams,
                                                           &current_node_accepted_queue_fams_ptr);

            /* Sanity checks */
            vkgl_assert(current_node_supports_1st_level_cmd_buffers || current_node_supports_2nd_level_cmd_buffers);
            vkgl_assert(current_node_n_accepted_queue_fams          != 0);
            vkgl_assert(current_node_accepted_queue_fams_ptr        != nullptr);
        }

        for (uint32_t n_queue_fam = 0;
                      n_queue_fam < current_node_n_accepted_queue_fams;
                    ++n_queue_fam)
        {
            switch (current_node_accepted_queue_fams_ptr[n_queue_fam])
            {
                case Anvil::QueueFamilyFlagBits::COMPUTE_BIT:  current_node_supports_compute_queues   = true; break;
                case Anvil::QueueFamilyFlagBits::DMA_BIT:      current_node_supports_dma_queues       = true; break;
                case Anvil::QueueFamilyFlagBits::GRAPHICS_BIT: current_node_supports_universal_queues = true; break;

                default:
                {
                    vkgl_assert_fail();
                }
            }
        }

        if (current_node_requires_manual_wait_sem_sync)
        {
            /* Manual wait sem sync requirements implies the node needs to be contained within a dedicated group node.
             *
             * This is due to VK requirement where any semaphores we use for a wait op must have already been signalled OR
             * have a pending signal op. This can only be achieved by submitting a signalling cmd buffer prior to letting
             * the node perform its operation
             */
            if (current_group_node_ptr != nullptr)
            {
                out_group_nodes_ptr->push_back(std::move(current_group_node_ptr) );

                current_group_node_ptr = GroupNodeUniquePtr(nullptr,
                                                            std::default_delete<GroupNode>() );
            }

            current_group_node_ptr.reset(new GroupNode(Anvil::QueueFamilyType::UNDEFINED,
                                                       false /* in_uses_renderpass */) );
            vkgl_assert(current_group_node_ptr != nullptr);

            vkgl_assert( current_node_requires_cpu_side_execution);
            vkgl_assert(!current_node_requires_gpu_side_execution);

            for (const auto& current_input : current_node_info_ptr->inputs)
            {
                current_group_node_ptr->input_ptrs.push_back(
                    OpenGL::NodeIOUniquePtr(new OpenGL::NodeIO(current_input),
                                            std::default_delete<OpenGL::NodeIO>() )
                );
            }

            for (const auto& current_output : current_node_info_ptr->outputs)
            {
                current_group_node_ptr->output_ptrs.push_back(
                    OpenGL::NodeIOUniquePtr(new OpenGL::NodeIO(current_output),
                                            std::default_delete<OpenGL::NodeIO>() )
                );
            }

            current_group_node_ptr->graph_node_ptrs.push_back(current_node_ptr.get() );

            out_group_nodes_ptr->push_back(std::move(current_group_node_ptr) );

            current_group_node_ptr = GroupNodeUniquePtr(nullptr,
                                                        std::default_delete<GroupNode>());

            continue;
        }
        else
        {
            /* TODO. Requires fence-based resource-level synchronization. */
            vkgl_assert(!current_node_requires_cpu_side_execution);
        }

        /* If no group node is currently being processed, spawn one. */
        if (current_group_node_ptr == nullptr)
        {
            current_group_node_ptr = GroupNodeUniquePtr(nullptr,
                                                        std::default_delete<GroupNode>());

            current_group_node_ptr.reset(new GroupNode() );

            vkgl_assert(current_group_node_ptr != nullptr);
        }

        // One graphics queue preserves ordering across flushes and texture uploads.
        // Image ownership release barriers are not implemented for other queue families.
        const Anvil::QueueFamilyType required_queue_family_type = current_node_requires_gpu_side_execution
            ? Anvil::QueueFamilyType::UNIVERSAL : Anvil::QueueFamilyType::UNDEFINED;

        vkgl_assert(( current_node_requires_gpu_side_execution && required_queue_family_type != Anvil::QueueFamilyType::UNDEFINED) ||
                    (!current_node_requires_gpu_side_execution && required_queue_family_type == Anvil::QueueFamilyType::UNDEFINED) );

        if (current_group_node_ptr->graph_node_ptrs.empty())
        {
            current_group_node_ptr->queue_family = required_queue_family_type;
            current_group_node_ptr->uses_renderpass = (current_node_rp_support_scope == RenderpassSupportScope::Required);
        }
        else
        {
            const bool queue_fam_mismatch = (current_group_node_ptr->queue_family != required_queue_family_type);

            /* We also need to move to a new node IF node (N-1) uses renderpasses AND node (N) cannot support them.
             * Or the other way around, ie. node (N-1) cannot support renderpasses and node (N) requires them. */
            const bool rp_support_mismatch = (( current_group_node_ptr->uses_renderpass && (current_node_rp_support_scope == RenderpassSupportScope::Not_Supported)) ||
                                              (!current_group_node_ptr->uses_renderpass && (current_node_rp_support_scope != RenderpassSupportScope::Not_Supported) ));

            vkgl_assert(current_node_rp_support_scope == RenderpassSupportScope::Not_Supported || //< rp_support_mismatch logic above breaks if new enums are introduced
                        current_node_rp_support_scope == RenderpassSupportScope::Required      ||
                        current_node_rp_support_scope == RenderpassSupportScope::Supported);

            /* Move to a new group node if necessary */
            const bool share_subpass = current_group_node_ptr->uses_single_subpass &&
                DrawPassBatch::compatible(group_draw, describe_current_draw());
            const auto need_new_group_node = queue_fam_mismatch || rp_support_mismatch ||
                (current_group_node_ptr->uses_renderpass && !share_subpass);

            if (need_new_group_node)
            {
                /* Push out currently processed node and spawn a new one. */
                const bool uses_renderpass = (current_node_rp_support_scope == RenderpassSupportScope::Required); //< stay away from RPs unless necessary.

                out_group_nodes_ptr->push_back(std::move(current_group_node_ptr) );

                current_group_node_ptr = GroupNodeUniquePtr(new GroupNode(required_queue_family_type,
                                                                          uses_renderpass),
                                                            std::default_delete<GroupNode>());

                vkgl_assert(current_group_node_ptr != nullptr);
            }
        }

        /* This group node can accomodate the new input node. Put it in and merge input node's IOs.. */
        if (current_group_node_ptr->graph_node_ptrs.empty()) {
            current_group_node_ptr->uses_single_subpass = current_group_node_ptr->uses_renderpass &&
                DrawPassBatch::valid(describe_current_draw());
            if (current_group_node_ptr->uses_single_subpass)
                std::swap(group_draw, current_draw);
        }
        current_group_node_ptr->graph_node_ptrs.push_back(current_node_ptr.get() );

        for (const auto& current_input : current_node_info_ptr->inputs)
        {
            current_group_node_ptr->add_io(current_input,
                                           true /* is_input */);
        }

        for (const auto& current_output : current_node_info_ptr->outputs)
        {
            current_group_node_ptr->add_io(current_output,
                                           false /* is_input */);
        }
    }

    // A flush/finish may end in GPU work without a presentation node to close
    // the group. Submit that final group too.
    if (current_group_node_ptr)
        out_group_nodes_ptr->push_back(std::move(current_group_node_ptr));

    /* Now wire up the group nodes, based on IO information exposed by input nodes ..
     *
     * Let's start from node output<->node input connections. These are per-VK output->input object associations which are going to be
     * used as a basis for forming buffer / image barriers
     */
    {
        struct OutputData
        {
            const OpenGL::NodeIO* group_node_output_ptr;
            GroupNode*            group_node_ptr;

            OutputData()
                :group_node_output_ptr(nullptr),
                 group_node_ptr       (nullptr)
            {
                /* Stub */
            }

            OutputData(GroupNode*            in_group_node_ptr,
                       const OpenGL::NodeIO* in_group_node_output_ptr)
                :group_node_output_ptr(in_group_node_output_ptr),
                 group_node_ptr       (in_group_node_ptr)
            {
                /* Stub */
            }
        };

        OutputData                                  last_swapchain_output_data;
        std::unordered_map<const void*, OutputData> object_ptr_to_last_output_data_map;

        for (uint32_t n_current_group_node = 0;
                      n_current_group_node < static_cast<uint32_t>(out_group_nodes_ptr->size() );
                    ++n_current_group_node)
        {
            auto& current_group_node_ptr = out_group_nodes_ptr->at(n_current_group_node);

            /* Only parse inputs if at least one output has already been processed */
            if (last_swapchain_output_data.group_node_ptr != nullptr ||
                object_ptr_to_last_output_data_map.size() != 0)
            {
                uint32_t n_dst_group_node_input = 0;

                for (const auto& current_group_node_input_ptr : current_group_node_ptr->input_ptrs)
                {
                    switch (current_group_node_input_ptr->type)
                    {
                        case OpenGL::NodeIOType::Buffer:
                        {
                            auto object_ptr_map_iterator = object_ptr_to_last_output_data_map.find(current_group_node_input_ptr->buffer_reference_ptr->get_payload().buffer_ptr);

                            if (object_ptr_map_iterator                        != object_ptr_to_last_output_data_map.end() &&
                                object_ptr_map_iterator->second.group_node_ptr != current_group_node_ptr.get            () )
                            {
                                /* Object reuse - add a connection */
                                auto dst_group_node_ptr    = current_group_node_ptr.get();
                                auto src_group_node_ptr    = object_ptr_map_iterator->second.group_node_ptr;
                                auto src_group_node_io_ptr = object_ptr_map_iterator->second.group_node_output_ptr;
                                auto new_connection_ptr    = GroupNodeConnectionInfoUniquePtr(nullptr,
                                                                                              std::default_delete<GroupNodeConnectionInfo>() );

                                {
                                    auto new_connection_ptr    = GroupNodeConnectionInfoUniquePtr(nullptr,
                                                                                                  std::default_delete<GroupNodeConnectionInfo>() );

                                    new_connection_ptr.reset(
                                        new GroupNodeConnectionInfo(src_group_node_ptr,
                                                                    src_group_node_io_ptr,
                                                                    n_current_group_node,
                                                                    n_dst_group_node_input)
                                    );

                                    dst_group_node_ptr->incoming_group_node_connections_ptr.push_back(std::move(new_connection_ptr) );
                                }

                                /* Also cache the general src->dst node connection. */
                                {
                                    auto& connections = (*out_src_dst_group_node_connections_ptr)[src_group_node_ptr];
                                    auto conn_iterator = connections.end();
                                    if (!connections.empty() && connections.back().dst_node_ptr == dst_group_node_ptr)
                                        conn_iterator = connections.end() - 1;

                                    if (conn_iterator == (*out_src_dst_group_node_connections_ptr)[src_group_node_ptr].end() )
                                    {
                                        (*out_src_dst_group_node_connections_ptr)[src_group_node_ptr].push_back(
                                            GroupNodeToGroupNodeSquashedConnection(current_group_node_input_ptr->buffer_props.pipeline_stages,
                                                                                   current_group_node_input_ptr->buffer_props.access,
                                                                                   dst_group_node_ptr,
                                                                                   src_group_node_io_ptr->buffer_props.pipeline_stages,
                                                                                   src_group_node_io_ptr->buffer_props.access)
                                        );
                                    }
                                    else
                                    {
                                        conn_iterator->dst_pipeline_stages |= current_group_node_input_ptr->buffer_props.pipeline_stages;
                                    }
                                }
                            }

                            break;
                        }

                        case OpenGL::NodeIOType::Image:
                        {
                            auto object_ptr_map_iterator = object_ptr_to_last_output_data_map.find(current_group_node_input_ptr->image_reference_ptr->get_payload().image_ptr);

                            if (object_ptr_map_iterator                        != object_ptr_to_last_output_data_map.end() &&
                                object_ptr_map_iterator->second.group_node_ptr != current_group_node_ptr.get            () )
                            {
                                /* Object reuse - add a connection */
                                auto dst_group_node_ptr    = current_group_node_ptr.get();
                                auto src_group_node_ptr    = object_ptr_map_iterator->second.group_node_ptr;
                                auto src_group_node_io_ptr = object_ptr_map_iterator->second.group_node_output_ptr;
                                auto new_connection_ptr    = GroupNodeConnectionInfoUniquePtr(nullptr,
                                                                                              std::default_delete<GroupNodeConnectionInfo>() );

                                {
                                    auto new_connection_ptr    = GroupNodeConnectionInfoUniquePtr(nullptr,
                                                                                                  std::default_delete<GroupNodeConnectionInfo>() );

                                    new_connection_ptr.reset(
                                        new GroupNodeConnectionInfo(src_group_node_ptr,
                                                                    src_group_node_io_ptr,
                                                                    n_current_group_node,
                                                                    n_dst_group_node_input)
                                    );

                                    dst_group_node_ptr->incoming_group_node_connections_ptr.push_back(std::move(new_connection_ptr) );
                                }

                                /* Also cache the general src->dst node connection. */
                                {
                                    auto& connections = (*out_src_dst_group_node_connections_ptr)[src_group_node_ptr];
                                    auto conn_iterator = connections.end();
                                    if (!connections.empty() && connections.back().dst_node_ptr == dst_group_node_ptr)
                                        conn_iterator = connections.end() - 1;

                                    if (conn_iterator == (*out_src_dst_group_node_connections_ptr)[src_group_node_ptr].end() )
                                    {
                                        (*out_src_dst_group_node_connections_ptr)[src_group_node_ptr].push_back(
                                            GroupNodeToGroupNodeSquashedConnection(current_group_node_input_ptr->image_props.pipeline_stages,
                                                                                   current_group_node_input_ptr->image_props.access,
                                                                                   dst_group_node_ptr,
                                                                                   src_group_node_io_ptr->image_props.pipeline_stages,
                                                                                   src_group_node_io_ptr->image_props.access)
                                        );
                                    }
                                    else
                                    {
                                        conn_iterator->dst_pipeline_stages |= current_group_node_input_ptr->image_props.pipeline_stages;
                                    }
                                }
                            }

                            break;
                        }

                        case OpenGL::NodeIOType::Swapchain_Image:
                        {
                            if (last_swapchain_output_data.group_node_ptr != nullptr                      &&
                                last_swapchain_output_data.group_node_ptr != current_group_node_ptr.get() )
                            {
                                /* Object reuse - add a connection */
                                auto dst_group_node_ptr    = current_group_node_ptr.get();
                                auto dst_group_node_io_ptr = dst_group_node_ptr->input_ptrs.at(n_dst_group_node_input).get();
                                auto src_group_node_ptr    = last_swapchain_output_data.group_node_ptr;
                                auto src_group_node_io_ptr = last_swapchain_output_data.group_node_output_ptr;

                                {
                                    auto new_connection_ptr    = GroupNodeConnectionInfoUniquePtr(nullptr,
                                                                                                  std::default_delete<GroupNodeConnectionInfo>() );

                                    new_connection_ptr.reset(
                                        new GroupNodeConnectionInfo(src_group_node_ptr,
                                                                    src_group_node_io_ptr,
                                                                    n_current_group_node,
                                                                    n_dst_group_node_input)
                                    );

                                    dst_group_node_ptr->incoming_group_node_connections_ptr.push_back(std::move(new_connection_ptr) );
                                }

                                /* Also cache the general src->dst node connection. */
                                {
                                    auto& connections = (*out_src_dst_group_node_connections_ptr)[src_group_node_ptr];
                                    auto conn_iterator = connections.end();
                                    if (!connections.empty() && connections.back().dst_node_ptr == dst_group_node_ptr)
                                        conn_iterator = connections.end() - 1;

                                    if (conn_iterator == (*out_src_dst_group_node_connections_ptr)[src_group_node_ptr].end() )
                                    {
                                        (*out_src_dst_group_node_connections_ptr)[src_group_node_ptr].push_back(
                                            GroupNodeToGroupNodeSquashedConnection(dst_group_node_io_ptr->swapchain_image_props.pipeline_stages,
                                                                                   dst_group_node_io_ptr->swapchain_image_props.access,
                                                                                   dst_group_node_ptr,
                                                                                   src_group_node_io_ptr->swapchain_image_props.pipeline_stages,
                                                                                   src_group_node_io_ptr->swapchain_image_props.access)
                                        );
                                    }
                                    else
                                    {
                                        conn_iterator->dst_pipeline_stages |= dst_group_node_io_ptr->swapchain_image_props.pipeline_stages;
                                    }
                                }
                            }

                            break;
                        }

                        default:
                        {
                            vkgl_assert_fail();
                        }
                    }

                    ++n_dst_group_node_input;
                }
            }

            /* Move on to outputs */
            for (const auto& current_group_node_output_ptr : current_group_node_ptr->output_ptrs)
            {
                switch (current_group_node_output_ptr->type)
                {
                    case OpenGL::NodeIOType::Buffer:
                    {
                        /* Update the map */
                        #ifdef _DEBUG
                        {
                            auto map_iterator = object_ptr_to_last_output_data_map.find(current_group_node_output_ptr->buffer_reference_ptr->get_payload().buffer_ptr);

                            if (map_iterator != object_ptr_to_last_output_data_map.end() )
                            {
                                /* Sanity check: Only one output pointing to a specific buffer instance should be assigned per node */
                                vkgl_assert(map_iterator->second.group_node_ptr != current_group_node_ptr.get() );
                            }
                        }
                        #endif

                        object_ptr_to_last_output_data_map[current_group_node_output_ptr->buffer_reference_ptr->get_payload().buffer_ptr] = OutputData(current_group_node_ptr.get       (),
                                                                                                                                                       current_group_node_output_ptr.get() );

                        break;
                    }

                    case OpenGL::NodeIOType::Image:
                    {
                        /* Update the map */
                        #ifdef _DEBUG
                        {
                            auto map_iterator = object_ptr_to_last_output_data_map.find(current_group_node_output_ptr->image_reference_ptr->get_payload().image_ptr);

                            if (map_iterator != object_ptr_to_last_output_data_map.end() )
                            {
                                /* Sanity check: Only one output pointing to a specific image instance should be assigned per node */
                                vkgl_assert(map_iterator->second.group_node_ptr != current_group_node_ptr.get() );
                            }
                        }
                        #endif

                        object_ptr_to_last_output_data_map[current_group_node_output_ptr->image_reference_ptr->get_payload().image_ptr] = OutputData(current_group_node_ptr.get       (),
                                                                                                                                                       current_group_node_output_ptr.get() );

                        break;
                    }

                    case OpenGL::NodeIOType::Swapchain_Image:
                    {
                        /* Update the user data object */
                        #ifdef _DEBUG
                        {
                            /* Sanity check: Only one swapchain image output should be assigned per node */
                            vkgl_assert(last_swapchain_output_data.group_node_ptr != current_group_node_ptr.get() );
                        }

                        #endif

                        last_swapchain_output_data = OutputData(current_group_node_ptr.get        (),
                                                                current_group_node_output_ptr.get() );

                        break;
                    }

                    default:
                    {
                        vkgl_assert_fail();
                    }
                }
            }
        }
    }

    /* Determine intra-graph node connections */
    for (uint32_t n_current_group_node = 0;
                  n_current_group_node < out_group_nodes_ptr->size();
                ++n_current_group_node)
    {
        auto           current_group_node_raw_ptr = out_group_nodes_ptr->at(n_current_group_node).get();
        const uint32_t n_graph_nodes              = static_cast<uint32_t>(current_group_node_raw_ptr->graph_node_ptrs.size() );

        // Attachment reads and writes are ordered by rasterization within subpass zero.
        // Other resources in a merged draw group are read-only and synchronized before the pass.
        if (current_group_node_raw_ptr->uses_single_subpass) continue;

        typedef struct OutputData
        {
            uint32_t n_node;
            uint32_t n_output;

            OutputData()
                :n_node  (UINT32_MAX),
                 n_output(UINT32_MAX)
            {
                /* Stub */
            }

            OutputData(const uint32_t& in_n_node,
                       const uint32_t& in_n_output)
                :n_node  (in_n_node),
                 n_output(in_n_output)
            {
                /* Stub */
            }
        } OutputData;

        std::unordered_map<void*, OutputData> last_buffer_output_data_map;
        std::unordered_map<void*, OutputData> last_image_output_data_map;
        OutputData                            last_swapchain_image_output_data = {UINT32_MAX, UINT32_MAX};

        for (uint32_t n_current_graph_node = 0;
                      n_current_graph_node < n_graph_nodes;
                    ++n_current_graph_node)
        {
            const auto& current_graph_node_info_ptr = current_group_node_raw_ptr->graph_node_ptrs.at(n_current_graph_node)->get_info_ptr();
            const auto  n_inputs                    = static_cast<uint32_t>(current_graph_node_info_ptr->inputs.size () );
            const auto  n_outputs                   = static_cast<uint32_t>(current_graph_node_info_ptr->outputs.size() );

            /* Move through inputs first */
            for (uint32_t n_input = 0;
                          n_input < n_inputs;
                        ++n_input)
            {
                const auto& current_input = current_graph_node_info_ptr->inputs.at(n_input);

                switch (current_input.type)
                {
                    case OpenGL::NodeIOType::Buffer:
                    {
                        auto last_buffer_output_iterator = last_buffer_output_data_map.find(current_input.buffer_reference_ptr->get_payload().buffer_ptr);

                        if (last_buffer_output_iterator == last_buffer_output_data_map.end() )
                        {
                            /* This input is fed with data using group node-level connection */
                            break;
                        }

                        current_group_node_raw_ptr->intra_graph_node_connections.push_back(
                            IntraGraphNodeConnectionInfo(last_buffer_output_iterator->second.n_node,
                                                         last_buffer_output_iterator->second.n_output,
                                                         n_current_graph_node,
                                                         n_input)
                        );

                        continue;
                    }

                    case OpenGL::NodeIOType::Image:
                    {
                        auto last_image_output_iterator = last_image_output_data_map.find(current_input.image_reference_ptr->get_payload().image_ptr);

                        if (last_image_output_iterator == last_image_output_data_map.end() )
                        {
                            /* This input is fed with data using group node-level connection */
                            break;
                        }

                        current_group_node_raw_ptr->intra_graph_node_connections.push_back(
                            IntraGraphNodeConnectionInfo(last_image_output_iterator->second.n_node,
                                                         last_image_output_iterator->second.n_output,
                                                         n_current_graph_node,
                                                         n_input)
                        );

                        continue;
                    }

                    case OpenGL::NodeIOType::Swapchain_Image:
                    {
                        if (last_swapchain_image_output_data.n_node == UINT32_MAX)
                        {
                            /* This input is fed with data using group node-level connection */
                            break;
                        }

                        current_group_node_raw_ptr->intra_graph_node_connections.push_back(
                            IntraGraphNodeConnectionInfo(last_swapchain_image_output_data.n_node,
                                                         last_swapchain_image_output_data.n_output,
                                                         n_current_graph_node,
                                                         n_input)
                        );

                        break;
                    }

                    default:
                    {
                        vkgl_assert_fail();

                        goto end;
                    }
                }
            }

            /* Now for the outputs. */
            for (uint32_t n_output = 0;
                          n_output < n_outputs;
                        ++n_output)
            {
                const auto& current_output = current_graph_node_info_ptr->outputs.at(n_output);

                switch (current_output.type)
                {
                    case OpenGL::NodeIOType::Buffer:
                    {
                        last_buffer_output_data_map[current_output.buffer_reference_ptr->get_payload().buffer_ptr] = OutputData(n_current_graph_node,
                                                                                                                                n_output);

                        continue;
                    }

                    case OpenGL::NodeIOType::Image:
                    {
                        last_image_output_data_map[current_output.image_reference_ptr->get_payload().image_ptr] = OutputData(n_current_graph_node,
                                                                                                                                n_output);

                        continue;
                    }

                    case OpenGL::NodeIOType::Swapchain_Image:
                    {
                        last_swapchain_image_output_data.n_node   = n_current_graph_node;
                        last_swapchain_image_output_data.n_output = n_output;

                        break;
                    }

                    default:
                    {
                        vkgl_assert_fail();

                        goto end;
                    }
                }
            }
        }
    }

    /* Framebuffer dimensions must fit every attachment view, including read-only attachments. */
    for (auto& current_group_node_ptr : *out_group_nodes_ptr)
    {
        if (!current_group_node_ptr->uses_renderpass)
        {
            continue;
        }

        current_group_node_ptr->framebuffer_n_layers = 0;
        current_group_node_ptr->framebuffer_size[0]  = 0;
        current_group_node_ptr->framebuffer_size[1]  = 0;

        auto include_attachment = [&](const NodeIOUniquePtr& current_output_ptr) {
            switch (current_output_ptr->type)
            {
                case OpenGL::NodeIOType::Buffer:
                {
                    /* Irrelevant */
                    return;
                }

                case OpenGL::NodeIOType::Image:
                {
                    auto image_ptr = current_output_ptr->image_reference_ptr->get_payload().image_ptr;
                    const auto layout = current_output_ptr->image_props.image_layout;
                    if (layout != Anvil::ImageLayout::COLOR_ATTACHMENT_OPTIMAL &&
                        layout != Anvil::ImageLayout::DEPTH_STENCIL_ATTACHMENT_OPTIMAL &&
                        layout != Anvil::ImageLayout::DEPTH_STENCIL_READ_ONLY_OPTIMAL) return;
                    const auto level = current_output_ptr->image_props.subresource_range.base_mip_level;
                    const auto width = std::max(1u, image_ptr->get_create_info_ptr()->get_base_mip_width() >> level);
                    const auto height = std::max(1u, image_ptr->get_create_info_ptr()->get_base_mip_height() >> level);
                    auto& size = current_group_node_ptr->framebuffer_size;
                    size[0] = size[0] == 0 ? width : std::min(size[0], width);
                    size[1] = size[1] == 0 ? height : std::min(size[1], height);
                    current_group_node_ptr->framebuffer_n_layers = 1;
                    return;
                }

                case OpenGL::NodeIOType::Swapchain_Image:
                {
                    auto swapchain_ptr = m_acquired_swapchain_reference_ptr->get_payload().swapchain_ptr;

                    current_group_node_ptr->framebuffer_size[0]  = std::max(current_group_node_ptr->framebuffer_size[0],  swapchain_ptr->get_width () );
                    current_group_node_ptr->framebuffer_size[1]  = std::max(current_group_node_ptr->framebuffer_size[1],  swapchain_ptr->get_height() );
                    current_group_node_ptr->framebuffer_n_layers = std::max(current_group_node_ptr->framebuffer_n_layers, 1u);

                    break;
                }

                default:
                {
                    vkgl_assert_fail();
                }
            }
        };
        for (const auto& io : current_group_node_ptr->input_ptrs) include_attachment(io);
        for (const auto& io : current_group_node_ptr->output_ptrs) include_attachment(io);
    }

    result = true;
end:
    return result;
}

OpenGL::VKFrameGraphUniquePtr OpenGL::VKFrameGraph::create(const OpenGL::IContextObjectManagers* in_frontend_ptr,
                                                           const OpenGL::IBackend*               in_backend_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    OpenGL::VKFrameGraphUniquePtr result_ptr(nullptr,
                                             [](OpenGL::VKFrameGraph* in_ptr){ delete in_ptr; });

    result_ptr.reset(
        new OpenGL::VKFrameGraph(in_frontend_ptr,
                                 in_backend_ptr)
    );

    vkgl_assert(result_ptr != nullptr);
    if (result_ptr != nullptr)
    {
        if (!result_ptr->init() )
        {
            result_ptr.reset();
        }
    }

    return result_ptr;
}

bool OpenGL::VKFrameGraph::do_group_nodes_encapsulate_swapchain_acquire_present_command_stream(const std::vector<GroupNodeUniquePtr>& in_group_nodes_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    bool     is_acquire_node_first = false;
    bool     is_present_node_last  = false;
    uint32_t n_acquire_nodes       = 0;
    uint32_t n_present_nodes       = 0;

    for (const auto& current_group_node_ptr : in_group_nodes_ptr)
    {
        for (const auto& current_graph_node_ptr : current_group_node_ptr->graph_node_ptrs)
        {
            switch (current_graph_node_ptr->get_type() )
            {
                case OpenGL::FrameGraphNodeType::Acquire_Swapchain_Image:
                {
                    if (n_acquire_nodes == 0)
                    {
                        is_acquire_node_first = (n_present_nodes == 0);
                    }

                    ++n_acquire_nodes;
                    is_present_node_last = false;

                    break;
                }

                case OpenGL::FrameGraphNodeType::Present_Swapchain_Image:
                {
                    is_present_node_last  = true;
                    ++n_present_nodes;

                    break;
                }

                default:
                {
                    /* Don't care */
                }
            }
        }
    }

    return (is_acquire_node_first                &&
            is_present_node_last                 &&
            (n_acquire_nodes == n_present_nodes) );
}

void OpenGL::VKFrameGraph::execute(const bool&  in_block_until_finished,
                                   VKGL::Fence* in_opt_fence_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* NOTE: This function must NEVER be called from app's rendering thread. */
    std::lock_guard<std::mutex> execute_lock(m_execute_mutex);

    std::vector<CommandBufferSubmissionUniquePtr>                                              command_buffer_submissions;
    auto                                                                                       device_ptr                 = m_backend_ptr->get_device_ptr();
    std::unordered_map<const GroupNode*, std::vector<GroupNodeToGroupNodeSquashedConnection> > group_node_connections;
    std::vector<GroupNodeUniquePtr>                                                            group_node_ptrs;
    decltype(m_node_ptrs)                                                                      node_ptrs;
    std::vector<Anvil::SemaphoreUniquePtr>                                                     sem_ptrs;
    Anvil::FenceUniquePtr                                                                      wait_fence_ptr;
    using Clock = std::chrono::steady_clock;
    const auto start_time = Clock::now();
    auto prepass_time = start_time, graph_time = start_time, record_time = start_time, retire_time = start_time;
    m_profile_submit_count = 0;
    m_profile_pool_count = 0;
    m_profile_descriptor_group_count = 0;

    /* Go through active submissions and check if any of the already scheduled ones have already finished executing GPU-side.
     *
     * If so, go ahead and release all related nodes (along with the fence).
     */
    {
        // glFinish must also drain work submitted by an earlier glFlush/swap.
        for (uint32_t n_submission = 0;
                      n_submission < static_cast<uint32_t>(m_active_submissions.size() );
                    )
        {
            auto& current_submission = m_active_submissions.at(n_submission);

            if (in_block_until_finished) {
                const auto wait_result = wait_for_graph_fence(device_ptr->get_device_vk(),
                    current_submission.fence_ptr->get_fence_ptr());
                vkgl_assert(wait_result == VK_SUCCESS);
            }

            if (current_submission.fence_ptr->is_set() )
            {
                if (current_submission.fence2_ptr != nullptr)
                {
                    current_submission.fence2_ptr->signal();
                    current_submission.fence2_ptr = nullptr;
                }

                m_completed_submissions.push_back(std::move(current_submission));
                m_active_submissions.erase(m_active_submissions.begin() + n_submission);
            }
            else
            {
                ++n_submission;
            }
        }
    }
    reclaim_completed(in_block_until_finished || m_completed_submissions.size() > 2 ? SIZE_MAX : 8);

    retire_time = Clock::now();
    for (auto it = m_buffer_data.begin(); it != m_buffer_data.end();)
        if (it->second.owner.expired()) it = m_buffer_data.erase(it); else ++it;
    /* Cache node data, so that apps can continue rendering subsequent frames while we do the GL->VK conversion */
    {
        std::lock_guard<std::mutex> node_lock(m_general_mutex);

        if (m_node_ptrs.size() == 0)
        {
            goto end;
        }

        node_ptrs = std::move(m_node_ptrs);
    }

    // Graph executions are serialized to preserve GL command order and resource state.

    /* 0. If NO swapchain is acquired at any point in the graph and any of the scheduled nodes claims it needs one, prepend
     *    the node with acquire node.
     *
     *    NOTE: Present operations are explicit in (W)GL but there is no equivalent of frame acquisition in GL, which is why
     *          we need this step.
     **/
    if (!inject_swapchain_acquire_nodes(node_ptrs) )
    {
        vkgl_assert_fail();

        goto end;
    }

    /* 1. Execute CPU prepasses for nodes which require doing so. */
    if (!execute_cpu_prepass(node_ptrs) )
    {
        vkgl_assert_fail();

        goto end;
    }
    prepass_time = Clock::now();
    /* 2. Determine which nodes can be squashed into a single command buffer.
     *
     *    First input occurence for each unique buffer range / image subresource should be exposed as an input of the group node.
     *    Last output occurence for each unique buffer range / image subresource should be exposed as an output of the group node.
     *
     *    Then, convert the "sequential" input call representation into a DAG where each node is a group node obtained in step 2.
     **/
    if (!coalesce_to_group_nodes(node_ptrs,
                                &group_node_ptrs,
                                &group_node_connections) )
    {
        vkgl_assert_fail();

        goto end;
    }
    /* 3. Determine what barriers should be injected & when. */
    if (!bake_barriers(group_node_ptrs) )
    {
        vkgl_assert_fail();

        goto end;
    }
    /* 4. Bake renderpasses for any group nodes that need them. */
    if (!bake_renderpasses(group_node_ptrs,
                          &group_node_connections) )
    {
        vkgl_assert_fail();

        goto end;
    }
    /* 5. Ditto for framebuffers. */
    if (!bake_framebuffers(group_node_ptrs) )
    {
        vkgl_assert_fail();

        goto end;
    }
    graph_time = Clock::now();
    /* 6. Record command buffers for group nodes. */
    if (!record_command_buffers(group_node_ptrs,
                                group_node_connections,
                               &command_buffer_submissions,
                                sem_ptrs) )
    {
        vkgl_assert_fail();

        goto end;
    }
    record_time = Clock::now();
    m_backend_ptr->get_gfx_pipeline_manager_ptr()->checkpoint_cache();
    /* 7. Schedule command buffer submissions. */
    {
        auto fence_create_info_ptr = Anvil::FenceCreateInfo::create(device_ptr,
                                                                    false); /* in_create_signalled */

        wait_fence_ptr = Anvil::Fence::create(std::move(fence_create_info_ptr) );
        vkgl_assert(wait_fence_ptr != nullptr);
    }

    if (!submit_command_buffers(command_buffer_submissions,
                                wait_fence_ptr.get(),
                                sem_ptrs) )
    {
        vkgl_assert_fail();

        goto end;
    }
    if ((++m_profile_execution_count % 120) == 1 ||
        std::chrono::duration<double, std::milli>(Clock::now() - start_time).count() >= 100) {
        const auto ms = [](Clock::time_point a, Clock::time_point b) {
            return std::chrono::duration<double, std::milli>(b - a).count();
        };
        size_t draws = 0, passes = 0;
        for (const auto& group : group_node_ptrs) {
            passes += group->uses_renderpass;
            for (const auto node : group->graph_node_ptrs) draws += node->get_type() == FrameGraphNodeType::Draw;
        }
        fprintf(stderr, "[VKGL perf] nodes=%zu groups=%zu submits=%u semaphores=%zu descriptor_pools=%u descriptor_groups=%u retire_ms=%.2f prepass_ms=%.2f graph_ms=%.2f record_ms=%.2f submit_ms=%.2f draws=%zu passes=%zu completed=%zu\n",
            node_ptrs.size(), group_node_ptrs.size(), m_profile_submit_count, sem_ptrs.size(), m_profile_pool_count, m_profile_descriptor_group_count,
            ms(start_time, retire_time), ms(retire_time, prepass_time), ms(prepass_time, graph_time), ms(graph_time, record_time), ms(record_time, Clock::now()), draws, passes, m_completed_submissions.size());
    }
    // Acquisition may belong to an earlier flush, or outlive this execution if
    // the app has not swapped yet. Release it with the submission that presents
    // the image, after its GPU work completes.
    if (m_acquired_swapchain_reference_ptr)
    {
        for (auto& node : node_ptrs)
        {
            if (node && node->get_type() == FrameGraphNodeType::Acquire_Swapchain_Image)
                m_acquired_swapchain_node_ptr = std::move(node);
        }
    }
    else if (m_acquired_swapchain_node_ptr)
    {
        node_ptrs.push_back(std::move(m_acquired_swapchain_node_ptr));
    }

    /* 8. If this was requested, wait for the GPU-side operations to finish before leaving. */
    if (in_block_until_finished)
    {
        VkResult result_vk = wait_for_graph_fence(device_ptr->get_device_vk(), wait_fence_ptr->get_fence_ptr());

        vkgl_assert(result_vk == VK_SUCCESS);

        if (in_opt_fence_ptr) in_opt_fence_ptr->signal();
    }
    else
    {
        /* Cache group nodes along with the fence(s), so that - next execution happens - we can check if the nodes,
         * along with all relevant VK objects and references, can be safely released.
         */
        m_active_submissions.push_back(
            ActiveSubmission(std::move(wait_fence_ptr),
                             group_node_ptrs,
                             node_ptrs,
                             command_buffer_submissions,
                             sem_ptrs,
                             in_opt_fence_ptr)
        );
    }

end:
    group_node_ptrs.clear       ();
    group_node_connections.clear();
    node_ptrs.clear             ();
}

void OpenGL::VKFrameGraph::retire_present(VKGL::Fence* target)
{
    auto found = std::find_if(m_active_submissions.begin(), m_active_submissions.end(),
        [target](const ActiveSubmission& submission) { return submission.fence2_ptr == target; });
    if (found == m_active_submissions.end()) return;
    const auto count = size_t(found - m_active_submissions.begin()) + 1;
    for (size_t i = 0; i < count; ++i) {
        auto& submission = m_active_submissions.front();
        wait_for_graph_fence(m_backend_ptr->get_device_ptr()->get_device_vk(), submission.fence_ptr->get_fence_ptr());
        auto signal = submission.fence2_ptr;
        submission.fence2_ptr = nullptr;
        m_completed_submissions.push_back(std::move(submission));
        m_active_submissions.pop_front();
        if (signal) signal->signal();
    }
    reclaim_completed(m_completed_submissions.size() > 2 ? SIZE_MAX : 8);
}

void OpenGL::VKFrameGraph::reclaim_completed(size_t max_objects)
{
    if (m_completed_submissions.empty()) return;
    PerfScope profile("reclaim_completed");
    // The scheduler releases completed work between commands; glFinish drains it.
    while (max_objects && !m_completed_submissions.empty()) {
        auto& submission = m_completed_submissions.front();
        if (!submission.node_ptrs_vec.empty()) {
            submission.node_ptrs_vec.pop_back();
        } else if (!submission.group_node_ptrs_vec.empty()) {
            submission.group_node_ptrs_vec.pop_back();
        } else if (!submission.cmd_buffer_submission_ptr_vec.empty()) {
            submission.cmd_buffer_submission_ptr_vec.pop_back();
        } else {
            m_completed_submissions.pop_front();
        }
        --max_objects;
    }
}

std::shared_ptr<Anvil::DescriptorSetGroup> OpenGL::VKFrameGraph::allocate_descriptor_set_group(const Anvil::DescriptorSetGroup* in_template)
{
    std::map<uint32_t, uint64_t> counts;
    const auto layouts = in_template->get_descriptor_set_create_info();
    std::vector<uintptr_t> group_key;
    group_key.reserve(layouts->size());
    for (const auto layout : *layouts) group_key.push_back(reinterpret_cast<uintptr_t>(layout));
    auto& cache = m_descriptor_set_groups[group_key];
    while (cache.next < cache.groups.size()) {
        auto& entry = cache.groups[cache.next++];
        if (entry.group.use_count() == 1) {
            entry.last_used = m_profile_execution_count;
            entry.group->clear_binding_items();
            return entry.group;
        }
    }
    auto retain_group = [this, &cache](Anvil::DescriptorSetGroupUniquePtr group) {
        ++m_profile_descriptor_group_count;
        std::shared_ptr<Anvil::DescriptorSetGroup> result(std::move(group));
        cache.groups.push_back({result, m_profile_execution_count});
        cache.next = cache.groups.size();
        return result;
    };
    for (const auto layout : *layouts) {
        if (!layout) continue;
        uint32_t variable_index = UINT32_MAX, variable_size = 0;
        const bool variable = layout->contains_variable_descriptor_count_binding(&variable_index, &variable_size);
        for (uint32_t i = 0; i < layout->get_n_bindings(); ++i) {
            Anvil::DescriptorType type;
            uint32_t binding, size;
            layout->get_binding_properties_by_index_number(i, &binding, &type, &size, nullptr, nullptr, nullptr);
            counts[static_cast<uint32_t>(type)] += variable && binding == variable_index ? variable_size : size;
        }
    }
    std::vector<uint64_t> key{layouts->size()};
    for (const auto& count : counts) { key.push_back(count.first); key.push_back(count.second); }
    auto& chunks = m_descriptor_pool_chunks[key];
    for (auto& chunk : chunks) {
        if (!chunk.remaining) continue;
        --chunk.remaining;
        auto result = Anvil::DescriptorSetGroup::create(in_template, chunk.pool);
        if (result) return retain_group(std::move(result));
        chunk.remaining = 0;
    }
    DescriptorPoolChunk chunk;
    do {
        chunk.pool = in_template->create_pool(chunk.capacity);
        if (chunk.pool) {
            ++m_profile_pool_count;
            auto result = Anvil::DescriptorSetGroup::create(in_template, chunk.pool);
            if (result) {
                chunk.remaining = chunk.capacity - 1;
                chunks.push_back(std::move(chunk));
                return retain_group(std::move(result));
            }
        }
        chunk.capacity /= 2;
    } while (chunk.capacity);
    return nullptr;
}

bool OpenGL::VKFrameGraph::execute_cpu_prepass(const std::vector<VKFrameGraphNodeUniquePtr>& in_node_ptrs)
{
    FUN_ENTRY(DEBUG_DEPTH);

    std::vector<std::pair<VKNodes::ImageUpload*, size_t>> uploads;
    std::vector<uint8_t> upload_bytes;
    for (const auto& node : in_node_ptrs) {
        if (node->get_type() != FrameGraphNodeType::Image_Upload) continue;
        auto* upload = static_cast<VKNodes::ImageUpload*>(node.get());
        const auto& bytes = upload->get_upload_bytes();
        if (bytes.empty()) continue;
        size_t offset;
        if (!TextureUpload::staging_offset(upload_bytes.size(), offset)) return false;
        if (bytes.size() > upload_bytes.max_size() - offset) return false;
        upload_bytes.resize(offset + bytes.size());
        memcpy(upload_bytes.data() + offset, bytes.data(), bytes.size());
        uploads.emplace_back(upload, offset);
    }
    if (!uploads.empty()) {
        auto info = Anvil::BufferCreateInfo::create_alloc(m_backend_ptr->get_device_ptr(), upload_bytes.size(),
            Anvil::QueueFamilyFlagBits::GRAPHICS_BIT, Anvil::SharingMode::EXCLUSIVE,
            Anvil::BufferCreateFlagBits::NONE, Anvil::BufferUsageFlagBits::TRANSFER_SRC_BIT,
            Anvil::MemoryFeatureFlagBits::HOST_COHERENT_BIT | Anvil::MemoryFeatureFlagBits::MAPPABLE_BIT);
        auto buffer = std::shared_ptr<Anvil::Buffer>(Anvil::Buffer::create(std::move(info)).release());
        if (!buffer || !buffer->write(0, upload_bytes.size(), upload_bytes.data())) return false;
        // Nodes retain the allocation through fence retirement; upload and draw order is unchanged.
        for (const auto& upload : uploads) upload.first->set_staging(buffer, upload.second);
    }

    std::vector<std::shared_ptr<OpenGL::UniformBufferSnapshot>> pending;
    std::unordered_set<OpenGL::UniformBufferSnapshot*> seen;
    std::vector<uint8_t> uniform_bytes;
    const size_t alignment = std::max<size_t>(1, m_backend_ptr->get_device_ptr()->get_physical_device_properties()
        .core_vk1_0_properties_ptr->limits.min_uniform_buffer_offset_alignment);
    for (const auto& node : in_node_ptrs) {
        if (node->get_type() != FrameGraphNodeType::Draw) continue;
        const OpenGL::ContextState* state = nullptr;
        const OpenGL::GLContextStateBindingReferences* bindings = nullptr;
        node->get_gl_context_state(&state, &bindings);
        if (bindings->vertex_constants && !bindings->vertex_constants->buffer && seen.insert(bindings->vertex_constants.get()).second) {
            auto snapshot = bindings->vertex_constants;
            const size_t offset = (uniform_bytes.size() + alignment - 1) / alignment * alignment;
            snapshot->offset = offset;
            uniform_bytes.resize(offset + snapshot->bytes.size());
            memcpy(uniform_bytes.data() + offset, snapshot->bytes.data(), snapshot->bytes.size());
            pending.push_back(snapshot);
        }
        for (const auto& snapshot : bindings->uniform_snapshots) {
            if (!snapshot || snapshot->buffer || snapshot->bytes.empty() || !seen.insert(snapshot.get()).second) continue;
            const size_t offset = (uniform_bytes.size() + alignment - 1) / alignment * alignment;
            snapshot->offset = offset;
            uniform_bytes.resize(offset + snapshot->bytes.size());
            memcpy(uniform_bytes.data() + offset, snapshot->bytes.data(), snapshot->bytes.size());
            pending.push_back(snapshot);
        }
    }
    if (!pending.empty()) {
        auto info = Anvil::BufferCreateInfo::create_alloc(m_backend_ptr->get_device_ptr(), uniform_bytes.size(),
            Anvil::QueueFamilyFlagBits::GRAPHICS_BIT, Anvil::SharingMode::EXCLUSIVE,
            Anvil::BufferCreateFlagBits::NONE, Anvil::BufferUsageFlagBits::UNIFORM_BUFFER_BIT | Anvil::BufferUsageFlagBits::VERTEX_BUFFER_BIT,
            Anvil::MemoryFeatureFlagBits::HOST_COHERENT_BIT | Anvil::MemoryFeatureFlagBits::MAPPABLE_BIT);
        auto buffer = std::shared_ptr<Anvil::Buffer>(Anvil::Buffer::create(std::move(info)).release());
        if (!buffer || !buffer->write(0, uniform_bytes.size(), uniform_bytes.data())) return false;
        for (const auto& snapshot : pending) snapshot->buffer = buffer;
    }
    // Cached sets can be reused only after all draws using them have retired.
    size_t idle_groups = 0;
    for (auto bucket = m_descriptor_set_groups.begin(); bucket != m_descriptor_set_groups.end();) {
        auto& groups = bucket->second.groups;
        bucket->second.next = 0;
        groups.erase(std::remove_if(groups.begin(), groups.end(), [this, &idle_groups](const auto& entry) {
            if (entry.group.use_count() != 1) return false;
            ++idle_groups;
            // Retain recently used sets when the active draw count exceeds the idle reserve.
            return idle_groups > 16384 || (idle_groups > 1024 && m_profile_execution_count - entry.last_used >= 120);
        }), groups.end());
        if (groups.empty()) bucket = m_descriptor_set_groups.erase(bucket);
        else ++bucket;
    }
    // Draws and cached sets retain pools; only unreferenced pools can be reset.
    size_t idle_pools = 0;
    for (auto bucket = m_descriptor_pool_chunks.begin(); bucket != m_descriptor_pool_chunks.end();) {
        auto& chunks = bucket->second;
        for (auto chunk = chunks.begin(); chunk != chunks.end();) {
            if (chunk->pool.use_count() == 1) {
                if (++idle_pools > 128 || !chunk->pool->reset()) {
                    chunk = chunks.erase(chunk);
                    continue;
                }
                chunk->remaining = chunk->capacity;
            }
            ++chunk;
        }
        if (chunks.empty()) bucket = m_descriptor_pool_chunks.erase(bucket);
        else ++bucket;
    }
    // Keep a single leader per consecutive run. All nodes remain alive until its fence signals.
    const VKNodes::Draw* leader = nullptr;
    for (auto& current_node_ptr : in_node_ptrs)
    {
        if (current_node_ptr->get_type() == FrameGraphNodeType::Draw) {
            auto* draw = static_cast<VKNodes::Draw*>(current_node_ptr.get());
            if (leader && draw->reuse_descriptors(*leader)) continue;
            leader = draw;
        } else {
            leader = nullptr;
        }
        if (current_node_ptr->requires_cpu_prepass() )
        {
            current_node_ptr->do_cpu_prepass(this);
        }
    }

    return true;
}

uint32_t OpenGL::VKFrameGraph::get_acquired_swapchain_image_index() const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_assert(m_acquired_swapchain_image_index != UINT32_MAX);

    return m_acquired_swapchain_image_index;
}

OpenGL::VKSwapchainReference* OpenGL::VKFrameGraph::get_acquired_swapchain_reference_raw_ptr() const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_assert(m_acquired_swapchain_reference_ptr != nullptr);

    return m_acquired_swapchain_reference_ptr;
}

bool OpenGL::VKFrameGraph::get_bound_dynamic_blend_color_state(float* out_result_vec4_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (m_current_cmd_buffer_dynamic_state.is_dynamic_blend_color_state_bound)
    {
        memcpy(out_result_vec4_ptr,
               m_current_cmd_buffer_dynamic_state.bound_dynamic_blend_color_state,
               sizeof(float) * 4 /* vec4 */);
    }

    return m_current_cmd_buffer_dynamic_state.is_dynamic_blend_color_state_bound;
}

bool OpenGL::VKFrameGraph::get_bound_dynamic_line_width_state(float* out_result_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (m_current_cmd_buffer_dynamic_state.is_dynamic_line_width_state_bound)
    {
        *out_result_ptr = m_current_cmd_buffer_dynamic_state.bound_dynamic_line_width_state;
    }

    return m_current_cmd_buffer_dynamic_state.is_dynamic_line_width_state_bound;
}

bool OpenGL::VKFrameGraph::get_bound_dynamic_scissor_state(VkRect2D* out_result_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (m_current_cmd_buffer_dynamic_state.is_dynamic_scissor_state_bound)
    {
        *out_result_ptr = m_current_cmd_buffer_dynamic_state.bound_dynamic_scissor_state;
    }

    return m_current_cmd_buffer_dynamic_state.is_dynamic_scissor_state_bound;
}

bool OpenGL::VKFrameGraph::get_bound_dynamic_stencil_compare_mask_back_state(int32_t* out_result_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_compare_mask_back_state_bound)
    {
        *out_result_ptr = m_current_cmd_buffer_dynamic_state.bound_dynamic_stencil_compare_mask_back_state;
    }

    return m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_compare_mask_back_state_bound;
}

bool OpenGL::VKFrameGraph::get_bound_dynamic_stencil_compare_mask_front_state(int32_t* out_result_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_compare_mask_front_state_bound)
    {
        *out_result_ptr = m_current_cmd_buffer_dynamic_state.bound_dynamic_stencil_compare_mask_front_state;
    }

    return m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_compare_mask_front_state_bound;
}

bool OpenGL::VKFrameGraph::get_bound_dynamic_stencil_reference_back_state(int32_t* out_result_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_reference_back_state_bound)
    {
        *out_result_ptr = m_current_cmd_buffer_dynamic_state.bound_dynamic_stencil_reference_back_state;
    }

    return m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_reference_back_state_bound;
}

bool OpenGL::VKFrameGraph::get_bound_dynamic_stencil_reference_front_state(int32_t* out_result_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_reference_front_state_bound)
    {
        *out_result_ptr = m_current_cmd_buffer_dynamic_state.bound_dynamic_stencil_reference_front_state;
    }

    return m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_reference_front_state_bound;
}

bool OpenGL::VKFrameGraph::get_bound_dynamic_stencil_write_mask_back_state(int32_t* out_result_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_write_mask_back_state_bound)
    {
        *out_result_ptr = m_current_cmd_buffer_dynamic_state.bound_dynamic_stencil_write_mask_back_state;
    }

    return m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_write_mask_back_state_bound;
}

bool OpenGL::VKFrameGraph::get_bound_dynamic_stencil_write_mask_front_state(int32_t* out_result_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_write_mask_front_state_bound)
    {
        *out_result_ptr = m_current_cmd_buffer_dynamic_state.bound_dynamic_stencil_write_mask_front_state;
    }

    return m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_write_mask_front_state_bound;
}

bool OpenGL::VKFrameGraph::get_bound_dynamic_viewport_state(VkViewport* out_result_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (m_current_cmd_buffer_dynamic_state.is_dynamic_viewport_state_bound)
    {
        *out_result_ptr = m_current_cmd_buffer_dynamic_state.bound_dynamic_viewport_state;
    }

    return m_current_cmd_buffer_dynamic_state.is_dynamic_viewport_state_bound;
}

bool OpenGL::VKFrameGraph::get_bound_pipeline_id(Anvil::PipelineID* out_result_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (m_current_cmd_buffer_dynamic_state.is_gfx_pipeline_id_bound)
    {
        *out_result_ptr = m_current_cmd_buffer_dynamic_state.bound_gfx_pipeline_id;
    }

    return m_current_cmd_buffer_dynamic_state.is_gfx_pipeline_id_bound;
}

Anvil::PipelineID OpenGL::VKFrameGraph::get_pipeline_id(const OpenGL::DrawCallMode& in_draw_call_mode)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto                                           backend_gfx_pipeline_manager_ptr    = m_backend_ptr->get_gfx_pipeline_manager_ptr();
    const OpenGL::GLContextStateBindingReferences* node_context_state_binding_refs_ptr = nullptr;
    const OpenGL::ContextState*                    node_context_state_ptr              = nullptr;
    Anvil::PipelineID                              result_id                           = UINT32_MAX;

    vkgl_assert(m_active_graph_node_ptr != nullptr);

    m_active_graph_node_ptr->get_gl_context_state(&node_context_state_ptr,
                                                  &node_context_state_binding_refs_ptr);

    vkgl_assert(node_context_state_binding_refs_ptr != nullptr);
    vkgl_assert(node_context_state_ptr              != nullptr);

    result_id = backend_gfx_pipeline_manager_ptr->get_pipeline_id(node_context_state_ptr,
                                                                  node_context_state_binding_refs_ptr,
                                                                  OpenGL::VKUtils::get_anvil_primitive_topology_for_draw_call_mode(in_draw_call_mode),
                                                                  m_active_group_node_ptr->renderpass_ptr,
                                                                  m_active_subpass_id);

end:
    vkgl_assert(result_id != UINT32_MAX);
    return result_id;
}

Anvil::Semaphore* OpenGL::VKFrameGraph::get_swapchain_image_acquired_sem() const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_assert(m_swapchain_acquire_sem_ptr != nullptr);

    return m_swapchain_acquire_sem_ptr;
}

bool OpenGL::VKFrameGraph::get_wait_sems(uint32_t*                         out_n_wait_sems_ptr,
                                         Anvil::Semaphore***               out_wait_sems_ptr_ptr_ptr,
                                         const Anvil::PipelineStageFlags** out_wait_sem_stage_masks_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    const uint32_t n_wait_sems = static_cast<uint32_t>(m_wait_sem_vec_for_current_cpu_node.size() );

    *out_n_wait_sems_ptr          = n_wait_sems;
    *out_wait_sems_ptr_ptr_ptr    = (n_wait_sems > 0) ? &m_wait_sem_vec_for_current_cpu_node.at        (0) : nullptr;
    *out_wait_sem_stage_masks_ptr = (n_wait_sems > 0) ? &m_wait_sem_stage_masks_for_current_cpu_node.at(0) : nullptr;

    return true;
}

bool OpenGL::VKFrameGraph::init()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    bool result = false;

    if (!init_swapchain_data() )
    {
        vkgl_assert_fail();

        goto end;
    }

    if (!init_queue_rings() )
    {
        vkgl_assert_fail();

        goto end;
    }

    result = true;
end:
    return result;
}

bool OpenGL::VKFrameGraph::init_queue_rings()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto device_ptr = m_backend_ptr->get_device_ptr();
    bool result     = false;

    for (auto current_queue_family_type = Anvil::QueueFamilyType::FIRST;
              current_queue_family_type < Anvil::QueueFamilyType::COUNT;
              current_queue_family_type = static_cast<Anvil::QueueFamilyType>(static_cast<uint32_t>(current_queue_family_type) + 1))
    {
        const auto         n_current_queue_fam_queues = device_ptr->get_n_queues(current_queue_family_type);
        QueueRingUniquePtr queue_ring_ptr;
        auto               queue_vec                  = std::vector<Anvil::Queue*>(n_current_queue_fam_queues);

        if (n_current_queue_fam_queues == 0)
        {
            continue;
        }

        for (uint32_t n_current_queue_fam_queue = 0;
                      n_current_queue_fam_queue < n_current_queue_fam_queues;
                    ++n_current_queue_fam_queue)
        {
            auto queue_raw_ptr = device_ptr->get_queue(current_queue_family_type,
                                                       n_current_queue_fam_queue);

            vkgl_assert(queue_raw_ptr != nullptr);

            queue_vec.at(n_current_queue_fam_queue) = queue_raw_ptr;
        }

        queue_ring_ptr.reset(new QueueRing(n_current_queue_fam_queues,
                                           queue_vec.data() ) );

        if (queue_ring_ptr == nullptr)
        {
            vkgl_assert(queue_ring_ptr != nullptr);

            goto end;
        }

        m_queue_ring_ptr_per_queue_fam[current_queue_family_type] = std::move(queue_ring_ptr);
    }

    result = true;
end:
    return result;
}

bool OpenGL::VKFrameGraph::init_swapchain_data()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    bool result                = false;
    auto swapchain_manager_ptr = m_backend_ptr->get_swapchain_manager_ptr();

    vkgl_assert(swapchain_manager_ptr != nullptr);

    /* Initialize per-aspect data for swapchain images */
    m_swapchain_image_data.clear ();
    m_swapchain_image_data.resize(swapchain_manager_ptr->get_n_swapchain_images() );

    /* All done */
    result = true;
end:
    return result;
}

bool OpenGL::VKFrameGraph::inject_swapchain_acquire_nodes(std::vector<VKFrameGraphNodeUniquePtr>& inout_node_ptrs)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    bool     is_swapchain_image_acquired = (m_acquired_swapchain_image_index != UINT32_MAX);
    uint32_t n_nodes                     = static_cast<uint32_t>(inout_node_ptrs.size() );
    bool     result                      = false;

    for (uint32_t n_current_node = 0;
                  n_current_node < n_nodes;
                ++n_current_node)
    {
        auto&      current_node_ptr      = inout_node_ptrs.at            (n_current_node);
        const auto current_node_info_ptr = current_node_ptr->get_info_ptr();
        const auto current_node_type     = current_node_ptr->get_type    ();
        bool       needs_swapchain_image = false;

        vkgl_assert(current_node_type != FrameGraphNodeType::Acquire_Swapchain_Image);

        if (current_node_type == FrameGraphNodeType::Present_Swapchain_Image)
        {
            if (!is_swapchain_image_acquired)
            {
                auto new_acquire_node_ptr = OpenGL::VKNodes::AcquireSwapchainImage::create(m_frontend_ptr,
                                                                                           m_backend_ptr);

                inout_node_ptrs.insert(inout_node_ptrs.begin() + n_current_node,
                                       std::move(new_acquire_node_ptr) );

                is_swapchain_image_acquired = true;
            }
            
            vkgl_assert(is_swapchain_image_acquired);

            is_swapchain_image_acquired = false;
        }
        else
        {
            for (const auto& current_input : current_node_info_ptr->inputs)
            {
                if (current_input.type == NodeIOType::Swapchain_Image)
                {
                    needs_swapchain_image = true;

                    break;
                }
            }

            if (!needs_swapchain_image)
            {
                for (const auto& current_output : current_node_info_ptr->outputs)
                {
                    if (current_output.type == NodeIOType::Swapchain_Image)
                    {
                        needs_swapchain_image = true;

                        break;
                    }
                }
            }

            if ( needs_swapchain_image       &&
                !is_swapchain_image_acquired)
            {
                auto new_acquire_node_ptr = OpenGL::VKNodes::AcquireSwapchainImage::create(m_frontend_ptr,
                                                                                           m_backend_ptr);

                inout_node_ptrs.insert(inout_node_ptrs.begin() + n_current_node,
                                       std::move(new_acquire_node_ptr) );

                is_swapchain_image_acquired = true;
            }
        }
    }

    result = true;
    return result;
}

void OpenGL::VKFrameGraph::on_image_deleted(Anvil::Image* in_image_ptr)
{
    std::lock_guard<std::mutex> lock(m_general_mutex);
    m_image_data.erase(in_image_ptr);
}

void OpenGL::VKFrameGraph::register_image(const std::shared_ptr<Anvil::Image>& image)
{
    std::lock_guard<std::mutex> lock(m_general_mutex);
    // Raw addresses may be reused after a texture is deleted. Drop the old layout.
    for (auto it = m_image_data.begin(); it != m_image_data.end();)
        if (it->second.owner.expired()) it = m_image_data.erase(it); else ++it;
    auto& info = m_image_data[image.get()];
    info = ImageInfo();
    info.owner = image;
}

void OpenGL::VKFrameGraph::on_swapchain_recreated()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (!init_swapchain_data() )
    {
        vkgl_assert_fail();
    }
}

void OpenGL::VKFrameGraph::release_swapchain_image()
{
    // The caller has finished all scheduled work before destroying the surface.
    std::lock_guard<std::mutex> lock(m_execute_mutex);
    m_acquired_swapchain_image_index = UINT32_MAX;
    m_acquired_swapchain_reference_ptr = nullptr;
    m_swapchain_acquire_sem_ptr = nullptr;
    m_swapchain_acquire_wait_pending = false;
    m_acquired_swapchain_node_ptr.reset();
}

void OpenGL::VKFrameGraph::process_buffer_node_input(std::vector<Anvil::BufferBarrier>&                inout_pre_buffer_barriers,
                                                     std::vector<std::vector<Anvil::BufferBarrier>* >& inout_post_buffer_barrier_ptrs,
                                                     const NodeIO*                                     in_input_ptr,
                                                     const Anvil::Queue*                               in_opt_queue_ptr,
                                                     const Anvil::AccessFlags&                         in_access_mask,
                                                     Anvil::PipelineStageFlags&                        inout_src_pipeline_stages)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto buffer_ptr = in_input_ptr->buffer_reference_ptr->get_payload().buffer_ptr;

    auto& current_buffer_props = m_buffer_data[buffer_ptr];
    if (current_buffer_props.owner.expired()) {
        current_buffer_props = BufferInfo();
        current_buffer_props.owner = in_input_ptr->buffer_reference_ptr->get_payload().buffer_owner;
    }

    const auto read_access = Anvil::AccessFlagBits::INDEX_READ_BIT |
        Anvil::AccessFlagBits::VERTEX_ATTRIBUTE_READ_BIT | Anvil::AccessFlagBits::UNIFORM_READ_BIT |
        Anvil::AccessFlagBits::TRANSFER_READ_BIT;
    if (current_buffer_props.owning_queue_family_index == in_opt_queue_ptr->get_queue_family_index() &&
        current_buffer_props.access != Anvil::AccessFlagBits::NONE &&
        (current_buffer_props.access & ~read_access) == Anvil::AccessFlagBits::NONE &&
        (in_access_mask & ~read_access) == Anvil::AccessFlagBits::NONE &&
        current_buffer_props.access == in_input_ptr->buffer_props.access &&
        (current_buffer_props.stages & in_input_ptr->buffer_props.pipeline_stages) == in_input_ptr->buffer_props.pipeline_stages)
    {
        current_buffer_props.access |= in_input_ptr->buffer_props.access;
        return;
    }

    {
        const auto dst_queue_family_index = in_opt_queue_ptr->get_queue_family_index();
        const auto src_queue_family_index = (current_buffer_props.owning_queue_family_index == UINT32_MAX) ? dst_queue_family_index
                                                                                                           : current_buffer_props.owning_queue_family_index;
        auto       src_access_mask        = in_access_mask | current_buffer_props.access;
        const auto dst_access_mask        = in_input_ptr->buffer_props.access;
        inout_src_pipeline_stages |= current_buffer_props.stages;

        if (src_access_mask == Anvil::AccessFlagBits::NONE)
        {
            src_access_mask            = dst_access_mask;
            inout_src_pipeline_stages |= in_input_ptr->buffer_props.pipeline_stages;
        }

        /* Cache the buffer memory barrier. Also cache release barriers in cases where src queue family index != dst queue family index */
        {
            auto buffer_barrier = Anvil::BufferBarrier(src_access_mask,
                                                       dst_access_mask,
                                                       src_queue_family_index,
                                                       dst_queue_family_index,
                                                       buffer_ptr,
                                                       0, /* in_offset */
                                                       VK_WHOLE_SIZE);

            inout_pre_buffer_barriers.push_back(buffer_barrier);

            if (src_queue_family_index != dst_queue_family_index)
            {
                /* For release barriers, access masks should be zeroed out */
                buffer_barrier.dst_access_mask = Anvil::AccessFlagBits::NONE;
                buffer_barrier.src_access_mask = Anvil::AccessFlagBits::NONE;

                for (auto& current_post_barrier_vec_ptr : inout_post_buffer_barrier_ptrs)
                {
                    current_post_barrier_vec_ptr->push_back(buffer_barrier);
                }
            }
        }

        /* Update local swapchain image state */
        if (in_opt_queue_ptr != nullptr)
        {
            current_buffer_props.owning_queue_family_index = in_opt_queue_ptr->get_queue_family_index();
        }
        current_buffer_props.access = dst_access_mask;
        current_buffer_props.stages = in_input_ptr->buffer_props.pipeline_stages;
    }
}

void OpenGL::VKFrameGraph::process_image_node_input(std::vector<Anvil::ImageBarrier>& inout_image_barriers,
                                                              const NodeIO*                     in_input_ptr,
                                                              const Anvil::Queue*               in_opt_queue_ptr,
                                                              const Anvil::AccessFlags&         in_access_masks,
                                                              Anvil::PipelineStageFlags&        inout_src_pipeline_stages,
                                                              const bool&                       in_parent_group_node_uses_renderpass)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* TODO: In case of renderpass group nodes, layout transitions incurred by barriers generated by this function should actually be moved over
     *       to renderpasses.
     */
    std::lock_guard<std::mutex> image_lock(m_general_mutex);
    auto image_ptr = in_input_ptr->image_reference_ptr->get_payload().image_ptr;

    if (in_input_ptr->image_props.aspects_touched == Anvil::ImageAspectFlagBits::NONE)
        return;

    if (m_image_data.find(image_ptr) == m_image_data.end() )
    {
        m_image_data[image_ptr] = ImageInfo();
    }

    auto& current_image_props = m_image_data.at(image_ptr);

    Anvil::ImageLayout src_image_layout = current_image_props.aspect_layout;
    Anvil::ImageLayout dst_image_layout = in_input_ptr->image_props.image_layout;

    bool       image_layouts_match     = dst_image_layout == src_image_layout;
    const bool queue_fams_match              = (in_opt_queue_ptr != nullptr) ? (in_opt_queue_ptr->get_queue_family_index() == current_image_props.owning_queue_family_index)
                                                                             : true; //< presentation engine does not require ownership transfer prior to presenting.

    // A previous barrier already made shader reads visible to these stages.
    if (image_layouts_match && queue_fams_match &&
        current_image_props.access == Anvil::AccessFlagBits::SHADER_READ_BIT &&
        in_input_ptr->image_props.access == Anvil::AccessFlagBits::SHADER_READ_BIT &&
        (current_image_props.stages & in_input_ptr->image_props.pipeline_stages) == in_input_ptr->image_props.pipeline_stages)
        return;

    if (!image_layouts_match || !queue_fams_match ||
        current_image_props.access != Anvil::AccessFlagBits::NONE || in_access_masks != Anvil::AccessFlagBits::NONE)
    {
        /* NOTE: current_image_props.owning_queue_family_index may be UINT32_MAX if the swapchain image has never been used. In this case, we acquire ownership
         *       of the image by specifying the same dst & src queue fam in the image barrier.
         */
        const auto dst_queue_family_index = (queue_fams_match) ? VK_QUEUE_FAMILY_IGNORED
                                                               : in_opt_queue_ptr->get_queue_family_index();
        const auto src_queue_family_index = (queue_fams_match) ? VK_QUEUE_FAMILY_IGNORED
                                                               : (current_image_props.owning_queue_family_index == UINT32_MAX) ? dst_queue_family_index
                                                                                                                                         : current_image_props.owning_queue_family_index;

        if ((((in_input_ptr->image_props.aspects_touched & Anvil::ImageAspectFlagBits::COLOR_BIT)   != 0)  ||
             ((in_input_ptr->image_props.aspects_touched & Anvil::ImageAspectFlagBits::DEPTH_BIT)   != 0)  ||
             ((in_input_ptr->image_props.aspects_touched & Anvil::ImageAspectFlagBits::STENCIL_BIT) != 0)) )
        {
            const bool layouts_match      = image_layouts_match;

            if ((image_ptr != nullptr) &&
                (!layouts_match || !queue_fams_match || current_image_props.access != Anvil::AccessFlagBits::NONE ||
                 in_access_masks != Anvil::AccessFlagBits::NONE))
            {
                const auto old_layout          = src_image_layout;
                const auto new_layout          = dst_image_layout;
                auto       src_access_mask     = in_access_masks | current_image_props.access;
                inout_src_pipeline_stages |= current_image_props.stages;
                const auto dst_access_mask     = in_input_ptr->image_props.access;
                auto       subresource_range   = image_ptr->get_subresource_range();


                vkgl_assert(((subresource_range.aspect_mask & Anvil::ImageAspectFlagBits::COLOR_BIT) != 0) == image_ptr->has_aspects(Anvil::ImageAspectFlagBits::COLOR_BIT) );
                vkgl_assert(((subresource_range.aspect_mask & Anvil::ImageAspectFlagBits::DEPTH_BIT) != 0) == image_ptr->has_aspects(Anvil::ImageAspectFlagBits::DEPTH_BIT) 	||
                			((subresource_range.aspect_mask & Anvil::ImageAspectFlagBits::STENCIL_BIT) != 0) == image_ptr->has_aspects(Anvil::ImageAspectFlagBits::STENCIL_BIT) );

                if (src_access_mask == Anvil::AccessFlagBits::NONE)
                {
                    src_access_mask            = dst_access_mask;
                    inout_src_pipeline_stages |= in_input_ptr->image_props.pipeline_stages;
                }

                /* Cache the image memory barrier */
                {
                    auto image_barrier = Anvil::ImageBarrier(src_access_mask,
                                                             dst_access_mask,
                                                             old_layout,
                                                             new_layout,
                                                             src_queue_family_index,
                                                             dst_queue_family_index,
                                                             image_ptr,
                                                             subresource_range);

                    inout_image_barriers.push_back(std::move(image_barrier) );
                }

                vkgl_assert(src_queue_family_index == dst_queue_family_index); //< todo: missing release barrier support.

                /* Update local swapchain image state */
                if (in_opt_queue_ptr != nullptr)
                {
                    current_image_props.owning_queue_family_index = in_opt_queue_ptr->get_queue_family_index();
                }

                {
                    current_image_props.aspect_layout = new_layout;
                }
            }
        }
        else
        {
        	vkgl_assert_fail();
        }
    }
    current_image_props.access = in_input_ptr->image_props.access;
    current_image_props.stages = in_input_ptr->image_props.pipeline_stages;
}

void OpenGL::VKFrameGraph::process_swapchain_image_node_input(std::vector<Anvil::ImageBarrier>& inout_image_barriers,
                                                              const NodeIO*                     in_input_ptr,
                                                              const Anvil::Queue*               in_opt_queue_ptr,
                                                              const Anvil::AccessFlags&         in_access_mask_for_color_aspect,
                                                              const Anvil::AccessFlags&         in_access_mask_for_ds_aspects,
                                                              Anvil::PipelineStageFlags&        inout_src_pipeline_stages,
                                                              const bool&                       in_parent_group_node_uses_renderpass)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* TODO: In case of renderpass group nodes, layout transitions incurred by barriers generated by this function should actually be moved over
     *       to renderpasses.
     */
    auto  swapchain_manager_ptr         = m_backend_ptr->get_swapchain_manager_ptr();
    auto& current_swapchain_image_props = m_swapchain_image_data.at(m_acquired_swapchain_image_index);

    vkgl_assert(m_acquired_swapchain_image_index != UINT32_MAX);

    Anvil::ImageLayout src_color_image_layout = current_swapchain_image_props.color_aspect_layout;
    Anvil::ImageLayout src_ds_image_layout    = current_swapchain_image_props.ds_aspect_layout;
    Anvil::ImageLayout dst_color_image_layout = in_input_ptr->swapchain_image_props.color_image_layout;
    Anvil::ImageLayout dst_ds_image_layout    = in_input_ptr->swapchain_image_props.ds_image_layout;

    bool       color_image_layouts_match     = dst_color_image_layout == src_color_image_layout;
    bool       ds_image_layouts_match        = dst_ds_image_layout    == src_ds_image_layout;
    const bool queue_fams_match              = (in_opt_queue_ptr != nullptr) ? (in_opt_queue_ptr->get_queue_family_index() == current_swapchain_image_props.owning_queue_family_index)
                                                                             : true; //< presentation engine does not require ownership transfer prior to presenting.

    if (!color_image_layouts_match ||
        !ds_image_layouts_match    ||
        !queue_fams_match || current_swapchain_image_props.color_access != Anvil::AccessFlagBits::NONE ||
        current_swapchain_image_props.ds_access != Anvil::AccessFlagBits::NONE ||
        in_access_mask_for_color_aspect != Anvil::AccessFlagBits::NONE ||
        in_access_mask_for_ds_aspects != Anvil::AccessFlagBits::NONE)
    {
        /* NOTE: current_swapchain_image_props.owning_queue_family_index may be UINT32_MAX if the swapchain image has never been used. In this case, we acquire ownership
         *       of the image by specifying the same dst & src queue fam in the image barrier.
         */
        const auto dst_queue_family_index = (queue_fams_match) ? VK_QUEUE_FAMILY_IGNORED
                                                               : in_opt_queue_ptr->get_queue_family_index();
        const auto src_queue_family_index = (queue_fams_match) ? VK_QUEUE_FAMILY_IGNORED
                                                               : (current_swapchain_image_props.owning_queue_family_index == UINT32_MAX) ? dst_queue_family_index
                                                                                                                                         : current_swapchain_image_props.owning_queue_family_index;

        for (uint32_t n_iteration = 0;
                      n_iteration < 2; /* color, ds */
                    ++n_iteration)
        {
            const bool is_color_iteration = (n_iteration == 0);
            auto       image_ptr          = (is_color_iteration) ? m_acquired_swapchain_reference_ptr->get_payload().swapchain_ptr->get_image(m_acquired_swapchain_image_index)
                                                                 : swapchain_manager_ptr->get_ds_image                                       (m_acquired_swapchain_reference_ptr->get_payload().time_marker,
                                                                                                                                              m_acquired_swapchain_image_index);
            const bool layouts_match      = (is_color_iteration) ? color_image_layouts_match
                                                                 : ds_image_layouts_match;

            if (is_color_iteration && ((in_input_ptr->swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::COLOR_BIT) == 0))
            {
                continue;
            }

            if ( (!is_color_iteration)                                                                                   &&
                (((in_input_ptr->swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::DEPTH_BIT)   == 0)  &&
                 ((in_input_ptr->swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::STENCIL_BIT) == 0)) )
            {
                continue;
            }

            const auto previous_access = is_color_iteration ? current_swapchain_image_props.color_access
                                                            : current_swapchain_image_props.ds_access;
            const auto connected_access = is_color_iteration ? in_access_mask_for_color_aspect
                                                             : in_access_mask_for_ds_aspects;
            if ((image_ptr != nullptr) &&
                (!layouts_match || !queue_fams_match || previous_access != Anvil::AccessFlagBits::NONE ||
                 connected_access != Anvil::AccessFlagBits::NONE))
            {
                const auto old_layout          = (is_color_iteration) ? src_color_image_layout
                                                                      : src_ds_image_layout;
                const auto new_layout          = (is_color_iteration) ? dst_color_image_layout
                                                                      : dst_ds_image_layout;
                auto       src_access_mask     = (is_color_iteration) ? in_access_mask_for_color_aspect
                                                                      : in_access_mask_for_ds_aspects;
                src_access_mask |= is_color_iteration ? current_swapchain_image_props.color_access : current_swapchain_image_props.ds_access;
                inout_src_pipeline_stages |= is_color_iteration ? current_swapchain_image_props.color_stages : current_swapchain_image_props.ds_stages;
                Anvil::AccessFlags color_access, ds_access;
                split_access_mask_to_color_and_ds_access_masks(in_input_ptr->swapchain_image_props.access, &color_access, &ds_access);
                const auto dst_access_mask = is_color_iteration ? color_access : ds_access;
                auto       subresource_range   = image_ptr->get_subresource_range();

                if (src_access_mask == Anvil::AccessFlagBits::NONE)
                {
                    src_access_mask            = dst_access_mask;
                    inout_src_pipeline_stages |= in_input_ptr->swapchain_image_props.pipeline_stages;
                }

                /* Cache the image memory barrier */
                {
                    auto image_barrier = Anvil::ImageBarrier(src_access_mask,
                                                             dst_access_mask,
                                                             old_layout,
                                                             new_layout,
                                                             src_queue_family_index,
                                                             dst_queue_family_index,
                                                             image_ptr,
                                                             subresource_range);

                    inout_image_barriers.push_back(std::move(image_barrier) );
                }

                vkgl_assert(src_queue_family_index == dst_queue_family_index); //< todo: missing release barrier support.

                /* Update local swapchain image state */
                if (in_opt_queue_ptr != nullptr)
                {
                    current_swapchain_image_props.owning_queue_family_index = in_opt_queue_ptr->get_queue_family_index();
                }

                if (is_color_iteration)
                {
                    current_swapchain_image_props.color_aspect_layout = new_layout;
                }
                else
                {
                    current_swapchain_image_props.ds_aspect_layout = new_layout;
                }
            }
        }
    }
    Anvil::AccessFlags color_access, ds_access;
    split_access_mask_to_color_and_ds_access_masks(in_input_ptr->swapchain_image_props.access, &color_access, &ds_access);
    if ((in_input_ptr->swapchain_image_props.aspects_touched & Anvil::ImageAspectFlagBits::COLOR_BIT) != 0) {
        current_swapchain_image_props.color_access = color_access;
        current_swapchain_image_props.color_stages = in_input_ptr->swapchain_image_props.pipeline_stages;
    }
    if ((in_input_ptr->swapchain_image_props.aspects_touched & (Anvil::ImageAspectFlagBits::DEPTH_BIT | Anvil::ImageAspectFlagBits::STENCIL_BIT)) != 0) {
        current_swapchain_image_props.ds_access = ds_access;
        current_swapchain_image_props.ds_stages = in_input_ptr->swapchain_image_props.pipeline_stages;
    }

}

bool OpenGL::VKFrameGraph::record_command_buffers(const std::vector<GroupNodeUniquePtr>&                                                            in_group_nodes_ptr,
                                                  const std::unordered_map<const GroupNode*, std::vector<GroupNodeToGroupNodeSquashedConnection> >& in_src_dst_group_node_connections,
                                                  std::vector<CommandBufferSubmissionUniquePtr>*                                                    out_cmd_buffer_submissions_ptr,
                                                  std::vector<Anvil::SemaphoreUniquePtr>&                                                           inout_sem_ptr_vec)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto const device_ptr = m_backend_ptr->get_device_ptr();
    bool       result     = false;

    vkgl_assert(out_cmd_buffer_submissions_ptr         != nullptr);
    vkgl_assert(out_cmd_buffer_submissions_ptr->size() == 0);

    Anvil::PrimaryCommandBufferUniquePtr cmd_buffer_ptr;
    CommandBufferSubmissionUniquePtr current_submission_ptr(nullptr, std::default_delete<CommandBufferSubmission>());

    for (uint32_t n_current_group_node = 0;
                  n_current_group_node < in_group_nodes_ptr.size();
                ++n_current_group_node)
    {
        /* TODO: Command buffer reuse. This means both caching cmd buffers in VKGL-level cmd buffer pool, as well as attempting to record
         *       command buffers in a way which would allow for their reuse across frames.
         **/

        const auto&                          current_group_node_ptr = in_group_nodes_ptr.at(n_current_group_node);

        m_active_group_node_ptr            = current_group_node_ptr.get();
        m_current_cmd_buffer_dynamic_state = CommandBufferDynamicState();

        /* 1. Create a new cmd buffer submission */
        {
            if (!current_submission_ptr)
                current_submission_ptr.reset(new CommandBufferSubmission(current_group_node_ptr.get()));
            vkgl_assert(current_submission_ptr != nullptr);

            current_group_node_ptr->parent_submission_ptr = current_submission_ptr.get();
        }

        /* 2. Create a cmd buffer we're going to record commands to for this group node.
         *
         * NOTE/TODO: This assumes we're NOT going to record 2nd-level cmd buffers. That's true FOR NOW, and will change in the future.
         */
        if (current_group_node_ptr->queue_family != Anvil::QueueFamilyType::UNDEFINED && !cmd_buffer_ptr)
        {
            auto cmd_pool_ptr = device_ptr->get_command_pool_for_queue_family_index(current_submission_ptr->parent_group_node_ptr->queue_ptr->get_queue_family_index() );

            cmd_buffer_ptr = cmd_pool_ptr->alloc_primary_level_command_buffer();
            vkgl_assert(cmd_buffer_ptr != nullptr);

            if (!cmd_buffer_ptr->start_recording(true,    /* in_one_time_submit          */
                                                 false) ) /* in_simultaneous_use_allowed */
            {
                vkgl_assert_fail();

                goto end;
            }
        }

        /* 3. Determine what wait dst stage mask should be used for submissions. */
        for (uint32_t n_current_input = 0;
                      n_current_input < static_cast<uint32_t>(current_group_node_ptr->input_ptrs.size() );
                    ++n_current_input)
        {
            const auto&               current_input_ptr = current_group_node_ptr->input_ptrs.at(n_current_input);
            Anvil::PipelineStageFlags wait_dst_stages   = Anvil::PipelineStageFlagBits::NONE;

            // Consume acquisition once at the first image use, including across flushes.
            if (current_input_ptr->type == NodeIOType::Swapchain_Image && m_swapchain_acquire_wait_pending) {
                current_submission_ptr->wait_semaphore_ptrs.push_back(m_swapchain_acquire_sem_ptr);
                current_submission_ptr->wait_dst_stage_masks.push_back(Anvil::PipelineStageFlagBits::ALL_COMMANDS_BIT);
                m_swapchain_acquire_wait_pending = false;
            }

            switch (current_input_ptr->type)
            {
                case OpenGL::NodeIOType::Buffer:
                {
                    if (current_input_ptr->opt_post_sync_semaphore_ptr != nullptr)
                    {
                        wait_dst_stages = current_input_ptr->buffer_props.pipeline_stages;
                    }

                    break;
                }

                case OpenGL::NodeIOType::Image:
                {
                    if (current_input_ptr->opt_post_sync_semaphore_ptr != nullptr)
                    {
                        wait_dst_stages = current_input_ptr->image_props.pipeline_stages;
                    }

                    break;
                }

                case OpenGL::NodeIOType::Swapchain_Image:
                {
                    if (current_input_ptr->opt_post_sync_semaphore_ptr != nullptr)
                    {
                        /* NOTE: In all likelihood, we are processing the very first node which processes a swapchain image that has been acquired by source node. */

                        /* TODO: Not optimal. We should be able to use more optimal stage mask for cases where a corresponding present node is included in the set of group nodes we
                         *       have been asked to create command buffer submissions for.
                         */
                        wait_dst_stages = Anvil::PipelineStageFlagBits::ALL_COMMANDS_BIT;
                    }

                    break;
                }

                default:
                {
                    vkgl_assert_fail();
                }
            }

            vkgl_assert(current_input_ptr->opt_post_sync_event_ptr == nullptr); /* TODO */
            vkgl_assert(current_input_ptr->opt_post_sync_fence_ptr == nullptr); /* TODO */

            if (current_input_ptr->opt_post_sync_semaphore_ptr != nullptr)
            {
                vkgl_assert(wait_dst_stages != Anvil::PipelineStageFlagBits::NONE);

                current_submission_ptr->wait_dst_stage_masks.push_back(wait_dst_stages);
                current_submission_ptr->wait_semaphore_ptrs.push_back (current_input_ptr->opt_post_sync_semaphore_ptr);
            }
        }

        /* 4. Fill out group node-level command buffer by executing GPU-side node commands.
         *
         *    NOTE: Regular nodes may use the same resources. Make sure to inject memory barriers in-between the nodes wherever appropriate.
         *          Image memory barriers may be necessary if nodes require non-matching layouts for overlapping subresource ranges
         */
        vkgl_assert(current_group_node_ptr->graph_node_ptrs.size() > 0);

        /* 4a. Inject pre-barriers (acquire barriers, image layout transitions) as necessary
         *
         * TODO: Some of this stuff could be merged into renderpasses..
         * TODO: Buffer / image memory barriers could be converted to memory barriers IF no layout transition & ownership transfer occurs.
         */
        if ((current_group_node_ptr->group_node_pre_barriers.src_pipeline_stages    != Anvil::PipelineStageFlagBits::NONE  ||
             current_group_node_ptr->group_node_pre_barriers.dst_pipeline_stages    != Anvil::PipelineStageFlagBits::NONE) &&
            (current_group_node_ptr->group_node_pre_barriers.buffer_barriers.size() >  0                                   ||
             current_group_node_ptr->group_node_pre_barriers.image_barriers.size () >  0) )
        {
            cmd_buffer_ptr->record_pipeline_barrier(current_group_node_ptr->group_node_pre_barriers.src_pipeline_stages != Anvil::PipelineStageFlagBits::NONE ? current_group_node_ptr->group_node_pre_barriers.src_pipeline_stages : Anvil::PipelineStageFlagBits::ALL_COMMANDS_BIT,
                                                    current_group_node_ptr->group_node_pre_barriers.dst_pipeline_stages != Anvil::PipelineStageFlagBits::NONE ? current_group_node_ptr->group_node_pre_barriers.dst_pipeline_stages : Anvil::PipelineStageFlagBits::ALL_COMMANDS_BIT,
                                                    Anvil::DependencyFlagBits::NONE,
                                                    0,       /* in_memory_barrier_count        - TODO */
                                                    nullptr, /* in_memory_barriers_ptr         - TODO */
                                                    static_cast<uint32_t>(current_group_node_ptr->group_node_pre_barriers.buffer_barriers.size() ),
                                                    (current_group_node_ptr->group_node_pre_barriers.buffer_barriers.size() > 0) ? &current_group_node_ptr->group_node_pre_barriers.buffer_barriers.at(0)
                                                                                                                                 : nullptr,
                                                    static_cast<uint32_t>(current_group_node_ptr->group_node_pre_barriers.image_barriers.size() ),
                                                    (current_group_node_ptr->group_node_pre_barriers.image_barriers.size() > 0) ? &current_group_node_ptr->group_node_pre_barriers.image_barriers.at(0)
                                                                                                                                : nullptr);
        }

        /* 4b. Kick off a renderpass if one is used by sub-nodes */
        if (current_group_node_ptr->uses_renderpass)
        {
            /* TODO: Render area should be an intersection of per-node scissor boxes for all nodes, rounded to a mul of renderarea granularity. */
            VkRect2D render_area;

            render_area.extent.height = current_group_node_ptr->framebuffer_size[1];
            render_area.extent.width  = current_group_node_ptr->framebuffer_size[0];
            render_area.offset.x      = 0;
            render_area.offset.y      = 0;

            cmd_buffer_ptr->record_begin_render_pass(0,       /* TODO - in_n_clear_values   */
                                                     nullptr, /* TODO - in_clear_value_ptrs */
                                                     current_group_node_ptr->framebuffer_ptr,
                                                     render_area,
                                                     current_group_node_ptr->renderpass_ptr,
                                                     Anvil::SubpassContents::INLINE);
        }

        /* 4c. Record node-specific commands */
        {
            for (uint32_t n_current_node = 0;
                          n_current_node < static_cast<uint32_t>(current_group_node_ptr->graph_node_ptrs.size() );
                        ++n_current_node)
            {
                const auto& current_node_pre_barriers = current_group_node_ptr->intra_graph_node_pre_barriers.at(n_current_node);
                const auto& current_node_ptr          = current_group_node_ptr->graph_node_ptrs.at              (n_current_node);

                m_active_graph_node_ptr = current_node_ptr;
                m_active_subpass_id     = current_group_node_ptr->uses_single_subpass ? 0 : static_cast<Anvil::SubPassID>(n_current_node);

                if (current_node_pre_barriers.buffer_barriers.size() > 0 ||
                    current_node_pre_barriers.image_barriers.size () > 0)
                {
                    cmd_buffer_ptr->record_pipeline_barrier(current_node_pre_barriers.src_pipeline_stages != Anvil::PipelineStageFlagBits::NONE ? current_node_pre_barriers.src_pipeline_stages : Anvil::PipelineStageFlagBits::ALL_COMMANDS_BIT,
                                                            current_node_pre_barriers.dst_pipeline_stages != Anvil::PipelineStageFlagBits::NONE ? current_node_pre_barriers.dst_pipeline_stages : Anvil::PipelineStageFlagBits::ALL_COMMANDS_BIT,
                                                            Anvil::DependencyFlagBits::NONE,
                                                            0,       /* in_memory_barrier_count        - TODO */
                                                            nullptr, /* in_memory_barriers_ptr         - TODO */
                                                            static_cast<uint32_t>(current_node_pre_barriers.buffer_barriers.size() ),
                                                            (current_node_pre_barriers.buffer_barriers.size() > 0) ? &current_node_pre_barriers.buffer_barriers.at(0) : nullptr,
                                                            static_cast<uint32_t>(current_node_pre_barriers.image_barriers.size() ),
                                                            (current_node_pre_barriers.image_barriers.size() > 0)  ? &current_node_pre_barriers.image_barriers.at(0) : nullptr);
                }

                // Prepass-only acquisition nodes require neither command recording nor CPU submission.
                vkgl_assert(current_node_ptr->requires_gpu_side_execution() != current_node_ptr->requires_cpu_side_execution() ||
                            current_node_ptr->requires_cpu_prepass       () );

                if (current_node_ptr->requires_gpu_side_execution() )
                {
                    current_node_ptr->record_commands(cmd_buffer_ptr.get(),
                                                      current_group_node_ptr->uses_renderpass,
                                                      this   /* in_graph_callback_ptr */);
                }
                else
                if (current_node_ptr->requires_cpu_side_execution() )
                {
                    vkgl_assert(current_group_node_ptr->graph_node_ptrs.size   () == 1);
                    vkgl_assert(current_node_ptr->requires_manual_wait_sem_sync() );      /* TODO: Fence-based CPU/GPU synchro */

                    /* NOTE: Actual execution is done at submission time */
                    current_group_node_ptr->needs_post_submission_cpu_execution = true;
                }

                /* If there's an active renderpass, move to the next subpass, unless this is the last graph node. */
                if (current_group_node_ptr->uses_renderpass && !current_group_node_ptr->uses_single_subpass                          &&
                    n_current_node + 1                      != static_cast<uint32_t>(current_group_node_ptr->graph_node_ptrs.size() ))
                {
                    cmd_buffer_ptr->record_next_subpass(Anvil::SubpassContents::INLINE);
                }

                m_active_graph_node_ptr = nullptr;
            }
        }

        /* 4d. Close the renderpass at the end of the group node */
        if (current_group_node_ptr->uses_renderpass)
        {
            cmd_buffer_ptr->record_end_render_pass();
        }

        /* 4e. Inject post-barriers as necessary. */
        if ((current_group_node_ptr->group_node_post_barriers.src_pipeline_stages    != Anvil::PipelineStageFlagBits::NONE  ||
             current_group_node_ptr->group_node_post_barriers.dst_pipeline_stages    != Anvil::PipelineStageFlagBits::NONE) &&
            (current_group_node_ptr->group_node_post_barriers.buffer_barriers.size() >  0                                   ||
             current_group_node_ptr->group_node_post_barriers.image_barriers.size () >  0) )
        {
            cmd_buffer_ptr->record_pipeline_barrier(current_group_node_ptr->group_node_post_barriers.src_pipeline_stages != Anvil::PipelineStageFlagBits::NONE ? current_group_node_ptr->group_node_post_barriers.src_pipeline_stages : Anvil::PipelineStageFlagBits::ALL_COMMANDS_BIT,
                                                    current_group_node_ptr->group_node_post_barriers.dst_pipeline_stages != Anvil::PipelineStageFlagBits::NONE ? current_group_node_ptr->group_node_post_barriers.dst_pipeline_stages : Anvil::PipelineStageFlagBits::ALL_COMMANDS_BIT,
                                                    Anvil::DependencyFlagBits::NONE,
                                                    0,       /* in_memory_barrier_count        - TODO */
                                                    nullptr, /* in_memory_barriers_ptr         - TODO */
                                                    static_cast<uint32_t>(current_group_node_ptr->group_node_post_barriers.buffer_barriers.size() ),
                                                    (current_group_node_ptr->group_node_post_barriers.buffer_barriers.size() > 0) ? &current_group_node_ptr->group_node_post_barriers.buffer_barriers.at(0)
                                                                                                                                   : nullptr,
                                                    static_cast<uint32_t>(current_group_node_ptr->group_node_post_barriers.image_barriers.size() ),
                                                    (current_group_node_ptr->group_node_post_barriers.image_barriers.size() > 0) ? &current_group_node_ptr->group_node_post_barriers.image_barriers.at(0)
                                                                                                                                  : nullptr);
        }

        /* 5. Stash the submission and move on. */
        // Keep consecutive GPU passes and their external barriers in one command buffer.
        bool continue_recording = false;
        if (cmd_buffer_ptr && !current_group_node_ptr->needs_post_submission_cpu_execution &&
            n_current_group_node + 1 < in_group_nodes_ptr.size()) {
            const auto& next = in_group_nodes_ptr[n_current_group_node + 1];
            continue_recording = next->queue_family != Anvil::QueueFamilyType::UNDEFINED &&
                next->queue_ptr == current_group_node_ptr->queue_ptr;
            for (const auto node : next->graph_node_ptrs)
                continue_recording &= !node->requires_cpu_side_execution();
        }
        if (continue_recording) {
            m_active_group_node_ptr = nullptr;
            continue;
        }
        if (current_group_node_ptr->queue_family != Anvil::QueueFamilyType::UNDEFINED)
        {
            if (!cmd_buffer_ptr->stop_recording() )
            {
                vkgl_assert_fail();

                goto end;
            }
        }

        if (cmd_buffer_ptr) {
            current_submission_ptr->command_buffers_ptr.push_back(cmd_buffer_ptr.get());
            current_submission_ptr->command_buffers_owned_ptr.push_back(std::move(cmd_buffer_ptr));
        }

        out_cmd_buffer_submissions_ptr->push_back(
            std::move(current_submission_ptr)
        );

        m_active_group_node_ptr = nullptr;
    }

    /* 6. Determine wait and signal semaphores that need to be used for the submission */
    {
        // Groups recorded together refer to the same submission and retain their own resource barriers.
        for (auto& current_connection : in_src_dst_group_node_connections)
        {
            auto        src_group_node_ptr         = current_connection.first;
            const auto& dst_group_node_connections = current_connection.second;

            for (auto& current_connection_data : dst_group_node_connections)
            {
                const auto dst = current_connection_data.dst_node_ptr;
                // Prepass producers expose completion through the acquisition semaphore.
                if (src_group_node_ptr->parent_submission_ptr->command_buffers_ptr.empty() &&
                    !src_group_node_ptr->needs_post_submission_cpu_execution) continue;
                // Pipeline barriers cover dependencies between GPU commands on the same queue.
                if (!src_group_node_ptr->needs_post_submission_cpu_execution &&
                    !dst->needs_post_submission_cpu_execution && src_group_node_ptr->queue_ptr == dst->queue_ptr)
                    continue;

                auto                      sem_create_info_ptr = Anvil::SemaphoreCreateInfo::create(device_ptr);
                Anvil::SemaphoreUniquePtr sem_ptr             = Anvil::Semaphore::create          (std::move(sem_create_info_ptr) );

                current_connection_data.dst_node_ptr->parent_submission_ptr->wait_dst_stage_masks.push_back(current_connection_data.dst_pipeline_stages);
                current_connection_data.dst_node_ptr->parent_submission_ptr->wait_semaphore_ptrs.push_back (sem_ptr.get() );
                src_group_node_ptr->parent_submission_ptr->signal_semaphore_ptrs.push_back                 (sem_ptr.get() );

                inout_sem_ptr_vec.push_back(std::move(sem_ptr) );
            }
        }
    }

    result = true;
end:
    return result;
}

void OpenGL::VKFrameGraph::set_acquired_swapchain_reference_raw_ptr(OpenGL::VKSwapchainReference* in_swapchain_reference_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (in_swapchain_reference_ptr == nullptr)
    {
        anvil_assert(m_acquired_swapchain_reference_ptr != nullptr);
    }
    else
    {
        anvil_assert(m_acquired_swapchain_reference_ptr == nullptr);
    }

    m_acquired_swapchain_reference_ptr = in_swapchain_reference_ptr;
}

void OpenGL::VKFrameGraph::set_acquired_swapchain_image_index(const uint32_t& in_index)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* Sanity check: Protect against cases where acquire->present->acquire->present->.. pattern is not followed */
    if (in_index == UINT32_MAX)
    {
        vkgl_assert(m_acquired_swapchain_image_index != UINT32_MAX);
    }
    else
    {
        vkgl_assert(in_index                         >= 0                                                                    &&
                    in_index                         <  m_backend_ptr->get_swapchain_manager_ptr()->get_n_swapchain_images() );
        vkgl_assert(m_acquired_swapchain_image_index == UINT32_MAX);
    }

    m_acquired_swapchain_image_index = in_index;
}

void OpenGL::VKFrameGraph::set_bound_dynamic_blend_color_state(const float* in_data_vec4_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    memcpy(m_current_cmd_buffer_dynamic_state.bound_dynamic_blend_color_state,
           in_data_vec4_ptr,
           sizeof(float) * 4 /* vec4 */);

    m_current_cmd_buffer_dynamic_state.is_dynamic_blend_color_state_bound = true;
}

void OpenGL::VKFrameGraph::set_bound_dynamic_line_width_state(const float& in_line_width)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    m_current_cmd_buffer_dynamic_state.bound_dynamic_line_width_state    = in_line_width;
    m_current_cmd_buffer_dynamic_state.is_dynamic_line_width_state_bound = true;
}

void OpenGL::VKFrameGraph::set_bound_dynamic_scissor_state(const VkRect2D& in_scissor)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    m_current_cmd_buffer_dynamic_state.bound_dynamic_scissor_state    = in_scissor;
    m_current_cmd_buffer_dynamic_state.is_dynamic_scissor_state_bound = true;
}

void OpenGL::VKFrameGraph::set_bound_dynamic_stencil_compare_mask_back_state(const int32_t& in_value)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    m_current_cmd_buffer_dynamic_state.bound_dynamic_stencil_compare_mask_back_state    = in_value;
    m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_compare_mask_back_state_bound = true;
}

void OpenGL::VKFrameGraph::set_bound_dynamic_stencil_compare_mask_front_state(const int32_t& in_value)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    m_current_cmd_buffer_dynamic_state.bound_dynamic_stencil_compare_mask_front_state    = in_value;
    m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_compare_mask_front_state_bound = true;
}

void OpenGL::VKFrameGraph::set_bound_dynamic_stencil_reference_back_state(const int32_t& in_value)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    m_current_cmd_buffer_dynamic_state.bound_dynamic_stencil_reference_back_state    = in_value;
    m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_reference_back_state_bound = true;
}

void OpenGL::VKFrameGraph::set_bound_dynamic_stencil_reference_front_state(const int32_t& in_value)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    m_current_cmd_buffer_dynamic_state.bound_dynamic_stencil_reference_front_state    = in_value;
    m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_reference_front_state_bound = true;
}

void OpenGL::VKFrameGraph::set_bound_dynamic_stencil_write_mask_back_state(const int32_t& in_value)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    m_current_cmd_buffer_dynamic_state.bound_dynamic_stencil_write_mask_back_state    = in_value;
    m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_write_mask_back_state_bound = true;
}

void OpenGL::VKFrameGraph::set_bound_dynamic_stencil_write_mask_front_state(const int32_t& in_value)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    m_current_cmd_buffer_dynamic_state.bound_dynamic_stencil_write_mask_front_state    = in_value;
    m_current_cmd_buffer_dynamic_state.is_dynamic_stencil_write_mask_front_state_bound = true;
}

void OpenGL::VKFrameGraph::set_bound_dynamic_viewport_state(const VkViewport& in_viewport)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    m_current_cmd_buffer_dynamic_state.bound_dynamic_viewport_state    = in_viewport;
    m_current_cmd_buffer_dynamic_state.is_dynamic_viewport_state_bound = true;
}

void OpenGL::VKFrameGraph::set_bound_pipeline_id(const Anvil::PipelineID& in_pipeline_id)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    m_current_cmd_buffer_dynamic_state.bound_gfx_pipeline_id    = in_pipeline_id;
    m_current_cmd_buffer_dynamic_state.is_gfx_pipeline_id_bound = true;
}

void OpenGL::VKFrameGraph::set_swapchain_image_acquired_sem(Anvil::Semaphore* in_sem_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    if (m_swapchain_acquire_sem_ptr == nullptr)
    {
        vkgl_assert(in_sem_ptr                  != nullptr);
        vkgl_assert(m_swapchain_acquire_sem_ptr == nullptr);
    }
    else
    {
        vkgl_assert(in_sem_ptr                  == nullptr);
        vkgl_assert(m_swapchain_acquire_sem_ptr != nullptr);
    }

    m_swapchain_acquire_sem_ptr = in_sem_ptr;
    m_swapchain_acquire_wait_pending = (in_sem_ptr != nullptr);
}

void OpenGL::VKFrameGraph::split_access_mask_to_color_and_ds_access_masks(const Anvil::AccessFlags& in_access_mask,
                                                                          Anvil::AccessFlags*       out_color_aspect_access_mask_ptr,
                                                                          Anvil::AccessFlags*       out_ds_aspects_access_mask_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    Anvil::AccessFlags color_src_access_mask = in_access_mask & ~(Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_READ_BIT | Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    Anvil::AccessFlags ds_src_access_mask    = in_access_mask & ~(Anvil::AccessFlagBits::COLOR_ATTACHMENT_READ_BIT         | Anvil::AccessFlagBits::COLOR_ATTACHMENT_WRITE_BIT);

    if ((in_access_mask & Anvil::AccessFlagBits::COLOR_ATTACHMENT_READ_BIT) != 0)
    {
        ds_src_access_mask |= Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    }
    if ((in_access_mask & Anvil::AccessFlagBits::COLOR_ATTACHMENT_WRITE_BIT) != 0)
    {
        ds_src_access_mask |= Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    }

    if ((in_access_mask & Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_READ_BIT) != 0)
    {
        color_src_access_mask |= Anvil::AccessFlagBits::COLOR_ATTACHMENT_READ_BIT;
    }
    if ((in_access_mask & Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_WRITE_BIT) != 0)
    {
        color_src_access_mask |= Anvil::AccessFlagBits::COLOR_ATTACHMENT_WRITE_BIT;
    }

    *out_color_aspect_access_mask_ptr = color_src_access_mask;
    *out_ds_aspects_access_mask_ptr   = ds_src_access_mask;
}

bool OpenGL::VKFrameGraph::submit_command_buffers(const std::vector<CommandBufferSubmissionUniquePtr>& in_cmd_buffer_submissions_ptr,
                                                  Anvil::Fence*                                        in_opt_wait_fence_ptr,
                                                  std::vector<Anvil::SemaphoreUniquePtr>&              inout_sem_ptr_vec)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    const uint32_t n_submissions = static_cast<uint32_t>(in_cmd_buffer_submissions_ptr.size() );
    bool           result        = false;

    /* Submissions are arranged in execution order. GPU is still free to interleave the work chunks of course, but the order
     * is important for CPU group nodes.
     */
    for (uint32_t n_submission = 0;
                  n_submission < n_submissions;
                ++n_submission)
    {
        Anvil::SemaphoreUniquePtr cpu_submission_sem_ptr;
        const auto&               current_submission_ptr = in_cmd_buffer_submissions_ptr.at(n_submission);
        const bool                is_last_submission     = ((n_submission + 1) == n_submissions);

        if (!current_submission_ptr->command_buffers_ptr.empty() &&
            !current_submission_ptr->parent_group_node_ptr->needs_post_submission_cpu_execution)
        {
            const auto batch_end = SubmissionBatch::end(n_submission, n_submissions, [&](size_t index) {
                const auto& item = in_cmd_buffer_submissions_ptr[index];
                return SubmissionBatch::Shape{item->parent_group_node_ptr->queue_ptr,
                    !item->command_buffers_ptr.empty(), item->parent_group_node_ptr->needs_post_submission_cpu_execution,
                    !item->wait_semaphore_ptrs.empty(), !item->signal_semaphore_ptrs.empty()};
            });
            std::vector<Anvil::CommandBufferBase*> commands;
            commands.reserve(batch_end - n_submission);
            for (size_t index = n_submission; index < batch_end; ++index)
                commands.insert(commands.end(), in_cmd_buffer_submissions_ptr[index]->command_buffers_ptr.begin(),
                    in_cmd_buffer_submissions_ptr[index]->command_buffers_ptr.end());
            const auto& last = in_cmd_buffer_submissions_ptr[batch_end - 1];
            auto info = Anvil::SubmitInfo::create(static_cast<uint32_t>(commands.size()), commands.data(),
                static_cast<uint32_t>(last->signal_semaphore_ptrs.size()), last->signal_semaphore_ptrs.data(),
                static_cast<uint32_t>(current_submission_ptr->wait_semaphore_ptrs.size()), current_submission_ptr->wait_semaphore_ptrs.data(),
                current_submission_ptr->wait_dst_stage_masks.data(), false, batch_end == n_submissions ? in_opt_wait_fence_ptr : nullptr);
            if (!current_submission_ptr->parent_group_node_ptr->queue_ptr->submit(info)) return false;
            ++m_profile_submit_count;
            n_submission = static_cast<uint32_t>(batch_end - 1);
            continue;
        }

        if (current_submission_ptr->command_buffers_ptr.size() != 0)
        {
            vkgl_assert(current_submission_ptr->parent_group_node_ptr->queue_ptr != nullptr);
            vkgl_assert(current_submission_ptr->command_buffers_ptr.size()       == 1); /* todo - works for now */

            if (current_submission_ptr->parent_group_node_ptr->needs_post_submission_cpu_execution                    &&
                current_submission_ptr->parent_group_node_ptr->graph_node_ptrs.at(0)->requires_manual_wait_sem_sync() )
            {
                /* This node will also be doing a CPU-based operation that needs to wait on a sem! Spawn a temporary sem which
                 * will also be signaled once this submission finishes GPU-side, and use it as a wait sem for the node's purposes.
                 */
                auto create_info_ptr = Anvil::SemaphoreCreateInfo::create(m_backend_ptr->get_device_ptr() );
                auto signal_sem_ptrs = current_submission_ptr->signal_semaphore_ptrs;

                cpu_submission_sem_ptr = Anvil::Semaphore::create(std::move(create_info_ptr) );
                vkgl_assert(cpu_submission_sem_ptr != nullptr);

                signal_sem_ptrs.push_back(cpu_submission_sem_ptr.get() );

                /* Follow with actual submission. */
                Anvil::SubmitInfo submit_info = Anvil::SubmitInfo::create(current_submission_ptr->command_buffers_ptr.at(0),
                                                                          static_cast<uint32_t>(signal_sem_ptrs.size() ),
                                                                          (signal_sem_ptrs.size() > 0) ? &signal_sem_ptrs.at(0) : nullptr,
                                                                          static_cast<uint32_t>(current_submission_ptr->wait_semaphore_ptrs.size() ),
                                                                          (current_submission_ptr->wait_semaphore_ptrs.size() > 0)   ? &current_submission_ptr->wait_semaphore_ptrs.at (0) : nullptr,
                                                                          (current_submission_ptr->wait_semaphore_ptrs.size() > 0)   ? &current_submission_ptr->wait_dst_stage_masks.at(0) : nullptr,
                                                                          false, /* in_should_block */
                                                                          nullptr);

                if (!current_submission_ptr->parent_group_node_ptr->queue_ptr->submit(submit_info)) return false;
                ++m_profile_submit_count;
            }
            else
            {
                /* Just do the submit directly. */
                Anvil::SubmitInfo submit_info = Anvil::SubmitInfo::create(current_submission_ptr->command_buffers_ptr.at(0),
                                                                          static_cast<uint32_t>(current_submission_ptr->signal_semaphore_ptrs.size() ),
                                                                          (current_submission_ptr->signal_semaphore_ptrs.size() > 0) ? &current_submission_ptr->signal_semaphore_ptrs.at(0) : nullptr,
                                                                          static_cast<uint32_t>(current_submission_ptr->wait_semaphore_ptrs.size() ),
                                                                          (current_submission_ptr->wait_semaphore_ptrs.size() > 0)   ? &current_submission_ptr->wait_semaphore_ptrs.at (0) : nullptr,
                                                                          (current_submission_ptr->wait_semaphore_ptrs.size() > 0)   ? &current_submission_ptr->wait_dst_stage_masks.at(0) : nullptr,
                                                                          false, /* in_should_block */
                                                                          (is_last_submission) ? in_opt_wait_fence_ptr : nullptr);

                if (!current_submission_ptr->parent_group_node_ptr->queue_ptr->submit(submit_info)) return false;
                ++m_profile_submit_count;
            }
        }

        if (current_submission_ptr->parent_group_node_ptr->needs_post_submission_cpu_execution)
        {
            vkgl_assert(current_submission_ptr->parent_group_node_ptr->graph_node_ptrs.size() == 1);

            auto cpu_graph_node_ptr = current_submission_ptr->parent_group_node_ptr->graph_node_ptrs.at(0);
            vkgl_assert(cpu_graph_node_ptr != nullptr);

            const bool should_update_internal_wait_sem_list = cpu_graph_node_ptr->requires_manual_wait_sem_sync();

            if (should_update_internal_wait_sem_list)
            {
                if (cpu_submission_sem_ptr == nullptr)
                {
                    const uint32_t n_wait_sems = static_cast<uint32_t>(current_submission_ptr->wait_semaphore_ptrs.size() );

                    m_wait_sem_stage_masks_for_current_cpu_node.resize(n_wait_sems);
                    m_wait_sem_vec_for_current_cpu_node.resize        (n_wait_sems);

                    if (n_wait_sems > 0)
                    {
                        vkgl_assert(current_submission_ptr->wait_semaphore_ptrs.size() == current_submission_ptr->wait_dst_stage_masks.size() );

                        memcpy(&m_wait_sem_stage_masks_for_current_cpu_node.at (0),
                               &current_submission_ptr->wait_dst_stage_masks.at(0),
                               sizeof(Anvil::PipelineStageFlags) * n_wait_sems);

                        memcpy(&m_wait_sem_vec_for_current_cpu_node.at       (0),
                              &current_submission_ptr->wait_semaphore_ptrs.at(0),
                               sizeof(Anvil::Semaphore*) * n_wait_sems);
                    }
                }
                else
                {
                    /* Need to use temporary sem instead. */
                    vkgl_assert(cpu_submission_sem_ptr != nullptr);

                    m_wait_sem_stage_masks_for_current_cpu_node.resize(1, Anvil::PipelineStageFlagBits::NONE);
                    m_wait_sem_vec_for_current_cpu_node.resize        (1, cpu_submission_sem_ptr.get() );

                    for (const auto& current_wait_sem_stage : current_submission_ptr->wait_dst_stage_masks)
                    {
                        m_wait_sem_stage_masks_for_current_cpu_node.at(0) |= current_wait_sem_stage;
                    }
                }
            }
            else
            {
                /* TODO: This path requires a fence synchronization between this block and the preceding one (where the actual submission is done) !
                 *       It's not currently implemented.
                 */
                vkgl_not_implemented();
            }
            cpu_graph_node_ptr->execute_cpu_side(this);

            if (should_update_internal_wait_sem_list)
            {
                m_wait_sem_vec_for_current_cpu_node.clear();
            }
        }

        if (cpu_submission_sem_ptr != nullptr)
        {
            inout_sem_ptr_vec.push_back(std::move(cpu_submission_sem_ptr) );
        }
    }

    // A final CPU presentation node does not submit a command buffer. Attach the
    // completion fence to a queue marker after presentation in that case.
    if (in_opt_wait_fence_ptr && n_submissions &&
        (in_cmd_buffer_submissions_ptr.back()->command_buffers_ptr.empty() ||
         in_cmd_buffer_submissions_ptr.back()->parent_group_node_ptr->needs_post_submission_cpu_execution))
    {
        auto marker = Anvil::SubmitInfo::create(static_cast<Anvil::CommandBufferBase*>(nullptr),
                                               0, nullptr, 0, nullptr, nullptr, false,
                                               in_opt_wait_fence_ptr);
        auto queue = m_present_queue_ptr ? m_present_queue_ptr : m_backend_ptr->get_device_ptr()->get_universal_queue(0);
        if (!queue->submit(marker)) return false;
        ++m_profile_submit_count;
    }
    result = true;
end:
    return result;
}
