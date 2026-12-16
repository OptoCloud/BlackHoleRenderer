#pragma once

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace bhr {

class VulkanContext;

class Device
{
public:
    Device();
    ~Device();

    // Asked, once the physical device is chosen, for extra device extensions a
    // client needs (e.g. the SteamVR compositor's). Unsupported ones are skipped
    // with a warning rather than failing device creation.
    using ExtraExtensionsFn = std::function<std::vector<std::string>(VkPhysicalDevice)>;

    void Init(VulkanContext& context, const ExtraExtensionsFn& extraDeviceExtensions = {});
    void Shutdown();

    VkDevice         GetDevice() const { return m_device; }
    VkPhysicalDevice GetPhysicalDevice() const { return m_physicalDevice; }
    VkQueue          GetGraphicsQueue() const { return m_graphicsQueue; }
    uint32_t         GetGraphicsQueueFamily() const { return m_graphicsQueueFamily; }

    // 16-byte VkPhysicalDeviceIDProperties::deviceUUID, queried at Init() time
    // — used by ParticleBackend/DeviceMatch (ParticleLab) to find the CUDA device that
    // corresponds to this same physical GPU (a CUDA
    // backend needs interop with whichever GPU Vulkan picked, and device
    // index 0 is not guaranteed to mean the same thing in both APIs).
    const std::array<uint8_t, VK_UUID_SIZE>& GetDeviceUUID() const { return m_deviceUUID; }

    // VK_EXT_hdr_metadata is enabled (requested whenever the device has it; vkSetHdrMetadataEXT).
    bool HasHdrMetadata() const { return m_hdrMetadata; }

    void WaitIdle() const;

    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

private:
    VkPhysicalDevice m_physicalDevice      = VK_NULL_HANDLE;
    VkDevice         m_device              = VK_NULL_HANDLE;
    VkQueue          m_graphicsQueue       = VK_NULL_HANDLE;
    uint32_t         m_graphicsQueueFamily = 0;
    bool             m_hdrMetadata         = false;
    std::array<uint8_t, VK_UUID_SIZE> m_deviceUUID{};
};

} // namespace bhr
