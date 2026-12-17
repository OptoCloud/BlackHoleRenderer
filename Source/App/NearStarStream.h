#pragma once

// App/NearStarStream.h - the generated stars around the camera, uploaded for the shaders.
//
// A ring of host-visible buffers. The stars within a radius of the camera are built
// (Universe/NearStars.h) into the next slot only when the camera, the galaxy or the frame
// matrix changed, or the camera moved past the gate's budget (Universe/NearStarGate.h: stars
// are stored relative to the build position and the shader subtracts the displacement, so a
// small move needs no rebuild); otherwise the previous address is returned and nothing is
// built or uploaded. The address goes to the shaders through the black-hole parameters (BlackHoleParams
// starfieldNear*), so it must stay the same while the stars do: the trace restarts when the
// parameters change. Shaders read the buffer by address: no descriptor binding.
//
// Slot safety: at most one write per frame, into the slot after the last one written. The
// frames still in flight read only the last two slots written, so with FRAMES_IN_FLIGHT (3)
// slots the one written is never one they read. Indexing by the frame number and writing only
// on change would break this.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "App/OrbitalMaps.h"
#include "Renderer/Buffer.h"
#include "Renderer/FrameResources.h"
#include "Universe/NearStarGate.h"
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
        const VkDeviceSize bytes = TableBytes() + static_cast<VkDeviceSize>(kMaxStars) * 32 + OrbitalMaps::bytes;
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

    bool MapsChanged() const { return m_changed; }
    bool Ready() const { return m_ready; }

    // Builds the stars around `cameraModelPc` into the next slot (only when the inputs changed
    // since the last call) and returns the buffer's address (0 = nothing to draw: leave the
    // starfield to its own stars). `radiusOut` is the radius the stars cover (smaller than
    // kRadiusPc if the density would not fit). `shiftOut` is the camera's displacement from the
    // position the stars were built at (tier frame, pc; zero right after a build): the shader
    // subtracts it from the stored positions; `driftOut` bounds the angle any star moved (rad).
    uint64_t Update(const universe::Galaxy& g, const DVec3& cameraModelPc,
                    const glm::dmat3& modelToTier, double& radiusOut, DVec3& shiftOut, double& driftOut)
    {
        radiusOut = 0.0;
        shiftOut  = DVec3(0.0);
        driftOut  = 0.0;
        if (!m_ready)
            return 0;
        const universe::NearStarGate::Set set{g.seed, g.radiusPc, g.densityMul, modelToTier};
        m_changed = m_maps.Update(m_field,m_set);
        if (!m_changed && !m_gate.NeedsBuild(set, cameraModelPc))
        {
            radiusOut = m_cachedRadius;
            shiftOut  = m_gate.Shift(cameraModelPc);
            driftOut  = m_gate.DriftRad(cameraModelPc);
            return m_cachedAddr;
        }
        m_cachedRadius = 0.0;
        m_cachedAddr   = 0;
        m_gate.Built(set, cameraModelPc, 0.0);     // a failed build below stays failed until the camera moves
        // The build covers a margin past the drawn radius, so every star inside the drawn ball
        // stays in it while the camera stays within the gate's budget.
        const double margin = universe::NearStarGate::Margin();
        double r = kRadiusPc;
        for (int attempt = 0; attempt < 8; ++attempt)
        {
            m_field.Build(g, cameraModelPc, modelToTier, r + margin, universe::kNearStarBins, m_set);
            if (m_set.count <= kMaxStars)
                break;
            r *= 0.7;                       // too dense here (the bulge): a smaller ball
        }
        if (m_set.count > kMaxStars || (m_set.count == 0 && glm::length(cameraModelPc) > 1.3 * g.radiusPc + 2.0 * kRadiusPc))
            return 0;
        m_gate.Built(set, cameraModelPc, std::min(NearestPc(), r + margin));
        m_slot = (m_slot + 1) % m_buf.size();
        void* dst = m_buf[m_slot].Map(m_allocator);
        m_set.Write(dst);
        m_maps.Write(m_set,dst,kMaxStars*8,m_resident[m_slot]);
        m_buf[m_slot].Flush(m_allocator);
        m_buf[m_slot].Unmap(m_allocator);
        radiusOut      = r;
        m_cachedRadius = r;
        m_cachedAddr   = m_addr[m_slot];
        return m_cachedAddr;
    }

    std::vector<universe::NearStarInfo> Nearest(const DVec3& cameraModelPc, const glm::dmat3& modelToTier, size_t n) const
    {
        return m_field.Nearest(cameraModelPc, modelToTier, n);
    }
    // The generator behind the stream (the GUI lists the nearest stars from it).
    const universe::NearStarField& Field() const { return m_field; }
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
    OrbitalMaps m_maps;
    std::array<OrbitalMaps::Residency,FRAMES_IN_FLIGHT> m_resident{};
    bool m_changed = false;
    universe::NearStarField  m_field;
    universe::NearStarBuffer m_set;
    bool m_ready = false;

    universe::NearStarGate m_gate;
    size_t   m_slot         = 0;
    double   m_cachedRadius = 0.0;
    uint64_t m_cachedAddr   = 0;
    static_assert(FRAMES_IN_FLIGHT >= 3, "the slot ring needs one slot more than the frames that read the last two writes");
};

} // namespace bhr
