#ifndef VKGL_VK_READ_PIXELS_NODE_H
#define VKGL_VK_READ_PIXELS_NODE_H

#include "OpenGL/backend/nodes/vk_blit_node.h"
#include "Anvil/include/misc/buffer_create_info.h"
#include "Anvil/include/wrappers/buffer.h"

namespace OpenGL { namespace VKNodes {
class ReadPixels : public IVKFrameGraphNode {
public:
    ReadPixels(const IContextObjectManagers* frontend, IBackend* backend,
               std::unique_ptr<ReadPixelsCommand> command)
        : m_backend(backend), m_command(std::move(command)) {
        const auto state = frontend->get_state_manager_ptr()->get_state(m_command->state->get_payload().time_marker);
        const auto& read = state->read_framebuffer_proxy_reference_ptr->get_payload();
        const auto fb = frontend->get_framebuffer_manager_ptr()->get_framebuffer_state(read.id, &read.time_marker);
        const bool depth = m_command->format == PixelFormat::Depth_Component;
        m_aspect = depth ? Anvil::ImageAspectFlagBits::DEPTH_BIT : Anvil::ImageAspectFlagBits::COLOR_BIT;
        m_window = read.id == 0;
        if (!m_window) {
            const FramebufferAttachmentPointState* attachment = &fb->depth_attachment;
            if (!depth) {
                const auto index = uint32_t(fb->read_buffer) - uint32_t(ReadBuffer::Color_Attachment0);
                if (index >= fb->color_attachments.size()) return;
                attachment = &fb->color_attachments[index];
            }
            const auto ref = attachment->texture_reference_ptr ? attachment->texture_reference_ptr.get() : attachment->renderbuffer_reference_ptr.get();
            if (!ref) return;
            const auto& payload = ref->get_payload();
            m_image = backend->get_image_manager_ptr()->acquire_object(payload.id, payload.object_creation_time, payload.time_marker);
            if (!m_image) return;
            m_mip = attachment->texture_reference_ptr ? attachment->texture_level : 0;
            m_layer = attachment->texture_reference_ptr ? attachment->texture_layer : 0;
            Anvil::ImageSubresourceRange range = {m_aspect, m_mip, 1, m_layer, 1};
            m_info.inputs.emplace_back(m_image.get(), range, m_aspect, Anvil::ImageLayout::GENERAL,
                Anvil::PipelineStageFlagBits::TRANSFER_BIT, Anvil::AccessFlagBits::TRANSFER_READ_BIT, UINT32_MAX);
        } else {
            m_info.inputs.emplace_back(static_cast<VKSwapchainReference*>(nullptr), m_aspect,
                depth ? Anvil::ImageLayout::UNKNOWN : Anvil::ImageLayout::GENERAL,
                depth ? Anvil::ImageLayout::GENERAL : Anvil::ImageLayout::UNKNOWN,
                Anvil::PipelineStageFlagBits::TRANSFER_BIT, Anvil::AccessFlagBits::TRANSFER_READ_BIT, UINT32_MAX);
        }
        auto info = Anvil::BufferCreateInfo::create_alloc(backend->get_device_ptr(), m_command->width * m_command->height * 16,
            Anvil::QueueFamilyFlagBits::GRAPHICS_BIT, Anvil::SharingMode::EXCLUSIVE,
            Anvil::BufferCreateFlagBits::NONE, Anvil::BufferUsageFlagBits::TRANSFER_DST_BIT,
            Anvil::MemoryFeatureFlagBits::HOST_COHERENT_BIT | Anvil::MemoryFeatureFlagBits::MAPPABLE_BIT);
        m_staging = std::shared_ptr<Anvil::Buffer>(Anvil::Buffer::create(std::move(info)).release());
        m_command->result->staging = m_staging;
    }
    void record_commands(Anvil::CommandBufferBase* cmd, const bool& inside, IVKFrameGraphNodeCallback* callback) const override {
        vkgl_assert(!inside);
        if (!m_staging) return;
        auto image = m_image ? m_image->get_payload().image_ptr : nullptr;
        if (m_window) {
            const auto swap = callback->get_acquired_swapchain_reference_raw_ptr();
            const auto index = callback->get_acquired_swapchain_image_index();
            image = m_aspect == Anvil::ImageAspectFlagBits::COLOR_BIT ? swap->get_payload().swapchain_ptr->get_image(index) :
                m_backend->get_swapchain_manager_ptr()->get_ds_image(swap->get_payload().time_marker, index);
        }
        if (!image) return;
        const auto info = image->get_create_info_ptr();
        const auto width = std::max(1u, info->get_base_mip_width() >> m_mip);
        const auto height = std::max(1u, info->get_base_mip_height() >> m_mip);
        if (m_command->x < 0 || m_command->y < 0 || uint64_t(m_command->x) + m_command->width > width ||
            uint64_t(m_command->y) + m_command->height > height || info->get_sample_count() != Anvil::SampleCountFlagBits::_1_BIT) return;
        uint32_t size = 0;
        switch (info->get_format()) {
            case Anvil::Format::D16_UNORM: case Anvil::Format::D16_UNORM_S8_UINT: size = 2; break;
            case Anvil::Format::D32_SFLOAT: case Anvil::Format::D32_SFLOAT_S8_UINT:
            case Anvil::Format::D24_UNORM_S8_UINT: case Anvil::Format::X8_D24_UNORM_PACK32:
            case Anvil::Format::R8G8B8A8_UNORM: case Anvil::Format::R8G8B8A8_SRGB:
            case Anvil::Format::B8G8R8A8_UNORM: case Anvil::Format::B8G8R8A8_SRGB: size = 4; break;
            default: return;
        }
        Anvil::BufferImageCopy copy = {};
        copy.image_subresource = {m_aspect, m_mip, m_layer, 1};
        copy.image_offset = {m_command->x, m_window ? int32_t(height - m_command->y - m_command->height) : m_command->y, 0};
        copy.image_extent = {uint32_t(m_command->width), uint32_t(m_command->height), 1};
        cmd->record_copy_image_to_buffer(image, Anvil::ImageLayout::GENERAL, m_staging.get(), 1, &copy);
        m_command->result->format = uint32_t(info->get_format());
        m_command->result->texel_size = size;
        m_command->result->flip_rows = m_window;
    }
    const VKFrameGraphNodeInfo* get_info_ptr() const override { return &m_info; }
    FrameGraphNodeType get_type() const override { return FrameGraphNodeType::Read_Pixels; }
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
    IBackend* m_backend;
    std::unique_ptr<ReadPixelsCommand> m_command;
    VKImageReferenceUniquePtr m_image;
    std::shared_ptr<Anvil::Buffer> m_staging;
    Anvil::ImageAspectFlagBits m_aspect;
    uint32_t m_mip = 0, m_layer = 0;
    bool m_window = false;
    VKFrameGraphNodeInfo m_info;
};
}}
#endif
