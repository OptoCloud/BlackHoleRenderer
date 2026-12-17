#include "Swapchain.h"
#include "Device.h"
#include "VulkanContext.h"
#include "Utils/Log.h"

#include <VkBootstrap.h>
#include <algorithm>
#include <stdexcept>

namespace bhr {

Swapchain::Swapchain() = default;

Swapchain::~Swapchain() = default;

void Swapchain::Init(VulkanContext& context, Device& device, uint32_t width, uint32_t height,
                     VkSurfaceFormatKHR surface)
{
    // Hard cap the render/display resolution. Every downstream render target
    // (storage images, tonemap, post) is sized from
    // this extent, so capping here bounds all of them - an 8192^2 frame with the
    // debug layers is already ~3 GB of buffers; nothing should exceed it.
    constexpr uint32_t kMaxRenderDim = 8192;
    width  = std::min(width,  kMaxRenderDim);
    height = std::min(height, kMaxRenderDim);

    vkb::SwapchainBuilder builder{device.GetPhysicalDevice(), device.GetDevice(), context.GetSurface()};

    if (m_vsync)
        builder.set_desired_present_mode(VK_PRESENT_MODE_FIFO_KHR);
    else
        builder.set_desired_present_mode(VK_PRESENT_MODE_IMMEDIATE_KHR)
               .add_fallback_present_mode(VK_PRESENT_MODE_MAILBOX_KHR)
               .add_fallback_present_mode(VK_PRESENT_MODE_FIFO_KHR);

    auto swapRet = builder
        .set_desired_format(surface)
        .add_fallback_format(kSdr8)
        .set_desired_extent(width, height)
        .set_image_usage_flags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)
        .build();

    if (!swapRet)
        throw std::runtime_error("Failed to create swapchain: " + swapRet.error().message());

    auto vkbSwap = swapRet.value();
    m_swapchain = vkbSwap.swapchain;
    m_format = vkbSwap.image_format;
    m_colorSpace = vkbSwap.color_space;
    m_extent = vkbSwap.extent;
    m_images = vkbSwap.get_images().value();

    CreateImageViews(device.GetDevice());

    m_presentSemaphores.resize(m_images.size(), VK_NULL_HANDLE);
    for (auto& sem : m_presentSemaphores)
    {
        VkSemaphoreCreateInfo semInfo{};
        semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        if (vkCreateSemaphore(device.GetDevice(), &semInfo, nullptr, &sem) != VK_SUCCESS)
            throw std::runtime_error("Failed to create swapchain present semaphore");
    }

    LOG_INFO("Swapchain created: {}x{}, {} images, format {}, colour space {}", m_extent.width, m_extent.height,
             m_images.size(), static_cast<int>(m_format), static_cast<int>(m_colorSpace));
}

void Swapchain::Shutdown(VkDevice device)
{
    DestroyImageViews(device);
    for (auto sem : m_presentSemaphores)
        if (sem != VK_NULL_HANDLE)
            vkDestroySemaphore(device, sem, nullptr);
    m_presentSemaphores.clear();
    if (m_swapchain != VK_NULL_HANDLE)
    {
        vkDestroySwapchainKHR(device, m_swapchain, nullptr);
        m_swapchain = VK_NULL_HANDLE;
    }
}

void Swapchain::Recreate(VulkanContext& context, Device& device, uint32_t width, uint32_t height,
                         VkSurfaceFormatKHR surface)
{
    device.WaitIdle();
    Shutdown(device.GetDevice());
    Init(context, device, width, height, surface);
}

void Swapchain::CreateImageViews(VkDevice device)
{
    m_imageViews.resize(m_images.size());
    for (size_t i = 0; i < m_images.size(); i++)
    {
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = m_images[i];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = m_format;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.layerCount = 1;

        if (vkCreateImageView(device, &viewInfo, nullptr, &m_imageViews[i]) != VK_SUCCESS)
            throw std::runtime_error("Failed to create swapchain image view");
    }
}

void Swapchain::DestroyImageViews(VkDevice device)
{
    for (auto view : m_imageViews)
        if (view != VK_NULL_HANDLE)
            vkDestroyImageView(device, view, nullptr);
    m_imageViews.clear();
}

} // namespace bhr
