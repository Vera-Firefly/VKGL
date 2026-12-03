#ifndef VKGL_VK_IMAGE_UPLOAD_NODE_H
#define VKGL_VK_IMAGE_UPLOAD_NODE_H

#include "OpenGL/backend/vk_frame_graph_node.h"
#include "Anvil/include/misc/buffer_create_info.h"
#include "Anvil/include/wrappers/buffer.h"
#include "Anvil/include/wrappers/command_buffer.h"
#include "Anvil/include/wrappers/image.h"
#include "Anvil/include/wrappers/device.h"

namespace OpenGL { namespace VKNodes {
    class ImageUpload : public IVKFrameGraphNode {
    public:
        ImageUpload(const Anvil::BaseDevice* device, VKImageReferenceUniquePtr image,
                    std::unique_ptr<UploadTexture2DCommand> upload)
            :m_device(device), m_image(std::move(image)), m_upload(std::move(upload)) {
            auto range = m_image->get_payload().image_ptr->get_subresource_range();
            m_info.inputs.emplace_back(m_image.get(), range, range.aspect_mask,
                Anvil::ImageLayout::TRANSFER_DST_OPTIMAL, Anvil::PipelineStageFlagBits::TRANSFER_BIT,
                Anvil::AccessFlagBits::TRANSFER_WRITE_BIT, UINT32_MAX);
            m_info.outputs = m_info.inputs;
        }

        const std::vector<uint8_t>& get_upload_bytes() const { return m_upload->bytes; }
        void set_staging(std::shared_ptr<Anvil::Buffer> buffer, VkDeviceSize offset) {
            m_staging = std::move(buffer);
            m_staging_offset = offset;
            std::vector<uint8_t>().swap(m_upload->bytes);
        }
        void do_cpu_prepass(IVKFrameGraphNodeCallback*) override { vkgl_assert_fail(); }
        void record_commands(Anvil::CommandBufferBase* command, const bool& inside,
                              IVKFrameGraphNodeCallback*) const override {
            vkgl_assert(!inside);
            if (!m_staging) return;
            Anvil::BufferImageCopy copy = {};
            copy.buffer_offset = m_staging_offset;
            copy.image_subresource.aspect_mask = Anvil::ImageAspectFlagBits::COLOR_BIT;
            copy.image_subresource.mip_level = m_upload->level;
            copy.image_subresource.layer_count = 1;
            copy.image_offset = {m_upload->x, m_upload->y, 0};
            copy.image_extent = {m_upload->width, m_upload->height, 1};
            command->record_copy_buffer_to_image(m_staging.get(), m_image->get_payload().image_ptr,
                Anvil::ImageLayout::TRANSFER_DST_OPTIMAL, 1, &copy);
        }
        const VKFrameGraphNodeInfo* get_info_ptr() const override { return &m_info; }
        FrameGraphNodeType get_type() const override { return FrameGraphNodeType::Image_Upload; }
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
        void get_gl_context_state(const ContextState**, const GLContextStateBindingReferences**) const override { vkgl_assert_fail(); }
        void execute_cpu_side(IVKFrameGraphNodeCallback*) override { vkgl_assert_fail(); }
    private:
        const Anvil::BaseDevice* m_device;
        VKImageReferenceUniquePtr m_image;
        // Keep the frontend storage snapshot and staging allocation until GPU completion.
        std::unique_ptr<UploadTexture2DCommand> m_upload;
        std::shared_ptr<Anvil::Buffer> m_staging;
        VkDeviceSize m_staging_offset = 0;
        VKFrameGraphNodeInfo m_info;
    };
} }

#endif
