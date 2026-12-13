#ifndef VKGL_VK_DEPTH_MIPMAP_H
#define VKGL_VK_DEPTH_MIPMAP_H

#include "Anvil/include/misc/types.h"
#include <memory>
#include <vector>

namespace OpenGL {
class DepthMipmapPipeline {
public:
    static std::shared_ptr<DepthMipmapPipeline> create(const Anvil::BaseDevice* device, VkFormat format);
    ~DepthMipmapPipeline();
    VkDevice device = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptor_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
};

class DepthMipmapDraw {
public:
    DepthMipmapDraw(std::shared_ptr<DepthMipmapPipeline> pipeline, Anvil::Image* image, uint32_t base, uint32_t last);
    ~DepthMipmapDraw();
    bool valid() const { return m_valid; }
    void record(VkCommandBuffer command) const;
private:
    std::shared_ptr<DepthMipmapPipeline> m_pipeline;
    Anvil::Image* m_image;
    uint32_t m_base;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    std::vector<VkImageView> m_views;
    std::vector<VkFramebuffer> m_framebuffers;
    std::vector<VkDescriptorSet> m_sets;
    bool m_valid = false;
};
}
#endif
