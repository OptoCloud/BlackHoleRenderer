#include "VulkanContext.h"
#include "Platform/Window.h"
#include "Utils/Log.h"

#include <VkBootstrap.h>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include <algorithm>
#include <stdexcept>
#include <string_view>

namespace bhr {

VulkanContext::VulkanContext() = default;

VulkanContext::~VulkanContext()
{
    Shutdown();
}

void VulkanContext::Init(Window& window, const std::vector<std::string>& extraInstanceExtensions)
{
    vkb::InstanceBuilder builder;
    for (const auto& ext : extraInstanceExtensions)
    {
        builder.enable_extension(ext.c_str());
        LOG_INFO("Vulkan instance extension requested: {}", ext);
    }
    // Deeper and HDR swapchains (colour spaces beyond SRGB_NONLINEAR); optional.
    const std::string_view colourSpaceExt = VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME;
    if (auto sys = vkb::SystemInfo::get_system_info(); sys && sys->is_extension_available(colourSpaceExt.data()))
    {
        m_colourSpaces = true;
        if (std::find(extraInstanceExtensions.begin(), extraInstanceExtensions.end(), colourSpaceExt)
            == extraInstanceExtensions.end())
            builder.enable_extension(colourSpaceExt.data());
    }
    auto instRet = builder
        .set_app_name("BlackHole Renderer")
        .require_api_version(1, 3, 0)
#ifndef NDEBUG
        .request_validation_layers(true)
        .use_default_debug_messenger()
#endif
        .build();

    if (!instRet)
        throw std::runtime_error("Failed to create Vulkan instance: " + instRet.error().message());

    auto vkbInst = instRet.value();
    m_instance = vkbInst.instance;
    m_debugMessenger = vkbInst.debug_messenger;

    if (glfwCreateWindowSurface(m_instance, window.GetHandle(), nullptr, &m_surface) != VK_SUCCESS)
        throw std::runtime_error("Failed to create window surface");

    LOG_INFO("Vulkan instance created (API 1.3)");
}

void VulkanContext::Shutdown()
{
    if (m_surface != VK_NULL_HANDLE)
    {
        vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
        m_surface = VK_NULL_HANDLE;
    }

    if (m_debugMessenger != VK_NULL_HANDLE)
    {
        auto func = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(m_instance, "vkDestroyDebugUtilsMessengerEXT"));
        if (func) func(m_instance, m_debugMessenger, nullptr);
        m_debugMessenger = VK_NULL_HANDLE;
    }

    if (m_instance != VK_NULL_HANDLE)
    {
        vkDestroyInstance(m_instance, nullptr);
        m_instance = VK_NULL_HANDLE;
    }
}

} // namespace bhr
