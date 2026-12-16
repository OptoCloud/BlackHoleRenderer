#pragma once

// Renderer/VkUnique.h - sole ownership of one Vulkan handle. Move-only: a copy does not
// compile, a moved-from VkUnique is empty, and the handle is destroyed exactly once, by
// reset(), by a move-assignment over it or by the destructor. release() hands the handle
// back without destroying it.
//
// The deleter is a small value object carrying what the destroy call needs (for a device
// object: the VkDevice). DeviceDeleter<Handle, &vkDestroyX> covers the vkDestroyX(device,
// handle, nullptr) family; the aliases below name the ones the renderer uses.
//
// Lifetime rule: a VkUnique must be reset, or destroyed, before its device. Owners that
// cannot guarantee that through member order keep an explicit Destroy/Shutdown that
// resets them in the right order (see docs/Architecture.md, Renderer layer).

#include <vulkan/vulkan.h>

#include <utility>

namespace bhr {

template<class Handle, class Deleter>
class VkUnique
{
public:
    constexpr VkUnique() noexcept = default;
    constexpr VkUnique(Handle handle, Deleter deleter) noexcept
        : m_handle(handle), m_deleter(std::move(deleter)) {}

    VkUnique(const VkUnique&)            = delete;
    VkUnique& operator=(const VkUnique&) = delete;

    constexpr VkUnique(VkUnique&& other) noexcept
        : m_handle(std::exchange(other.m_handle, Handle{})), m_deleter(std::move(other.m_deleter)) {}

    constexpr VkUnique& operator=(VkUnique&& other) noexcept
    {
        if (this != &other)
        {
            reset();
            m_handle  = std::exchange(other.m_handle, Handle{});
            m_deleter = std::move(other.m_deleter);
        }
        return *this;
    }

    constexpr ~VkUnique() { reset(); }

    // Destroy the handle (if any); the VkUnique is empty afterwards. Idempotent.
    constexpr void reset() noexcept
    {
        if (m_handle != Handle{})
            m_deleter(std::exchange(m_handle, Handle{}));
    }
    // Destroy the current handle, then own `handle`, destroyed later with `deleter`.
    constexpr void reset(Handle handle, Deleter deleter) noexcept
    {
        reset();
        m_handle  = handle;
        m_deleter = std::move(deleter);
    }
    // Give up ownership without destroying: the caller now owns the returned handle.
    [[nodiscard]] constexpr Handle release() noexcept { return std::exchange(m_handle, Handle{}); }

    [[nodiscard]] constexpr Handle         get() const noexcept { return m_handle; }
    [[nodiscard]] constexpr const Deleter& deleter() const noexcept { return m_deleter; }
    constexpr explicit operator bool() const noexcept { return m_handle != Handle{}; }

private:
    Handle  m_handle{};
    Deleter m_deleter{};
};

// vkDestroyX(device, handle, nullptr) for an object created on `device`.
template<class Handle, void (VKAPI_PTR* Destroy)(VkDevice, Handle, const VkAllocationCallbacks*)>
struct DeviceDeleter
{
    VkDevice device = VK_NULL_HANDLE;
    void operator()(Handle handle) const noexcept { Destroy(device, handle, nullptr); }
};

template<class Handle, void (VKAPI_PTR* Destroy)(VkDevice, Handle, const VkAllocationCallbacks*)>
using VkDeviceUnique = VkUnique<Handle, DeviceDeleter<Handle, Destroy>>;

// The handle type a vkDestroyX(VkDevice, Handle, const VkAllocationCallbacks*) destroys.
template<class F> struct DeviceDestroyTraits;
template<class H>
struct DeviceDestroyTraits<void (VKAPI_PTR*)(VkDevice, H, const VkAllocationCallbacks*)>
{
    using Handle = H;
};

// Take ownership of `handle`, a child of `device`: MakeDeviceUnique<&vkDestroyX>(device, h).
template<auto Destroy>
[[nodiscard]] auto MakeDeviceUnique(VkDevice device,
                                    typename DeviceDestroyTraits<decltype(Destroy)>::Handle handle) noexcept
{
    using Handle = typename DeviceDestroyTraits<decltype(Destroy)>::Handle;
    return VkDeviceUnique<Handle, Destroy>{handle, DeviceDeleter<Handle, Destroy>{device}};
}

using UniquePipeline            = VkDeviceUnique<VkPipeline, &vkDestroyPipeline>;
using UniquePipelineLayout      = VkDeviceUnique<VkPipelineLayout, &vkDestroyPipelineLayout>;
using UniqueDescriptorSetLayout = VkDeviceUnique<VkDescriptorSetLayout, &vkDestroyDescriptorSetLayout>;
using UniqueDescriptorPool      = VkDeviceUnique<VkDescriptorPool, &vkDestroyDescriptorPool>;
using UniqueShaderModule        = VkDeviceUnique<VkShaderModule, &vkDestroyShaderModule>;
using UniqueSampler             = VkDeviceUnique<VkSampler, &vkDestroySampler>;
using UniqueImageView           = VkDeviceUnique<VkImageView, &vkDestroyImageView>;
using UniqueQueryPool           = VkDeviceUnique<VkQueryPool, &vkDestroyQueryPool>;
using UniqueFence               = VkDeviceUnique<VkFence, &vkDestroyFence>;
using UniqueSemaphore           = VkDeviceUnique<VkSemaphore, &vkDestroySemaphore>;
using UniqueCommandPool         = VkDeviceUnique<VkCommandPool, &vkDestroyCommandPool>;

} // namespace bhr
