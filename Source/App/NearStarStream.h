#pragma once

// App/NearStarStream.h - the generated stars around the camera, uploaded for the shaders.
//
// A ring of host-visible buffers (one per frame in flight, so a frame the GPU is still reading
// is never rewritten). Each frame the stars within a radius of the camera are built
// (Universe/NearStars.h) into the current slot, and the buffer's device address goes to the
// shaders through the black-hole parameters (BlackHoleParams starfieldNear*). Shaders read the
// buffer by address: no descriptor binding.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "Renderer/Buffer.h"
#include "Renderer/FrameResources.h"
#include "Universe/NearStars.h"

namespace bhr {

class NearStarStream
{
public:
    static constexpr double kRadiusPc = 30.0;          // stars closer than this are the generator's
    static constexpr uint32_t kMaxStars = 40000;       // 1.3 MB a slot

    void Init(VmaAllocator allocator, VkDevice device)
    {
        m_allocator = allocator;
        m_device    = device;
        const VkDeviceSize bytes = TableBytes() + static_cast<VkDeviceSize>(kMaxStars) * 32;
        for (auto& b : m_buf)
        {
            b.Create(allocator, bytes,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                     VMA_MEMORY_USAGE_CPU_TO_GPU);
        }
        for (size_t i = 0; i < m_buf.size(); ++i)
        {
            VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
            info.buffer = m_buf[i].GetBuffer();
            m_addr[i]   = vkGetBufferDeviceAddress(device, &info);
        }
        m_ready = true;
    }

    void Shutdown()
    {
        for (auto& b : m_buf)
            b.Destroy(m_allocator);
        m_ready = false;
    }

    bool Ready() const { return m_ready; }

    // Builds the stars around `cameraModelPc` into slot `slot` and returns the buffer's
    // address (0 = nothing to draw: leave the starfield to its own stars). `radiusOut` is the
    // radius the stars cover (smaller than kRadiusPc if the density would not fit).
    uint64_t Update(uint32_t slot, const universe::Galaxy& g, const DVec3& cameraModelPc,
                    const glm::dmat3& modelToTier, double& radiusOut)
    {
        radiusOut = 0.0;
        if (!m_ready)
            return 0;
        double r = kRadiusPc;
        for (int attempt = 0; attempt < 8; ++attempt)
        {
            m_field.Build(g, cameraModelPc, modelToTier, r, universe::kNearStarBins, m_set);
            if (m_set.count <= kMaxStars)
                break;
            r *= 0.7;                       // too dense here (the bulge): a smaller ball
        }
        if (m_set.count > kMaxStars || (m_set.count == 0 && glm::length(cameraModelPc) > 1.3 * g.radiusPc + 2.0 * kRadiusPc))
            return 0;
        void* dst = m_buf[slot % m_buf.size()].Map(m_allocator);
        m_set.Write(dst);
        m_buf[slot % m_buf.size()].Flush(m_allocator);
        m_buf[slot % m_buf.size()].Unmap(m_allocator);
        radiusOut = r;
        return m_addr[slot % m_buf.size()];
    }

    std::vector<universe::NearStarInfo> Nearest(const DVec3& cameraModelPc, const glm::dmat3& modelToTier, size_t n) const
    {
        return m_field.Nearest(cameraModelPc, modelToTier, n);
    }
    uint32_t LastCount() const { return m_set.count; }
    double   NearestPc() const
    {
        double best = 1e30;
        for (uint32_t i = 0; i < m_set.count; ++i)
        {
            const float* p = &m_set.stars[static_cast<size_t>(i) * 8];
            best = std::min(best, std::sqrt(double(p[0]) * p[0] + double(p[1]) * p[1] + double(p[2]) * p[2]));
        }
        return best;
    }

private:
    static VkDeviceSize TableBytes()
    {
        const size_t words = static_cast<size_t>(6) * universe::kNearStarBins * universe::kNearStarBins + 2;
        return static_cast<VkDeviceSize>(((words + 3) / 4) * 16);
    }

    VmaAllocator m_allocator = nullptr;
    VkDevice     m_device    = VK_NULL_HANDLE;
    std::array<Buffer, FRAMES_IN_FLIGHT>   m_buf;
    std::array<uint64_t, FRAMES_IN_FLIGHT> m_addr{};
    universe::NearStarField  m_field;
    universe::NearStarBuffer m_set;
    bool m_ready = false;
};

} // namespace bhr
