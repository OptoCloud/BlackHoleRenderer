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

    // The 8-bit sRGB pair, the historical swapchain and the fallback of every other.
    static constexpr VkSurfaceFormatKHR kSdr8{VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};

    // `surface`: the format / colour space pair to ask for (the surface must list it); when it
    // is missing the builder falls back to kSdr8 (GetFormat / GetColorSpace say what it got).
    void Init(VulkanContext& context, Device& device, uint32_t width, uint32_t height,
              VkSurfaceFormatKHR surface = kSdr8);
    void Shutdown(VkDevice device);
    void Recreate(VulkanContext& context, Device& device, uint32_t width, uint32_t height,
                  VkSurfaceFormatKHR surface = kSdr8);

    VkSwapchainKHR GetSwapchain() const { return m_swapchain; }
    VkFormat       GetFormat() const { return m_format; }
    VkColorSpaceKHR GetColorSpace() const { return m_colorSpace; }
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
    VkColorSpaceKHR        m_colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkExtent2D             m_extent    = {0, 0};
    bool                   m_vsync     = true;
    std::vector<VkImage>     m_images;
    std::vector<VkImageView> m_imageViews;
    std::vector<VkSemaphore> m_presentSemaphores;
};

} // namespace bhr
