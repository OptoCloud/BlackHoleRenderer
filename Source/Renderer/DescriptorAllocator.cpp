#include "DescriptorAllocator.h"

#include "Utils/Log.h"
#include "Renderer/VkCheck.h"

#include <array>
#include <stdexcept>

namespace bhr {

namespace {

// Pool-size ratios relative to maxSets. Matches the shapes the project's
// shaders actually use — tweak as we add new descriptor kinds.
constexpr std::array<std::pair<VkDescriptorType, float>, 6> kPoolRatios = {{
    { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          4.0f },
    { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         4.0f },
    { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         4.0f },
    { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4.0f },
    { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,          2.0f },
    { VK_DESCRIPTOR_TYPE_SAMPLER,                2.0f },
}};

} // namespace

void DescriptorAllocator::Init(VkDevice device, uint32_t initialMaxSets)
{
    if (initialMaxSets == 0)
        initialMaxSets = 16;
    m_nextMaxSets    = initialMaxSets;
    m_current        = CreatePool(device, m_nextMaxSets);
    m_currentMaxSets = m_nextMaxSets;
    // Next pool (if needed) will be twice as large.
    m_nextMaxSets   *= 2;
}

void DescriptorAllocator::Shutdown(VkDevice device)
{
    if (m_current != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorPool(device, m_current, nullptr);
        m_current = VK_NULL_HANDLE;
    }
    for (auto p : m_ready) vkDestroyDescriptorPool(device, p, nullptr);
    for (auto p : m_used)  vkDestroyDescriptorPool(device, p, nullptr);
    m_ready.clear();
    m_used.clear();
    m_currentMaxSets = 0;
    m_nextMaxSets    = 0;
}

void DescriptorAllocator::Reset(VkDevice device)
{
    // Reset the currently-bound pool and move it to the used list.
    if (m_current != VK_NULL_HANDLE)
    {
        vkResetDescriptorPool(device, m_current, 0);
        m_ready.push_back(m_current);
        m_current = VK_NULL_HANDLE;
    }
    // Move used pools back to ready after resetting each.
    for (auto p : m_used)
    {
        vkResetDescriptorPool(device, p, 0);
        m_ready.push_back(p);
    }
    m_used.clear();

    // Pick one as the current active pool.
    if (!m_ready.empty())
    {
        m_current = m_ready.back();
        m_ready.pop_back();
    }
}

VkDescriptorPool DescriptorAllocator::CreatePool(VkDevice device, uint32_t maxSets)
{
    std::array<VkDescriptorPoolSize, kPoolRatios.size()> sizes{};
    for (size_t i = 0; i < kPoolRatios.size(); ++i)
    {
        sizes[i].type            = kPoolRatios[i].first;
        sizes[i].descriptorCount = static_cast<uint32_t>(kPoolRatios[i].second * maxSets);
    }

    VkDescriptorPoolCreateInfo info{};
    info.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    info.maxSets       = maxSets;
    info.poolSizeCount = static_cast<uint32_t>(sizes.size());
    info.pPoolSizes    = sizes.data();

    VkDescriptorPool pool = VK_NULL_HANDLE;
    VK_CHECK(vkCreateDescriptorPool(device, &info, nullptr, &pool));
    return pool;
}

VkDescriptorPool DescriptorAllocator::GrabPool(VkDevice device)
{
    // Prefer re-using a previously-reset pool before creating a new one.
    if (!m_ready.empty())
    {
        VkDescriptorPool p = m_ready.back();
        m_ready.pop_back();
        return p;
    }
    // Otherwise create a fresh one, doubling the size each time so spike
    // allocations amortise.
    VkDescriptorPool p = CreatePool(device, m_nextMaxSets);
    m_currentMaxSets   = m_nextMaxSets;
    m_nextMaxSets     *= 2;
    return p;
}

VkDescriptorSet DescriptorAllocator::Allocate(VkDevice device, VkDescriptorSetLayout layout)
{
    if (m_current == VK_NULL_HANDLE)
        m_current = GrabPool(device);

    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool     = m_current;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts        = &layout;

    VkDescriptorSet set = VK_NULL_HANDLE;
    VkResult r = vkAllocateDescriptorSets(device, &allocInfo, &set);
    if (r == VK_SUCCESS)
        return set;

    // Recoverable failures: pool exhausted or fragmented. Shelve the
    // current pool and retry with a fresh one.
    if (r == VK_ERROR_OUT_OF_POOL_MEMORY || r == VK_ERROR_FRAGMENTED_POOL)
    {
        m_used.push_back(m_current);
        m_current = GrabPool(device);
        allocInfo.descriptorPool = m_current;
        VK_CHECK(vkAllocateDescriptorSets(device, &allocInfo, &set));
        LOG_INFO("DescriptorAllocator: grew to pool #{} (maxSets={})",
                 GetPoolCount(), m_currentMaxSets);
        return set;
    }

    // Unrecoverable — throw through VkCheckFail for a consistent message.
    ::bhr::VkCheckFail("vkAllocateDescriptorSets", r, __FILE__, __LINE__);
}

} // namespace bhr
