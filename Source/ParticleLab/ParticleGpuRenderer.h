#pragma once

// ParticleLab/ParticleGpuRenderer.h - GPU renderer for ParticleLab. Replaces the
// CPU point-splat (RenderToBuffer/UploadBuffer) that ran per-pixel passes and
// re-uploaded the whole image every frame - the reason FPS scaled with window
// size and the GPU sat idle.
//
// Three compute passes write the HDR target image in place:
//   clear   - fill the ambient background (one thread per pixel)
//   splat   - additive Gaussian per particle + ring sample (one thread per point)
//   tonemap - exposure/Reinhard/gamma + horizon disk (one thread per pixel)
//
// Only a compact float4 per particle (xyz = world pos, w = type tag) is uploaded
// each frame - O(particles), not O(pixels). Per-frame-in-flight buffers make the
// host write safe after the frame fence wait. The view-projection and the
// projected horizon disk are computed on the host and passed via push constants.

#include "Renderer/Buffer.h"
#include "Renderer/FrameResources.h"   // FRAMES_IN_FLIGHT
#include "Utils/Math.h"

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>

namespace bhr::particlelab {

// One renderable point uploaded to the GPU each frame.
struct GpuPoint
{
    float x, y, z;   // world position
    float type;      // see GpuType (kept in sync with ParticleCommon.hlsli)
};

// Point .w tags (kept in sync with ParticleCommon.hlsli). Particles store a value
// >= 0 (internal energy u in temperature mode, else 0); rings are negative.
namespace GpuType {
constexpr float Particle  = 0.0f;
constexpr float RingInner = -1.0f;
constexpr float RingOuter = -2.0f;
}

// Per-frame parameters the host computes and hands to the passes.
struct RenderParams
{
    Mat4  viewProj;          // glm column-major; uploaded as 4 columns
    float width, height;
    float pointRadius;
    float rInner, rOuter;
    float exposure;
    Vec2  horizonCenter;     // screen-space; <0 radius disables the disk
    float horizonRadius;
    Vec3  background;
    int   colorMode = 0;     // 0 = by radius, 1 = by temperature (internal energy)
    float tempMin   = 0.0f;  // temperature colour range (internal energy u)
    float tempMax   = 0.2f;
};

// Where the splat pass reads its points from. Either an external (CUDA-interop)
// buffer the backend already filled on the GPU, or a host array the renderer
// uploads into its own per-frame buffer.
struct RenderSource
{
    VkBuffer        externalBuffer = VK_NULL_HANDLE;  // interop path if set
    const GpuPoint* cpuPoints      = nullptr;         // host path otherwise
    uint32_t        count          = 0;               // total points to splat
};

class ParticleGpuRenderer
{
public:
    void Init(VkDevice device, VmaAllocator allocator);
    void Shutdown();

    // (Re)point the passes at the HDR target (call on create / swapchain resize).
    void SetTarget(VkImageView targetView, uint32_t width, uint32_t height);

    // Record the clear/splat/tonemap dispatches into `cmd`. The splat reads from
    // src.externalBuffer (interop) or uploads src.cpuPoints into this frame's host
    // buffer. The target must be in GENERAL layout.
    void Record(VkCommandBuffer cmd, uint32_t frameIndex,
                const RenderSource& src, const RenderParams& rp);

private:
    void EnsureCapacity(uint32_t frameIndex, uint32_t count);
    void WriteImageDescriptors();
    // Point a frame's interop descriptor set at `buffer` (only rewrites on change).
    void BindExternal(uint32_t frameIndex, VkBuffer buffer);

    VkDevice     m_device    = VK_NULL_HANDLE;
    VmaAllocator m_allocator = VK_NULL_HANDLE;

    VkImageView  m_targetView = VK_NULL_HANDLE;
    uint32_t     m_width = 0, m_height = 0;

    VkDescriptorSetLayout m_dsLayout    = VK_NULL_HANDLE;
    VkPipelineLayout      m_pipeLayout  = VK_NULL_HANDLE;
    VkDescriptorPool      m_pool        = VK_NULL_HANDLE;
    VkPipeline            m_clearPipe   = VK_NULL_HANDLE;
    VkPipeline            m_splatPipe   = VK_NULL_HANDLE;
    VkPipeline            m_tonemapPipe = VK_NULL_HANDLE;

    // Host path: one descriptor set + uploaded particle buffer per frame in flight.
    std::array<VkDescriptorSet, FRAMES_IN_FLIGHT> m_sets{};
    std::array<Buffer, FRAMES_IN_FLIGHT>          m_buffers{};
    std::array<uint32_t, FRAMES_IN_FLIGHT>        m_capacity{};

    // Interop path: one descriptor set per frame, pointed at an external buffer.
    std::array<VkDescriptorSet, FRAMES_IN_FLIGHT> m_extSets{};
    std::array<VkBuffer, FRAMES_IN_FLIGHT>        m_extBound{};   // last buffer bound
};

} // namespace bhr::particlelab
