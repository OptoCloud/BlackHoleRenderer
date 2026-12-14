#include "FrameResources.h"

#include <stdexcept>

namespace bhr {

FrameResources::FrameResources() = default;
FrameResources::~FrameResources() = default;

void FrameResources::Init(VkDevice device, uint32_t queueFamily)
{
    for (auto& frame : m_frames)
    {
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = queueFamily;
        vkCreateCommandPool(device, &poolInfo, nullptr, &frame.commandPool);

        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool = frame.commandPool;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;
        vkAllocateCommandBuffers(device, &allocInfo, &frame.commandBuffer);

        VkSemaphoreCreateInfo semInfo{};
        semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        vkCreateSemaphore(device, &semInfo, nullptr, &frame.imageAvailable);

        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        vkCreateFence(device, &fenceInfo, nullptr, &frame.inFlight);
    }
}

void FrameResources::Shutdown(VkDevice device)
{
    for (auto& frame : m_frames)
    {
        if (frame.inFlight)       vkDestroyFence(device, frame.inFlight, nullptr);
        if (frame.imageAvailable) vkDestroySemaphore(device, frame.imageAvailable, nullptr);
        if (frame.commandPool)    vkDestroyCommandPool(device, frame.commandPool, nullptr);
        frame = {};
    }
}

} // namespace bhr
