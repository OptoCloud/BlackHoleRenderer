#include "VkHelpers.h"

#include "Utils/Log.h"

#include <stdexcept>

namespace bhr {

void CmdImageBarrier(VkCommandBuffer cmd, VkImage image,
                     VkImageLayout oldLayout, VkImageLayout newLayout,
                     VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                     VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess,
                     VkImageAspectFlags aspect)
{
    VkImageMemoryBarrier2 barrier{};
    barrier.sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask  = srcStage;
    barrier.srcAccessMask = srcAccess;
    barrier.dstStageMask  = dstStage;
    barrier.dstAccessMask = dstAccess;
    barrier.oldLayout     = oldLayout;
    barrier.newLayout     = newLayout;
    barrier.image         = image;
    barrier.subresourceRange.aspectMask = aspect;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;

    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers    = &barrier;
    vkCmdPipelineBarrier2(cmd, &dep);
}

void CmdMemoryBarrier(VkCommandBuffer cmd,
                      VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                      VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
    VkMemoryBarrier2 mb{};
    mb.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    mb.srcStageMask  = srcStage;
    mb.srcAccessMask = srcAccess;
    mb.dstStageMask  = dstStage;
    mb.dstAccessMask = dstAccess;

    VkDependencyInfo dep{};
    dep.sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers    = &mb;
    vkCmdPipelineBarrier2(cmd, &dep);
}

void CmdUpdateUniform(VkCommandBuffer cmd, VkBuffer buffer, const void* data, uint32_t size)
{
    VkBufferMemoryBarrier2 b{};
    b.sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.buffer              = buffer;
    b.offset              = 0;
    b.size                = VK_WHOLE_SIZE;
    VkDependencyInfo dep{};
    dep.sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.bufferMemoryBarrierCount = 1;
    dep.pBufferMemoryBarriers    = &b;

    // Earlier reads (any stage, any earlier submission) before the write.
    b.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.srcAccessMask = VK_ACCESS_2_UNIFORM_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT;
    b.dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier2(cmd, &dep);

    vkCmdUpdateBuffer(cmd, buffer, 0, size, data);

    // The write before later reads.
    b.srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_UNIFORM_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT;
    vkCmdPipelineBarrier2(cmd, &dep);
}

OneShot BeginOneShot(VkDevice device, VkQueue queue, uint32_t queueFamily)
{
    OneShot s;
    s.device = device;
    s.queue  = queue;
    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pci.queueFamilyIndex = queueFamily;
    if (vkCreateCommandPool(device, &pci, nullptr, &s.pool) != VK_SUCCESS)
        throw std::runtime_error("BeginOneShot: vkCreateCommandPool failed");
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = s.pool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkAllocateCommandBuffers(device, &ai, &s.cmd) != VK_SUCCESS || vkBeginCommandBuffer(s.cmd, &bi) != VK_SUCCESS)
    {
        vkDestroyCommandPool(device, s.pool, nullptr);
        throw std::runtime_error("BeginOneShot: could not start a command buffer");
    }
    return s;
}

bool EndOneShot(OneShot& s)
{
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1; si.pCommandBuffers = &s.cmd;
    const bool ok = vkEndCommandBuffer(s.cmd) == VK_SUCCESS
                 && vkQueueSubmit(s.queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS
                 && vkQueueWaitIdle(s.queue) == VK_SUCCESS;
    if (!ok)
        LOG_ERROR("A one-shot GPU submission failed (device lost?)");
    vkDestroyCommandPool(s.device, s.pool, nullptr);
    s.pool = VK_NULL_HANDLE;
    s.cmd  = VK_NULL_HANDLE;
    return ok;
}

} // namespace bhr
