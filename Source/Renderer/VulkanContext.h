#pragma once

#include <vulkan/vulkan.h>

#include <string>
#include <vector>

namespace bhr {

class Window;

class VulkanContext
{
public:
    VulkanContext();
    ~VulkanContext();

    // extraInstanceExtensions: extensions a client needs on top of the defaults
    // (e.g. the ones the SteamVR compositor asks for).
    void Init(Window& window, const std::vector<std::string>& extraInstanceExtensions = {});
    void Shutdown();

    VkInstance       GetInstance() const { return m_instance; }
    VkSurfaceKHR     GetSurface() const { return m_surface; }
    // VK_EXT_swapchain_colorspace is enabled (requested whenever the loader has it): the
    // surface may then list HDR and extended colour spaces (Renderer::SurfaceFormats).
    bool             HasSwapchainColourSpaces() const { return m_colourSpaces; }

    VulkanContext(const VulkanContext&) = delete;
    VulkanContext& operator=(const VulkanContext&) = delete;

private:
    VkInstance               m_instance       = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_debugMessenger = VK_NULL_HANDLE;
    VkSurfaceKHR             m_surface        = VK_NULL_HANDLE;
    bool                     m_colourSpaces   = false;
};

} // namespace bhr
