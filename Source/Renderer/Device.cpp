#include "Device.h"
#include "VulkanContext.h"
#include "Utils/Log.h"

#include <cstring>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace bhr {

Device::Device() = default;

Device::~Device()
{
    Shutdown();
}

void Device::Init(VulkanContext& context, const ExtraExtensionsFn& extraDeviceExtensions)
{
    VkPhysicalDeviceVulkan13Features features13{};
    features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    features13.dynamicRendering = VK_TRUE;
    features13.synchronization2 = VK_TRUE;
    // Required by Vulkan 1.3. ComputePass frees the set layouts a pass does not allocate from
    // right after the pipeline is made; without it the pipeline layout becomes invalid.
    features13.maintenance4 = VK_TRUE;

    VkPhysicalDeviceVulkan12Features features12{};
    features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    features12.bufferDeviceAddress = VK_TRUE;
    features12.descriptorIndexing = VK_TRUE;

    VkPhysicalDeviceFeatures features{};
    // FP64 is required for the Kerr-Schild strong-field geodesic core
    //. Verified present below after device selection.
    features.shaderFloat64 = VK_TRUE;
    // Int64 is emitted by DXC alongside Float64 for some double helpers (e.g. the
    // AnalyticShadow classification path); required to load those modules.
    features.shaderInt64 = VK_TRUE;

    uint32_t deviceCount = 0;
    vkEnumeratePhysicalDevices(context.GetInstance(), &deviceCount, nullptr);
    if (deviceCount == 0)
        throw std::runtime_error("No Vulkan-capable GPU found");

    std::vector<VkPhysicalDevice> devices(deviceCount);
    vkEnumeratePhysicalDevices(context.GetInstance(), &deviceCount, devices.data());

    m_physicalDevice = devices[0];

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(m_physicalDevice, &props);
    LOG_INFO("GPU: {}", props.deviceName);

    // VkPhysicalDeviceIDProperties was promoted to Vulkan 1.1 core (no KHR
    // suffix needed, no extra instance/device extension required at API 1.3).
    // Captured now so ParticleBackend/DeviceMatch (ParticleLab's CUDA backend) can
    // find the CUDA device that corresponds to this same physical GPU later.
    VkPhysicalDeviceIDProperties idProps{};
    idProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
    VkPhysicalDeviceProperties2 props2{};
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props2.pNext = &idProps;
    vkGetPhysicalDeviceProperties2(m_physicalDevice, &props2);
    std::memcpy(m_deviceUUID.data(), idProps.deviceUUID, VK_UUID_SIZE);

    VkPhysicalDeviceFeatures supported{};
    vkGetPhysicalDeviceFeatures(m_physicalDevice, &supported);
    if (!supported.shaderFloat64)
        throw std::runtime_error(
            "GPU does not support shaderFloat64, required by the Kerr-Schild geodesic core");
    if (!supported.shaderInt64)
        throw std::runtime_error(
            "GPU does not support shaderInt64, required by the analytic shadow pass");

    // Find a queue family that supports both graphics and compute
    uint32_t queueFamilyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(m_physicalDevice, &queueFamilyCount, nullptr);
    std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(m_physicalDevice, &queueFamilyCount, queueFamilies.data());

    constexpr VkQueueFlags kRequired = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    bool found = false;
    for (uint32_t i = 0; i < queueFamilyCount; i++)
    {
        if ((queueFamilies[i].queueFlags & kRequired) == kRequired)
        {
            m_graphicsQueueFamily = i;
            found = true;
            break;
        }
    }
    if (!found)
        throw std::runtime_error("No queue family supporting both graphics and compute found");

    float queuePriority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{};
    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueFamilyIndex = m_graphicsQueueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &queuePriority;

    features13.pNext = &features12;

    VkDeviceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    createInfo.pNext = &features13;
    createInfo.queueCreateInfoCount = 1;
    createInfo.pQueueCreateInfos = &queueInfo;
    createInfo.pEnabledFeatures = &features;

    // VK_KHR_external_memory/VK_KHR_external_semaphore themselves were
    // promoted to Vulkan 1.1 core; only the OS-specific handle-type
    // extensions still need to be requested explicitly. These back the
    // CUDA<->Vulkan interop buffer/semaphore of ParticleLab's CUDA backend
    // (Source/ParticleBackend/VulkanCudaInterop).
    std::vector<const char*> extensions = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME,
#if defined(_WIN32)
        VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME,
        VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME,
#else
        VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
        VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,
#endif
    };

    uint32_t availCount = 0;
    vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &availCount, nullptr);
    std::vector<VkExtensionProperties> avail(availCount);
    vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &availCount, avail.data());
    const auto available = [&avail](std::string_view name) {
        for (const auto& a : avail)
            if (name == a.extensionName)
                return true;
        return false;
    };
    // Optional: HDR10 mastering metadata for an HDR swapchain (Renderer::SetHdrMetadata).
    m_hdrMetadata = available(VK_EXT_HDR_METADATA_EXTENSION_NAME);
    if (m_hdrMetadata)
        extensions.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);

    // Client-requested extras (SteamVR): add the supported ones, once each.
    std::vector<std::string> extraNames; // owns the strings `extensions` points into
    if (extraDeviceExtensions)
    {
        for (const std::string& name : extraDeviceExtensions(m_physicalDevice))
        {
            bool already = false;
            for (const char* e : extensions)
                already = already || (name == e);
            for (const std::string& e : extraNames)
                already = already || (name == e);
            if (already)
                continue;

            if (!available(name))
            {
                LOG_WARN("Requested device extension {} is not supported; skipping", name);
                continue;
            }
            extraNames.push_back(name);
        }
        for (const std::string& name : extraNames)
        {
            extensions.push_back(name.c_str());
            LOG_INFO("Vulkan device extension requested: {}", name);
        }
    }

    createInfo.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    createInfo.ppEnabledExtensionNames = extensions.data();

    if (vkCreateDevice(m_physicalDevice, &createInfo, nullptr, &m_device) != VK_SUCCESS)
        throw std::runtime_error("Failed to create logical device");

    vkGetDeviceQueue(m_device, m_graphicsQueueFamily, 0, &m_graphicsQueue);

    LOG_INFO("Logical device created (queue family {})", m_graphicsQueueFamily);
}

void Device::Shutdown()
{
    if (m_device != VK_NULL_HANDLE)
    {
        vkDestroyDevice(m_device, nullptr);
        m_device = VK_NULL_HANDLE;
    }
}

void Device::WaitIdle() const
{
    if (m_device != VK_NULL_HANDLE)
        vkDeviceWaitIdle(m_device);
}

} // namespace bhr
