#ifndef VKGL_VK_MIPMAP_NODE_H
#define VKGL_VK_MIPMAP_NODE_H

#include "OpenGL/backend/vk_frame_graph_node.h"
#include "OpenGL/backend/vk_depth_mipmap.h"
#include "Anvil/include/misc/image_create_info.h"
#include "Anvil/include/wrappers/command_buffer.h"
#include "Anvil/include/wrappers/image.h"

namespace OpenGL { namespace VKNodes {
class Mipmap : public IVKFrameGraphNode {
public:
    explicit Mipmap(std::unique_ptr<GenerateMipmapCommand> command) : m_command(std::move(command)) {
        auto range = m_command->image->get_payload().image_ptr->get_subresource_range();
        range.base_mip_level = m_command->base;
        range.level_count = m_command->last - m_command->base + 1;
        const auto stages = m_command->depth_draw
            ? Anvil::PipelineStageFlagBits::FRAGMENT_SHADER_BIT | Anvil::PipelineStageFlagBits::EARLY_FRAGMENT_TESTS_BIT | Anvil::PipelineStageFlagBits::LATE_FRAGMENT_TESTS_BIT
            : Anvil::PipelineStageFlagBits::TRANSFER_BIT;
        const auto access = m_command->depth_draw
            ? Anvil::AccessFlagBits::SHADER_READ_BIT | Anvil::AccessFlagBits::DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
            : Anvil::AccessFlagBits::TRANSFER_READ_BIT | Anvil::AccessFlagBits::TRANSFER_WRITE_BIT;
        m_info.inputs.emplace_back(m_command->image.get(), range, range.aspect_mask, Anvil::ImageLayout::GENERAL,
            stages, access, UINT32_MAX);
        m_info.outputs = m_info.inputs;
    }
    void record_commands(Anvil::CommandBufferBase* cmd, const bool& inside, IVKFrameGraphNodeCallback*) const override {
        vkgl_assert(!inside);
        if (m_command->depth_draw) {
            m_command->depth_draw->record(cmd->get_command_buffer());
            return;
        }
        auto image = m_command->image->get_payload().image_ptr;
        const auto info = image->get_create_info_ptr();
        const auto aspect = image->has_aspects(Anvil::ImageAspectFlagBits::DEPTH_BIT)
            ? Anvil::ImageAspectFlagBits::DEPTH_BIT : Anvil::ImageAspectFlagBits::COLOR_BIT;
        for (uint32_t level = m_command->base + 1; level <= m_command->last; ++level) {
            if (level > m_command->base + 1) {
                Anvil::MemoryBarrier barrier(Anvil::AccessFlagBits::TRANSFER_WRITE_BIT, Anvil::AccessFlagBits::TRANSFER_READ_BIT);
                cmd->record_pipeline_barrier(Anvil::PipelineStageFlagBits::TRANSFER_BIT, Anvil::PipelineStageFlagBits::TRANSFER_BIT,
                    Anvil::DependencyFlagBits::NONE, 1, &barrier, 0, nullptr, 0, nullptr);
            }
            Anvil::ImageBlit region = {};
            region.src_subresource = {aspect, level - 1, 0, 1};
            region.dst_subresource = {aspect, level, 0, 1};
            region.src_offsets[1] = {int32_t(std::max(1u, info->get_base_mip_width() >> (level - 1))),
                int32_t(std::max(1u, info->get_base_mip_height() >> (level - 1))), 1};
            region.dst_offsets[1] = {int32_t(std::max(1u, info->get_base_mip_width() >> level)),
                int32_t(std::max(1u, info->get_base_mip_height() >> level)), 1};
            cmd->record_blit_image(image, Anvil::ImageLayout::GENERAL, image, Anvil::ImageLayout::GENERAL, 1, &region,
                m_command->linear ? Anvil::Filter::LINEAR : Anvil::Filter::NEAREST);
        }
    }
    const VKFrameGraphNodeInfo* get_info_ptr() const override { return &m_info; }
    FrameGraphNodeType get_type() const override { return FrameGraphNodeType::Mipmap; }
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
    std::unique_ptr<GenerateMipmapCommand> m_command;
    VKFrameGraphNodeInfo m_info;
};
}}
#endif
