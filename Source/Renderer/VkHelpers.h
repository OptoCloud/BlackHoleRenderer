#pragma once

// Renderer/VkHelpers.h - the small Vulkan sequences every pass needs, written once.

#include <vulkan/vulkan.h>

#include <cstdint>

namespace bhr {

// Layout transition / access change of one single-mip, single-layer image (synchronization2).
void CmdImageBarrier(VkCommandBuffer cmd, VkImage image,
                     VkImageLayout oldLayout, VkImageLayout newLayout,
                     VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                     VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess,
                     VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT);

// A global memory barrier (synchronization2): writes in `srcStage` visible to `dstStage`.
void CmdMemoryBarrier(VkCommandBuffer cmd,
                      VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                      VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess);

// The common case: one compute pass's writes visible to the next pass's reads and writes.
inline void CmdComputeBarrier(VkCommandBuffer cmd)
{
    CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
}

// Write a small uniform buffer (<= 65536 bytes, size a multiple of 4) IN the command
// buffer: a barrier after every earlier read of it (earlier frames still in flight
// included), vkCmdUpdateBuffer, then a barrier before any later read. A host
// memcpy into a mapped UBO instead races with frames in flight that still read the
// old contents. The buffer needs VK_BUFFER_USAGE_TRANSFER_DST_BIT.
void CmdUpdateUniform(VkCommandBuffer cmd, VkBuffer buffer, const void* data, uint32_t size);

// A one-shot command buffer on its own transient pool: BeginOneShot returns it ready to
// record; EndOneShot ends it, submits, waits for it and frees the pool. EndOneShot returns
// false (and logs) if any Vulkan call failed, e.g. after a device loss: the caller must
// then not use whatever the commands were meant to produce. BeginOneShot throws
// std::runtime_error if the pool or the buffer cannot be created.
struct OneShot
{
    VkDevice        device = VK_NULL_HANDLE;
    VkQueue         queue  = VK_NULL_HANDLE;
    VkCommandPool   pool   = VK_NULL_HANDLE;
    VkCommandBuffer cmd    = VK_NULL_HANDLE;
};
OneShot BeginOneShot(VkDevice device, VkQueue queue, uint32_t queueFamily);
bool    EndOneShot(OneShot& shot);

// Descriptor writes for one buffer / one image binding (the info must outlive the update).
inline VkWriteDescriptorSet MakeBufferWrite(VkDescriptorSet set, uint32_t binding, VkDescriptorType type,
                                            const VkDescriptorBufferInfo* info)
{
    VkWriteDescriptorSet w{};
    w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet          = set;
    w.dstBinding      = binding;
    w.descriptorCount = 1;
    w.descriptorType  = type;
    w.pBufferInfo     = info;
    return w;
}

inline VkWriteDescriptorSet MakeImageWrite(VkDescriptorSet set, uint32_t binding, VkDescriptorType type,
                                           const VkDescriptorImageInfo* info)
{
    VkWriteDescriptorSet w{};
    w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet          = set;
    w.dstBinding      = binding;
    w.descriptorCount = 1;
    w.descriptorType  = type;
    w.pImageInfo      = info;
    return w;
}

} // namespace bhr
