#include "OpenGL/backend/vk_depth_mipmap.h"
#include "Anvil/include/misc/glsl_to_spirv.h"
#include "Anvil/include/misc/image_create_info.h"
#include "Anvil/include/wrappers/device.h"
#include "Anvil/include/wrappers/image.h"
#include <algorithm>
#include <cstring>

using namespace Anvil::Vulkan;

std::shared_ptr<OpenGL::DepthMipmapPipeline> OpenGL::DepthMipmapPipeline::create(const Anvil::BaseDevice* device, VkFormat format)
{
    auto result = std::make_shared<DepthMipmapPipeline>();
    result->device = device->get_device_vk();
    const char* sources[] = {
        "#version 450\nvoid main() { vec2 p=vec2((gl_VertexIndex<<1)&2,gl_VertexIndex&2); gl_Position=vec4(p*2.-1.,0.,1.); }",
        "#version 450\nlayout(set=0,binding=0) uniform sampler2D sourceDepth;\n"
        "void main() { ivec2 p=ivec2(gl_FragCoord.xy)*2; ivec2 hi=textureSize(sourceDepth,0)-1;"
        "gl_FragDepth=(texelFetch(sourceDepth,min(p,hi),0).r+texelFetch(sourceDepth,min(p+ivec2(1,0),hi),0).r+"
        "texelFetch(sourceDepth,min(p+ivec2(0,1),hi),0).r+texelFetch(sourceDepth,min(p+ivec2(1,1),hi),0).r)*0.25; }"
    };
    VkShaderModule modules[2] = {};
    bool compiled = true;
    for (unsigned i = 0; i < 2; ++i) {
        auto compiler = Anvil::GLSLShaderToSPIRVGenerator::create(device,
            Anvil::GLSLShaderToSPIRVGenerator::MODE_USE_SPECIFIED_SOURCE, sources[i],
            i == 0 ? Anvil::ShaderStage::VERTEX : Anvil::ShaderStage::FRAGMENT);
        const auto bytes = compiler->get_spirv_blob();
        const auto size = compiler->get_spirv_blob_size();
        if (!bytes || !size) { compiled = false; break; }
        std::vector<uint32_t> words(size / 4);
        std::memcpy(words.data(), bytes, size);
        VkShaderModuleCreateInfo info = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = size; info.pCode = words.data();
        if (vkCreateShaderModule(result->device, &info, nullptr, &modules[i]) != VK_SUCCESS) { compiled = false; break; }
    }
    auto build = [&] {
        VkDescriptorSetLayoutBinding binding = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo descriptors = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        descriptors.bindingCount = 1; descriptors.pBindings = &binding;
        if (vkCreateDescriptorSetLayout(result->device, &descriptors, nullptr, &result->descriptor_layout) != VK_SUCCESS) return false;
        VkPipelineLayoutCreateInfo layout = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = 1; layout.pSetLayouts = &result->descriptor_layout;
        if (vkCreatePipelineLayout(result->device, &layout, nullptr, &result->layout) != VK_SUCCESS) return false;
        VkSamplerCreateInfo sampler = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sampler.magFilter = sampler.minFilter = VK_FILTER_NEAREST;
        sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(result->device, &sampler, nullptr, &result->sampler) != VK_SUCCESS) return false;
        VkAttachmentDescription attachment = {};
        attachment.format = format; attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = attachment.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
        VkAttachmentReference depth = {0, VK_IMAGE_LAYOUT_GENERAL};
        VkSubpassDescription subpass = {};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; subpass.pDepthStencilAttachment = &depth;
        VkRenderPassCreateInfo pass = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        pass.attachmentCount = 1; pass.pAttachments = &attachment; pass.subpassCount = 1; pass.pSubpasses = &subpass;
        if (vkCreateRenderPass(result->device, &pass, nullptr, &result->render_pass) != VK_SUCCESS) return false;
        VkPipelineShaderStageCreateInfo stages[2] = {};
        for (unsigned i = 0; i < 2; ++i) {
            stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[i].stage = i == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[i].module = modules[i]; stages[i].pName = "main";
        }
        VkPipelineVertexInputStateCreateInfo vertex = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL; raster.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo multisample = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = ds.depthWriteEnable = VK_TRUE; ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
        VkPipelineColorBlendStateCreateInfo blend = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = 2; dynamic.pDynamicStates = dynamic_states;
        VkGraphicsPipelineCreateInfo pipeline = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipeline.stageCount = 2; pipeline.pStages = stages; pipeline.pVertexInputState = &vertex;
        pipeline.pInputAssemblyState = &assembly; pipeline.pViewportState = &viewport;
        pipeline.pRasterizationState = &raster; pipeline.pMultisampleState = &multisample;
        pipeline.pDepthStencilState = &ds; pipeline.pColorBlendState = &blend; pipeline.pDynamicState = &dynamic;
        pipeline.layout = result->layout; pipeline.renderPass = result->render_pass;
        return vkCreateGraphicsPipelines(result->device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &result->pipeline) == VK_SUCCESS;
    };
    const bool ready = compiled && build();
    for (auto module : modules) if (module) vkDestroyShaderModule(result->device, module, nullptr);
    return ready ? result : nullptr;
}

