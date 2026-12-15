#pragma once

#include "FrameResources.h"

#include <vulkan/vulkan.h>
#include <array>
#include <string>
#include <unordered_map>
#include <vector>

namespace bhr {

class GpuTimestamps
{
public:
    GpuTimestamps();
    ~GpuTimestamps();

    void Init(VkDevice device, VkPhysicalDevice physicalDevice, uint32_t maxQueries = 64);
    void Shutdown(VkDevice device);

    // Each frame slot owns its own range of the pool: Reset(cmd, slot) starts the
    // slot's queries in its new command buffer, and ReadResults(device, slot) reads
    // what that slot recorded last time, once its fence says the GPU is done with it.
    // (One shared range was reset while other frames in flight still wrote to it.)
    void Reset(VkCommandBuffer cmd, uint32_t slot);
    void WriteTimestamp(VkCommandBuffer cmd, VkPipelineStageFlagBits stage, const std::string& name);
    void ReadResults(VkDevice device, uint32_t slot);

    // GPU time from the first to the last timestamp `slot` recorded, without waiting: false
    // when nothing was recorded, the results are not available yet, or they make no sense.
    // Does not touch GetAllTimesMs.
    bool SlotSpanMs(VkDevice device, uint32_t slot, float& ms) const;

    float GetTimeMs(const std::string& name) const;
    const std::unordered_map<std::string, float>& GetAllTimesMs() const { return m_results; }

    GpuTimestamps(const GpuTimestamps&) = delete;
    GpuTimestamps& operator=(const GpuTimestamps&) = delete;

private:
    VkQueryPool  m_pool          = VK_NULL_HANDLE;
    uint32_t     m_maxQueries    = 0;   // per frame slot
    uint32_t     m_slot          = 0;   // the slot being recorded
    float        m_timestampPeriod = 0.f;

    struct Section { std::string name; uint32_t queryIndex; };
    struct Slot
    {
        uint32_t             nextQuery = 0;
        std::vector<Section> sections;
    };
    std::array<Slot, FRAMES_IN_FLIGHT>       m_slots{};
    std::unordered_map<std::string, float>   m_results;
};

} // namespace bhr
