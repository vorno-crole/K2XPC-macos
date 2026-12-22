// macOS: conditional rendering without VK_EXT_conditional_rendering (docs/MACOS.md, "Conditional rendering"). On Windows the GPU skips the draws
// of a light whose volume no pixel passed (gpu/state.cpp, conditional()). MoltenVK lacks the extension, and waiting for the pixel count on
// the CPU instead stalled the GPU about three times a frame in a mission (spikes of 120-170 ms). Here the draws under such a condition
// become indirect draws whose instance count a small compute shader sets from the count: the GPU decides, and nobody waits.
#include "predicate.h"
#include "../gpu/vk.h"
#include <cstring>

namespace kz_mac {
static const uint32_t spirv[] =
#include "mac_predicate.inc"
;
static VkPipeline pipe; static VkPipelineLayout layout; static VkDescriptorSetLayout set_layout; static VkDescriptorPool pool_; static VkDescriptorSet set;
static VkBuffer bound_predicates, bound_ring;
static void setup(VkBuffer predicates, VkBuffer ring, VkDeviceSize ring_size) {
    using rsx::vk;
    if (!pipe) {
        VkDescriptorSetLayoutBinding b[2]{}; for (uint32_t i = 0; i < 2; i++) { b[i].binding = i; b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; b[i].descriptorCount = 1; b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT; }
        VkDescriptorSetLayoutCreateInfo sl{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO }; sl.bindingCount = 2; sl.pBindings = b; vkCreateDescriptorSetLayout(vk.dev, &sl, nullptr, &set_layout);
        VkPushConstantRange pr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, 12 }; VkPipelineLayoutCreateInfo pl{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO }; pl.setLayoutCount = 1; pl.pSetLayouts = &set_layout; pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &pr;
        vkCreatePipelineLayout(vk.dev, &pl, nullptr, &layout);
        VkShaderModuleCreateInfo mi{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO }; mi.codeSize = sizeof spirv; mi.pCode = spirv; VkShaderModule m; vkCreateShaderModule(vk.dev, &mi, nullptr, &m);
        VkComputePipelineCreateInfo ci{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO }; ci.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO }; ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module = m; ci.stage.pName = "main"; ci.layout = layout;
        vkCreateComputePipelines(vk.dev, VK_NULL_HANDLE, 1, &ci, nullptr, &pipe); vkDestroyShaderModule(vk.dev, m, nullptr);
        VkDescriptorPoolSize ps{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 }; VkDescriptorPoolCreateInfo dp{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO }; dp.maxSets = 1; dp.poolSizeCount = 1; dp.pPoolSizes = &ps; vkCreateDescriptorPool(vk.dev, &dp, nullptr, &pool_);
        VkDescriptorSetAllocateInfo ai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO }; ai.descriptorPool = pool_; ai.descriptorSetCount = 1; ai.pSetLayouts = &set_layout; vkAllocateDescriptorSets(vk.dev, &ai, &set);
    }
    if (bound_predicates != predicates || bound_ring != ring) { // both are made once and kept
        VkDescriptorBufferInfo bi[2] = { { predicates, 0, VK_WHOLE_SIZE }, { ring, 0, ring_size } }; VkWriteDescriptorSet w[2]{};
        for (uint32_t i = 0; i < 2; i++) { w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = set; w[i].dstBinding = i; w[i].descriptorCount = 1; w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[i].pBufferInfo = &bi[i]; }
        vkUpdateDescriptorSets(rsx::vk.dev, 2, w, 0, nullptr); bound_predicates = predicates; bound_ring = ring;
    }
}
void predicate_resolve(VkCommandBuffer cb, VkQueryPool qp, uint32_t slot, VkBuffer predicates, uint32_t word, VkBuffer ring, VkDeviceSize ring_size, uint32_t first, uint32_t records) {
    setup(predicates, ring, ring_size);
    vkCmdCopyQueryPoolResults(cb, qp, slot, 1, predicates, (VkDeviceSize)word * 4, 4, VK_QUERY_RESULT_WAIT_BIT);
    VkMemoryBarrier m{ VK_STRUCTURE_TYPE_MEMORY_BARRIER }; m.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; m.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &m, 0, nullptr, 0, nullptr);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe); vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
    const uint32_t push[3] = { word, first / 4, records }; vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, push);
    vkCmdDispatch(cb, (records + 63) / 64, 1, 1);
    m.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; m.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0, 1, &m, 0, nullptr, 0, nullptr);
}
}
