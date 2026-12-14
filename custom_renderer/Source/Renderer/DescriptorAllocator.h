#pragma once

#include <vulkan/vulkan.h>
#include <vector>

namespace bhr {

// --------------------------------------------------------------------------
// DescriptorAllocator — growable pool-of-pools.
//
// Starts with a single pool sized for `initialMaxSets`. Allocation attempts
// it first; on VK_ERROR_OUT_OF_POOL_MEMORY / VK_ERROR_FRAGMENTED_POOL the
// current pool is shelved to a "used" list, a new pool is grabbed (either
// from the "ready" free-list or created fresh, doubling in size each time
// to amortise growth), and the allocation is retried once.
//
// Reset() moves every used pool back to the ready list via
// vkResetDescriptorPool, so subsequent frames can reuse them.
//
// API is unchanged from the old single-pool version, so existing call sites
// keep working.
// --------------------------------------------------------------------------
class DescriptorAllocator
{
public:
    DescriptorAllocator() = default;
    ~DescriptorAllocator() = default;

    void Init(VkDevice device, uint32_t initialMaxSets);
    void Shutdown(VkDevice device);

    /// Reset every pool allocated by this allocator. All previously handed
    /// out descriptor sets become invalid.
    void Reset(VkDevice device);

    VkDescriptorSet Allocate(VkDevice device, VkDescriptorSetLayout layout);

    // Diagnostics — how many pools have been created and how big the last
    // one is. Handy for ImGui overlays.
    [[nodiscard]] uint32_t GetPoolCount()      const { return static_cast<uint32_t>(m_ready.size() + m_used.size() + (m_current ? 1u : 0u)); }
    [[nodiscard]] uint32_t GetCurrentMaxSets() const { return m_currentMaxSets; }

    DescriptorAllocator(const DescriptorAllocator&) = delete;
    DescriptorAllocator& operator=(const DescriptorAllocator&) = delete;

private:
    static VkDescriptorPool CreatePool(VkDevice device, uint32_t maxSets);
    VkDescriptorPool GrabPool(VkDevice device);

    VkDescriptorPool              m_current         = VK_NULL_HANDLE;
    uint32_t                      m_currentMaxSets  = 0;
    uint32_t                      m_nextMaxSets     = 0;     // size of the next pool to create
    std::vector<VkDescriptorPool> m_ready;                   // reset, awaiting reuse
    std::vector<VkDescriptorPool> m_used;                    // allocated from, need reset
};

} // namespace bhr
