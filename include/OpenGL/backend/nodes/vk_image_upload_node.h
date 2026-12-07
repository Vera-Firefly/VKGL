#ifndef VKGL_VK_IMAGE_UPLOAD_NODE_H
#define VKGL_VK_IMAGE_UPLOAD_NODE_H

#include "OpenGL/backend/vk_frame_graph_node.h"
#include "OpenGL/texture_upload.h"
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
            if (!m_upload->bytes.empty()) m_copies.push_back(make_copy(*m_upload, 0));
        }

        bool append(ImageUpload& next) {
            if (m_image->get_payload().image_ptr != next.m_image->get_payload().image_ptr) return false;
            if (m_copies.size() + next.m_copies.size() > 256) return false;
            for (const auto& copy : m_copies)
                for (const auto& other : next.m_copies)
                    if (copy.image_subresource.mip_level == other.image_subresource.mip_level &&
                        copy.image_subresource.base_array_layer == other.image_subresource.base_array_layer &&
                        copy.image_offset.x < int64_t(other.image_offset.x) + other.image_extent.width &&
                        other.image_offset.x < int64_t(copy.image_offset.x) + copy.image_extent.width &&
                        copy.image_offset.y < int64_t(other.image_offset.y) + other.image_extent.height &&
                        other.image_offset.y < int64_t(copy.image_offset.y) + copy.image_extent.height &&
                        copy.image_offset.z < int64_t(other.image_offset.z) + other.image_extent.depth &&
                        other.image_offset.z < int64_t(copy.image_offset.z) + copy.image_extent.depth)
                        return false;
            size_t offset;
            if (!TextureUpload::staging_offset(m_upload->bytes.size(), offset) ||
                next.m_upload->bytes.size() > m_upload->bytes.max_size() - offset) return false;
            m_upload->bytes.resize(offset + next.m_upload->bytes.size());
            if (!next.m_upload->bytes.empty())
                memcpy(m_upload->bytes.data() + offset, next.m_upload->bytes.data(), next.m_upload->bytes.size());
            for (auto copy : next.m_copies) {
                copy.buffer_offset += offset;
                m_copies.push_back(copy);
            }
            std::vector<uint8_t>().swap(next.m_upload->bytes);
            m_uploads.push_back(std::move(next.m_upload));
            return true;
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
            auto copies = m_copies;
            for (auto& copy : copies) copy.buffer_offset += m_staging_offset;
            command->record_copy_buffer_to_image(m_staging.get(), m_image->get_payload().image_ptr,
                Anvil::ImageLayout::TRANSFER_DST_OPTIMAL, static_cast<uint32_t>(copies.size()), copies.data());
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
        static Anvil::BufferImageCopy make_copy(const UploadTexture2DCommand& upload, VkDeviceSize offset) {
            Anvil::BufferImageCopy copy = {};
            copy.buffer_offset = offset;
            copy.image_subresource.aspect_mask = Anvil::ImageAspectFlagBits::COLOR_BIT;
            copy.image_subresource.mip_level = upload.level;
            copy.image_subresource.layer_count = 1;
            copy.image_subresource.base_array_layer = upload.layer;
            copy.image_offset = {upload.x, upload.y, upload.z};
            copy.image_extent = {upload.width, upload.height, upload.depth};
            return copy;
        }
        const Anvil::BaseDevice* m_device;
        VKImageReferenceUniquePtr m_image;
        // Keep the frontend storage snapshot and staging allocation until GPU completion.
        std::unique_ptr<UploadTexture2DCommand> m_upload;
        std::vector<std::unique_ptr<UploadTexture2DCommand>> m_uploads;
        std::vector<Anvil::BufferImageCopy> m_copies;
        std::shared_ptr<Anvil::Buffer> m_staging;
        VkDeviceSize m_staging_offset = 0;
        VKFrameGraphNodeInfo m_info;
    };
} }

#endif
