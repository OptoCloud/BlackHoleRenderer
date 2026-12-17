#pragma once

// FlatSpace/SkyTracePass.h - the flat sky pass (Shaders/FlatSpace/SkyTrace.hlsl): the sky for
// the camera, traced into the renderer's shared HDR storage image without a black hole, or
// with the far tier's weak-field point lens and point of light. It reads the SkyRenderer's
// cubemap and the traced body's parameter block (the physical starfield settings).

#include "Renderer/Buffer.h"
#include "Renderer/ComputePass.h"
#include "View/CameraData.h"

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>

namespace bhr {

class Renderer;
class SkyRenderer;

class SkyTracePass
{
public:
    // Builds the pass and binds `sky`'s cubemap and the black hole parameter buffer (the
    // physical starfield settings). `renderer` is initialised and outlives the pass.
    void Init(Renderer& renderer, const SkyRenderer& sky, VkBuffer blackHoleUbo, VkDeviceSize uboSize);
    void Shutdown(VkDevice device, VmaAllocator allocator);

    // Re-points the cubemap/sampler descriptor at `sky`'s current GPU resources: call after
    // the SkyRenderer is reloaded at runtime. The tracers' own copies are refreshed
    // separately (their Resize()).
    void SetSky(const SkyRenderer& sky);

    // The point lens the pass bends the sky with: the hole relative to the camera and its
    // mass, in the same units. mass <= 0 = none (a plain sky).
    void SetLens(float hx, float hy, float hz, float mass) { m_lens = {hx, hy, hz, mass}; }
    // The unresolved hole's light (disk, star) as a point at the lens: flux in radiance x
    // steradians, spread over a Gaussian of sigma radians. sigma <= 0 = none.
    void SetPoint(float r, float g, float b, float sigma) { m_point = {r, g, b, sigma}; }

    // Records the pass into the renderer's current frame, over its whole storage image.
    bool SetCockpit(bool on) { const bool changed = on != m_cockpit; m_cockpit = on; return changed; }
    void Dispatch(Renderer& renderer, const CameraData& camData);

private:
    // Writes the storage image's current view into set 0 (after Init and every recreate).
    void BindTarget(const Renderer& renderer);
    void BindBlackHoleBuffer(VkBuffer buffer, VkDeviceSize size);

    bool m_cockpit = false;
    VkDevice             m_device = VK_NULL_HANDLE;
    Buffer               m_cameraUBO;
    ComputePass          m_pass;                        // set 0: camera + output, set 1: cubemap, body
    VkDescriptorSet      m_ds0 = VK_NULL_HANDLE;
    VkDescriptorSet      m_ds1 = VK_NULL_HANDLE;
    uint32_t             m_targetGeneration = 0;        // Renderer::StorageImageGeneration() bound in set 0
    std::array<float, 4> m_lens{};
    std::array<float, 4> m_point{};
};

} // namespace bhr
