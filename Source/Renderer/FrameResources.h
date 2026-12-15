#pragma once

#include <vulkan/vulkan.h>
#include <array>

namespace bhr {

constexpr uint32_t FRAMES_IN_FLIGHT = 3;

struct PerFrameData
{
    VkCommandPool   commandPool   = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    VkSemaphore     imageAvailable = VK_NULL_HANDLE;
    // (The submit -> present semaphore is per swapchain image: Swapchain::GetPresentSemaphore.)
    VkFence         inFlight       = VK_NULL_HANDLE;
};

class FrameResources
{
public:
    FrameResources();
    ~FrameResources();

    void Init(VkDevice device, uint32_t queueFamily);
    void Shutdown(VkDevice device);

    PerFrameData&       Current()       { return m_frames[m_currentFrame]; }
    const PerFrameData& Current() const { return m_frames[m_currentFrame]; }
    void          Advance() { m_currentFrame = (m_currentFrame + 1) % FRAMES_IN_FLIGHT; }
    uint32_t      FrameIndex() const { return m_currentFrame; }

    FrameResources(const FrameResources&) = delete;
    FrameResources& operator=(const FrameResources&) = delete;

private:
    std::array<PerFrameData, FRAMES_IN_FLIGHT> m_frames{};
    uint32_t m_currentFrame = 0;
};

} // namespace bhr
