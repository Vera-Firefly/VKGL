#ifndef VKGL_VK_BLIT_NODE_H
#define VKGL_VK_BLIT_NODE_H

#include "OpenGL/backend/vk_frame_graph_node.h"
#include "OpenGL/backend/vk_commands.h"
#include "OpenGL/frontend/gl_framebuffer_manager.h"
#include "OpenGL/frontend/gl_state_manager.h"
#include "OpenGL/blit_geometry.h"
#include "Anvil/include/misc/image_create_info.h"
#include "Anvil/include/wrappers/command_buffer.h"
#include "Anvil/include/wrappers/device.h"
#include "Anvil/include/wrappers/image.h"
#include "Anvil/include/wrappers/swapchain.h"

namespace OpenGL { namespace VKNodes {
class Blit : public IVKFrameGraphNode {
    struct Target {
        VKImageReferenceUniquePtr reference;
        uint32_t mip = 0, layer = 0;
        bool window = false;
        Anvil::ImageAspectFlagBits aspect;
    };
    struct Transfer { Target source, destination; };
public:
    Blit(const IContextObjectManagers* frontend, IBackend* backend,
         std::unique_ptr<CopyTexSubImage2DCommand> command)
        : m_backend(backend), m_copy(std::move(command)), m_scissor(false) {
        const int32_t source[] = {m_copy->x, m_copy->y, int32_t(int64_t(m_copy->x) + m_copy->width), int32_t(int64_t(m_copy->y) + m_copy->height)};
        const int32_t destination[] = {m_copy->xoffset, m_copy->yoffset,
            m_copy->xoffset + m_copy->width, m_copy->yoffset + m_copy->height};
        m_command.reset(new BlitFramebufferCommand(std::move(m_copy->state), source, destination, 0, BlitFilter::Nearest));
        const auto state = frontend->get_state_manager_ptr()->get_state(m_command->state->get_payload().time_marker);
        const auto& read = state->read_framebuffer_proxy_reference_ptr->get_payload();
        const auto fb = frontend->get_framebuffer_manager_ptr()->get_framebuffer_state(read.id, &read.time_marker);
        Transfer transfer;
        const auto& payload = m_copy->texture_reference_ptr->get_payload();
        transfer.destination.reference = backend->get_image_manager_ptr()->acquire_object(payload.id, payload.object_creation_time, payload.time_marker);
        if (!transfer.destination.reference) return;
        auto aspect = transfer.destination.reference->get_payload().image_ptr->get_subresource_range().aspect_mask;
        transfer.destination.aspect = (aspect & Anvil::ImageAspectFlagBits::DEPTH_BIT) != 0 ?
            Anvil::ImageAspectFlagBits::DEPTH_BIT : Anvil::ImageAspectFlagBits::COLOR_BIT;
        transfer.destination.mip = m_copy->level;
        const FramebufferAttachmentPointState* attachment = nullptr;
        if (read.id) {
            if (transfer.destination.aspect == Anvil::ImageAspectFlagBits::DEPTH_BIT) attachment = &fb->depth_attachment;
            else {
                const auto index = uint32_t(fb->read_buffer) - uint32_t(ReadBuffer::Color_Attachment0);
                if (fb->read_buffer == ReadBuffer::None || index >= fb->color_attachments.size()) return;
                attachment = &fb->color_attachments[index];
            }
        }
        if (!target(attachment, transfer.destination.aspect, transfer.source)) return;
        append_io(transfer.source, false); append_io(transfer.destination, true);
        m_transfers.push_back(std::move(transfer));
    }
    Blit(const IContextObjectManagers* frontend, IBackend* backend,
         std::unique_ptr<BlitFramebufferCommand> command)
        : m_backend(backend), m_command(std::move(command)) {
        const auto state = frontend->get_state_manager_ptr()->get_state(m_command->state->get_payload().time_marker);
        m_scissor = state->is_scissor_test_enabled;
        std::copy(state->scissor_box, state->scissor_box + 4, m_box);
        const auto& read = state->read_framebuffer_proxy_reference_ptr->get_payload();
        const auto& draw = state->draw_framebuffer_proxy_reference_ptr->get_payload();
        auto fb = frontend->get_framebuffer_manager_ptr();
        const auto src = fb->get_framebuffer_state(read.id, &read.time_marker);
        const auto dst = fb->get_framebuffer_state(draw.id, &draw.time_marker);
        if (m_command->mask & BLIT_MASK_BIT_COLOR_BUFFER) {
            const auto index = uint32_t(src->read_buffer) - uint32_t(ReadBuffer::Color_Attachment0);
            if (src->read_buffer != ReadBuffer::None && (!read.id || index < src->color_attachments.size())) {
                for (auto buffer : dst->draw_buffer_per_color_output) {
                    if (buffer == DrawBuffer::None) continue;
                    const auto output = uint32_t(buffer) - uint32_t(DrawBuffer::Color_Attachment0);
                    if (draw.id && output >= dst->color_attachments.size()) continue;
                    add(read.id ? &src->color_attachments[index] : nullptr,
                        draw.id ? &dst->color_attachments[output] : nullptr, Anvil::ImageAspectFlagBits::COLOR_BIT);
                }
            }
        }
        if (m_command->mask & BLIT_MASK_BIT_DEPTH_BUFFER)
            add(read.id ? &src->depth_attachment : nullptr, draw.id ? &dst->depth_attachment : nullptr, Anvil::ImageAspectFlagBits::DEPTH_BIT);
        if (m_command->mask & BLIT_MASK_BIT_STENCIL_BUFFER)
            add(read.id ? &src->stencil_attachment : nullptr, draw.id ? &dst->stencil_attachment : nullptr, Anvil::ImageAspectFlagBits::STENCIL_BIT);
    }
    void record_commands(Anvil::CommandBufferBase* cmd, const bool& inside, IVKFrameGraphNodeCallback* callback) const override {
        vkgl_assert(!inside);
        for (const auto& transfer : m_transfers) {
            auto src = image(transfer.source, callback), dst = image(transfer.destination, callback);
            if (!src || !dst) continue;
            const auto si = src->get_create_info_ptr(), di = dst->get_create_info_ptr();
            double sx0 = m_command->source[0], sy0 = m_command->source[1], sx1 = m_command->source[2], sy1 = m_command->source[3];
            double dx0 = m_command->destination[0], dy0 = m_command->destination[1], dx1 = m_command->destination[2], dy1 = m_command->destination[3];
            const int32_t sw = std::max(1u, si->get_base_mip_width() >> transfer.source.mip);
            const int32_t sh = std::max(1u, si->get_base_mip_height() >> transfer.source.mip);
            const int32_t dw = std::max(1u, di->get_base_mip_width() >> transfer.destination.mip);
            const int32_t dh = std::max(1u, di->get_base_mip_height() >> transfer.destination.mip);
            if (!BlitGeometry::clip_axis(sx0, sx1, dx0, dx1, sw, dw, m_scissor, m_box[0], m_box[2]) ||
                !BlitGeometry::clip_axis(sy0, sy1, dy0, dy1, sh, dh, m_scissor, m_box[1], m_box[3])) continue;
            if (transfer.source.window) { sy0 = sh - sy0; sy1 = sh - sy1; }
            if (transfer.destination.window) { dy0 = dh - dy0; dy1 = dh - dy1; }
            Anvil::ImageBlit region = {};
            region.src_subresource = {transfer.source.aspect, transfer.source.mip, transfer.source.layer, 1};
            region.dst_subresource = {transfer.destination.aspect, transfer.destination.mip, transfer.destination.layer, 1};
            region.src_offsets[0] = {int32_t(sx0), int32_t(sy0), 0}; region.src_offsets[1] = {int32_t(sx1), int32_t(sy1), 1};
            region.dst_offsets[0] = {int32_t(dx0), int32_t(dy0), 0}; region.dst_offsets[1] = {int32_t(dx1), int32_t(dy1), 1};
            const bool same_format = si->get_format() == di->get_format();
            const bool single_sample = si->get_sample_count() == Anvil::SampleCountFlagBits::_1_BIT && di->get_sample_count() == Anvil::SampleCountFlagBits::_1_BIT;
            if (!single_sample) { report_unsupported(); continue; }
            if (same_format && sx1 - sx0 == dx1 - dx0 && sy1 - sy0 == dy1 - dy0) {
                Anvil::ImageCopy copy = {};
                copy.src_subresource = region.src_subresource; copy.dst_subresource = region.dst_subresource;
                copy.src_offset = {int32_t(std::min(sx0, sx1)), int32_t(std::min(sy0, sy1)), 0};
                copy.dst_offset = {int32_t(std::min(dx0, dx1)), int32_t(std::min(dy0, dy1)), 0};
                copy.extent = {uint32_t(std::abs(sx1 - sx0)), uint32_t(std::abs(sy1 - sy0)), 1};
                cmd->record_copy_image(src, Anvil::ImageLayout::GENERAL, dst, Anvil::ImageLayout::GENERAL, 1, &copy);
            } else {
                const auto sp = m_backend->get_device_ptr()->get_physical_device_format_properties(si->get_format());
                const auto dp = m_backend->get_device_ptr()->get_physical_device_format_properties(di->get_format());
                const bool linear = m_command->filter == BlitFilter::Linear;
                if ((sp.optimal_tiling_capabilities & Anvil::FormatFeatureFlagBits::BLIT_SRC_BIT) == 0 ||
                    (dp.optimal_tiling_capabilities & Anvil::FormatFeatureFlagBits::BLIT_DST_BIT) == 0 ||
                    (linear && (sp.optimal_tiling_capabilities & Anvil::FormatFeatureFlagBits::SAMPLED_IMAGE_FILTER_LINEAR_BIT) == 0) ||
                    (transfer.source.aspect != Anvil::ImageAspectFlagBits::COLOR_BIT && !same_format)) { report_unsupported(); continue; }
                cmd->record_blit_image(src, Anvil::ImageLayout::GENERAL, dst, Anvil::ImageLayout::GENERAL, 1, &region,
                                      linear ? Anvil::Filter::LINEAR : Anvil::Filter::NEAREST);
            }
        }
    }
    const VKFrameGraphNodeInfo* get_info_ptr() const override { return &m_info; }
    FrameGraphNodeType get_type() const override { return FrameGraphNodeType::Blit; }
    RenderpassSupportScope get_renderpass_support_scope() const override { return RenderpassSupportScope::Not_Supported; }
    bool requires_cpu_prepass() const override { return false; }
    bool requires_gpu_side_execution() const override { return true; }
    bool requires_cpu_side_execution() const override { return false; }
    bool requires_manual_wait_sem_sync() const override { return false; }
    bool supports_primary_command_buffers() const override { return true; }
    bool supports_secondary_command_buffers() const override { return false; }
    void get_supported_queue_families(uint32_t* count, const Anvil::QueueFamilyFlagBits** families) const override {
        static const Anvil::QueueFamilyFlagBits graphics[] = {Anvil::QueueFamilyFlagBits::GRAPHICS_BIT};
        *count = 1; *families = graphics;
    }
    void do_cpu_prepass(IVKFrameGraphNodeCallback*) override { vkgl_assert_fail(); }
    void execute_cpu_side(IVKFrameGraphNodeCallback*) override { vkgl_assert_fail(); }
    void get_gl_context_state(const ContextState**, const GLContextStateBindingReferences**) const override { vkgl_assert_fail(); }
private:
    bool target(const FramebufferAttachmentPointState* attachment, Anvil::ImageAspectFlagBits aspect, Target& result) {
        result.window = attachment == nullptr; result.aspect = aspect;
        if (!attachment) return true;
        const auto reference = attachment->texture_reference_ptr ? attachment->texture_reference_ptr.get() : attachment->renderbuffer_reference_ptr.get();
        if (!reference) return false;
        const auto& payload = reference->get_payload();
        result.reference = m_backend->get_image_manager_ptr()->acquire_object(payload.id, payload.object_creation_time, payload.time_marker);
        result.mip = attachment->texture_reference_ptr ? attachment->texture_level : 0;
        result.layer = attachment->texture_reference_ptr ? attachment->texture_layer : 0;
        return bool(result.reference);
    }
    void add(const FramebufferAttachmentPointState* src, const FramebufferAttachmentPointState* dst, Anvil::ImageAspectFlagBits aspect) {
        Transfer transfer;
        if (!target(src, aspect, transfer.source) || !target(dst, aspect, transfer.destination)) return;
        append_io(transfer.source, false); append_io(transfer.destination, true);
        m_transfers.push_back(std::move(transfer));
    }
    void append_io(const Target& target, bool write) {
        const auto access = write ? Anvil::AccessFlagBits::TRANSFER_WRITE_BIT : Anvil::AccessFlagBits::TRANSFER_READ_BIT;
        NodeIO io;
        if (target.window) {
            io = NodeIO(static_cast<VKSwapchainReference*>(nullptr), target.aspect,
                target.aspect == Anvil::ImageAspectFlagBits::COLOR_BIT ? Anvil::ImageLayout::GENERAL : Anvil::ImageLayout::UNKNOWN,
                target.aspect != Anvil::ImageAspectFlagBits::COLOR_BIT ? Anvil::ImageLayout::GENERAL : Anvil::ImageLayout::UNKNOWN,
                Anvil::PipelineStageFlagBits::TRANSFER_BIT, access, UINT32_MAX);
        } else {
            Anvil::ImageSubresourceRange range = {target.aspect, target.mip, 1, target.layer, 1};
            io = NodeIO(target.reference.get(), range, target.aspect, Anvil::ImageLayout::GENERAL,
                        Anvil::PipelineStageFlagBits::TRANSFER_BIT, access, UINT32_MAX);
        }
        m_info.inputs.push_back(io);
        if (write) m_info.outputs.push_back(io);
    }
    Anvil::Image* image(const Target& target, IVKFrameGraphNodeCallback* callback) const {
        if (!target.window) return target.reference->get_payload().image_ptr;
        auto swap = callback->get_acquired_swapchain_reference_raw_ptr();
        const auto index = callback->get_acquired_swapchain_image_index();
        return target.aspect == Anvil::ImageAspectFlagBits::COLOR_BIT ? swap->get_payload().swapchain_ptr->get_image(index) :
            m_backend->get_swapchain_manager_ptr()->get_ds_image(swap->get_payload().time_marker, index);
    }
    static void report_unsupported() {
        static bool reported = false;
        if (!reported) { fprintf(stderr, "[VKGL blit] unsupported image format or sample count\n"); reported = true; }
    }
    IBackend* m_backend;
    std::unique_ptr<BlitFramebufferCommand> m_command;
    std::unique_ptr<CopyTexSubImage2DCommand> m_copy;
    std::vector<Transfer> m_transfers;
    VKFrameGraphNodeInfo m_info;
    bool m_scissor;
    int32_t m_box[4];
};
}}
#endif
