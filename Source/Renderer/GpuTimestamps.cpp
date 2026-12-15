#include "GpuTimestamps.h"

namespace bhr {

GpuTimestamps::GpuTimestamps() = default;
GpuTimestamps::~GpuTimestamps() = default;

void GpuTimestamps::Init(VkDevice device, VkPhysicalDevice physicalDevice, uint32_t maxQueries)
{
    m_maxQueries = maxQueries;

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(physicalDevice, &props);
    m_timestampPeriod = props.limits.timestampPeriod;

    VkQueryPoolCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = maxQueries * FRAMES_IN_FLIGHT;
    vkCreateQueryPool(device, &info, nullptr, &m_pool);
}

void GpuTimestamps::Shutdown(VkDevice device)
{
    if (m_pool != VK_NULL_HANDLE)
    {
        vkDestroyQueryPool(device, m_pool, nullptr);
        m_pool = VK_NULL_HANDLE;
    }
}

void GpuTimestamps::Reset(VkCommandBuffer cmd, uint32_t slot)
{
    m_slot = slot % FRAMES_IN_FLIGHT;
    Slot& s = m_slots[m_slot];
    s.sections.clear();
    s.nextQuery = 0;
    vkCmdResetQueryPool(cmd, m_pool, m_slot * m_maxQueries, m_maxQueries);
}

void GpuTimestamps::WriteTimestamp(VkCommandBuffer cmd, VkPipelineStageFlagBits stage, const std::string& name)
{
    Slot& s = m_slots[m_slot];
    if (s.nextQuery >= m_maxQueries) return;
    s.sections.push_back({name, s.nextQuery});
    vkCmdWriteTimestamp(cmd, stage, m_pool, m_slot * m_maxQueries + s.nextQuery);
    s.nextQuery++;
}

void GpuTimestamps::ReadResults(VkDevice device, uint32_t slot)
{
    const Slot& s = m_slots[slot % FRAMES_IN_FLIGHT];
    if (s.nextQuery == 0) return;

    std::vector<uint64_t> timestamps(s.nextQuery);
    VkResult result = vkGetQueryPoolResults(
        device, m_pool, (slot % FRAMES_IN_FLIGHT) * m_maxQueries, s.nextQuery,
        s.nextQuery * sizeof(uint64_t), timestamps.data(),
        sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);

    if (result != VK_SUCCESS) return;

    m_results.clear();
    for (size_t i = 1; i < s.sections.size(); i++)
    {
        uint64_t delta = timestamps[s.sections[i].queryIndex] - timestamps[s.sections[i - 1].queryIndex];
        float ms = static_cast<float>(delta) * m_timestampPeriod / 1e6f;
        m_results[s.sections[i].name] = ms;
    }
}

bool GpuTimestamps::SlotSpanMs(VkDevice device, uint32_t slot, float& ms) const
{
    const Slot& s = m_slots[slot % FRAMES_IN_FLIGHT];
    if (s.nextQuery < 2 || m_pool == VK_NULL_HANDLE || m_timestampPeriod <= 0.0f)
        return false;
    std::vector<uint64_t> t(s.nextQuery);
    if (vkGetQueryPoolResults(device, m_pool, (slot % FRAMES_IN_FLIGHT) * m_maxQueries, s.nextQuery,
                              s.nextQuery * sizeof(uint64_t), t.data(), sizeof(uint64_t),
                              VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
        return false;
    const uint64_t first = t[s.sections.front().queryIndex];
    const uint64_t last  = t[s.sections.back().queryIndex];
    if (last <= first)
        return false;
    ms = static_cast<float>(static_cast<double>(last - first) * m_timestampPeriod * 1e-6);
    return ms < 10000.0f;
}

float GpuTimestamps::GetTimeMs(const std::string& name) const
{
    auto it = m_results.find(name);
    return it != m_results.end() ? it->second : 0.f;
}

} // namespace bhr
