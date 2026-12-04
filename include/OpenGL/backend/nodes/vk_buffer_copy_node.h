#ifndef VKGL_VK_BUFFER_COPY_NODE_H
#define VKGL_VK_BUFFER_COPY_NODE_H

#include "OpenGL/backend/vk_frame_graph_node.h"
#include "Anvil/include/wrappers/command_buffer.h"
#include "Anvil/include/wrappers/buffer.h"

namespace OpenGL { namespace VKNodes {
class BufferCopy : public IVKFrameGraphNode {
public:
    BufferCopy(VKBufferReferenceUniquePtr source, VKBufferReferenceUniquePtr destination,
               std::unique_ptr<CopyBufferSubDataCommand> command)
        : m_source(std::move(source)), m_destination(std::move(destination)), m_command(std::move(command)) {
        m_info.inputs.emplace_back(m_source.get(), m_command->read_offset, m_command->size,
            Anvil::PipelineStageFlagBits::TRANSFER_BIT, Anvil::AccessFlagBits::TRANSFER_READ_BIT);
        m_info.inputs.emplace_back(m_destination.get(), m_command->write_offset, m_command->size,
            Anvil::PipelineStageFlagBits::TRANSFER_BIT, Anvil::AccessFlagBits::TRANSFER_WRITE_BIT);
        m_info.outputs.push_back(m_info.inputs.back());
    }
    void record_commands(Anvil::CommandBufferBase* cmd, const bool& inside, IVKFrameGraphNodeCallback*) const override {
        vkgl_assert(!inside);
        Anvil::BufferCopy region = {};
        region.src_offset = m_command->read_offset;
        region.dst_offset = m_command->write_offset;
        region.size = m_command->size;
        cmd->record_copy_buffer(m_source->get_payload().buffer_ptr, m_destination->get_payload().buffer_ptr, 1, &region);
    }
    const VKFrameGraphNodeInfo* get_info_ptr() const override { return &m_info; }
    FrameGraphNodeType get_type() const override { return FrameGraphNodeType::Buffer_Copy; }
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
    VKBufferReferenceUniquePtr m_source, m_destination;
    std::unique_ptr<CopyBufferSubDataCommand> m_command;
    VKFrameGraphNodeInfo m_info;
};
}}
#endif
