#pragma once

#include <vulkan/vulkan.h>
#include <vector>

namespace bhr {

class Device;
class VulkanContext;

class Swapchain
{
public:
    Swapchain();
    ~Swapchain();

    // Off = present without waiting for the monitor's refresh (IMMEDIATE, else
    // MAILBOX, else FIFO). Used in VR, where the headset compositor paces the
    // frame and a second wait on the desktop monitor would only cost frames.
    // Takes effect at the next Init/Recreate.
    void SetVSync(bool on) { m_vsync = on; }

    void Init(VulkanContext& context, Device& device, uint32_t width, uint32_t height);
    void Shutdown(VkDevice device);
    void Recreate(VulkanContext& context, Device& device, uint32_t width, uint32_t height);

    VkSwapchainKHR GetSwapchain() const { return m_swapchain; }
    VkFormat       GetFormat() const { return m_format; }
    VkExtent2D     GetExtent() const { return m_extent; }
    uint32_t       ImageCount() const { return static_cast<uint32_t>(m_images.size()); }
    VkImage        GetImage(uint32_t index) const { return m_images[index]; }
    VkImageView    GetImageView(uint32_t index) const { return m_imageViews[index]; }
    // The semaphore a submit signals and vkQueuePresentKHR waits on for image
    // `index`. One per swapchain IMAGE, not per frame slot: presentation holds it
    // until that image is acquired again, which a frame-slot semaphore cannot know.
    VkSemaphore    GetPresentSemaphore(uint32_t index) const { return m_presentSemaphores[index]; }

    Swapchain(const Swapchain&) = delete;
    Swapchain& operator=(const Swapchain&) = delete;

private:
    void CreateImageViews(VkDevice device);
    void DestroyImageViews(VkDevice device);

    VkSwapchainKHR         m_swapchain = VK_NULL_HANDLE;
    VkFormat               m_format    = VK_FORMAT_UNDEFINED;
    VkExtent2D             m_extent    = {0, 0};
    bool                   m_vsync     = true;
    std::vector<VkImage>     m_images;
    std::vector<VkImageView> m_imageViews;
    std::vector<VkSemaphore> m_presentSemaphores;
};

} // namespace bhr