OpenGL::DepthMipmapPipeline::~DepthMipmapPipeline()
{
    if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
    if (render_pass) vkDestroyRenderPass(device, render_pass, nullptr);
    if (sampler) vkDestroySampler(device, sampler, nullptr);
    if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
    if (descriptor_layout) vkDestroyDescriptorSetLayout(device, descriptor_layout, nullptr);
}

OpenGL::DepthMipmapDraw::DepthMipmapDraw(std::shared_ptr<DepthMipmapPipeline> pipeline, Anvil::Image* image, uint32_t base, uint32_t last)
    :m_pipeline(std::move(pipeline)), m_image(image), m_base(base)
{
    const auto device = m_pipeline->device;
    const auto info = image->get_create_info_ptr();
    const uint32_t count = last - base;
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count};
    VkDescriptorPoolCreateInfo pool = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = count; pool.poolSizeCount = 1; pool.pPoolSizes = &size;
    if (vkCreateDescriptorPool(device, &pool, nullptr, &m_pool) != VK_SUCCESS) return;
    std::vector<VkDescriptorSetLayout> layouts(count, m_pipeline->descriptor_layout);
    m_sets.resize(count);
    VkDescriptorSetAllocateInfo allocate = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = m_pool; allocate.descriptorSetCount = count; allocate.pSetLayouts = layouts.data();
    if (vkAllocateDescriptorSets(device, &allocate, m_sets.data()) != VK_SUCCESS) return;
    for (uint32_t level = base; level <= last; ++level) {
        VkImageViewCreateInfo view = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = image->get_image(); view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = static_cast<VkFormat>(info->get_format());
        view.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, level, 1, 0, 1};
        VkImageView handle = VK_NULL_HANDLE;
        if (vkCreateImageView(device, &view, nullptr, &handle) != VK_SUCCESS) return;
        m_views.push_back(handle);
        if (level == base) continue;
        VkFramebufferCreateInfo framebuffer = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        framebuffer.renderPass = m_pipeline->render_pass; framebuffer.attachmentCount = 1; framebuffer.pAttachments = &m_views.back();
        framebuffer.width = std::max(1u, info->get_base_mip_width() >> level);
        framebuffer.height = std::max(1u, info->get_base_mip_height() >> level); framebuffer.layers = 1;
        VkFramebuffer target = VK_NULL_HANDLE;
        if (vkCreateFramebuffer(device, &framebuffer, nullptr, &target) != VK_SUCCESS) return;
        m_framebuffers.push_back(target);
        VkDescriptorImageInfo source = {m_pipeline->sampler, m_views[m_views.size()-2], VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = m_sets[level-base-1]; write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &source;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    }
    m_valid = true;
}

OpenGL::DepthMipmapDraw::~DepthMipmapDraw()
{
    for (auto framebuffer : m_framebuffers) vkDestroyFramebuffer(m_pipeline->device, framebuffer, nullptr);
    if (m_pool) vkDestroyDescriptorPool(m_pipeline->device, m_pool, nullptr);
    for (auto view : m_views) vkDestroyImageView(m_pipeline->device, view, nullptr);
}

void OpenGL::DepthMipmapDraw::record(VkCommandBuffer command) const
{
    const auto info = m_image->get_create_info_ptr();
    for (uint32_t i = 0; i < m_framebuffers.size(); ++i) {
        const auto level = m_base + i + 1;
        if (i) {
            VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barrier.oldLayout = barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = m_image->get_image(); barrier.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, level-1, 1, 0, 1};
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        }
        VkRenderPassBeginInfo pass = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        pass.renderPass = m_pipeline->render_pass; pass.framebuffer = m_framebuffers[i];
        pass.renderArea.extent = {std::max(1u, info->get_base_mip_width() >> level), std::max(1u, info->get_base_mip_height() >> level)};
        vkCmdBeginRenderPass(command, &pass, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline->pipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline->layout, 0, 1, &m_sets[i], 0, nullptr);
        VkViewport viewport = {0, 0, float(pass.renderArea.extent.width), float(pass.renderArea.extent.height), 0, 1};
        vkCmdSetViewport(command, 0, 1, &viewport); vkCmdSetScissor(command, 0, 1, &pass.renderArea);
        vkCmdDraw(command, 3, 1, 0, 0);
        vkCmdEndRenderPass(command);
    }
}
