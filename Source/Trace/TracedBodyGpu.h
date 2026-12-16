#pragma once

#include "BlackHole/BlackHoleParams.h"
#include "Assets/MeshBvh.h"
#include "Renderer/Buffer.h"

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

namespace bhr {

// --------------------------------------------------------------------------
// TracedBodyGpu: the GPU side of the traced body (the black hole today): its
// uniform buffer (GpuBlackHole) and the scene object's mesh BVH buffers, which
// TileRenderer, SparseRenderer and the sky pass bind. It renders nothing and does
// not own the body's parameters: the scene does (App/State/Scene.h), and hands
// them to Upload / Record.
// --------------------------------------------------------------------------
class TracedBodyGpu
{
public:
    TracedBodyGpu() = default;
    ~TracedBodyGpu() = default;

    TracedBodyGpu(const TracedBodyGpu&) = delete;
    TracedBodyGpu& operator=(const TracedBodyGpu&) = delete;

    void Init(VmaAllocator allocator, const BlackHoleParams& initial);
    void Shutdown(VmaAllocator allocator);

    // Write `params` to the GPU UBO from the host (set-up, and code that waits for the
    // GPU anyway).
    void Upload(VmaAllocator allocator, const BlackHoleParams& params);
    // The per-frame path: the same write recorded into `cmd` (CmdUpdateUniform), so a
    // frame still in flight keeps reading its own parameters.
    void Record(VkCommandBuffer cmd, const BlackHoleParams& params);

    // GPU resources.
    [[nodiscard]] VkBuffer     GetUBO() const { return m_ubo.GetBuffer(); }

    static VkDeviceSize GetUBOSize();

    // Imported triangle mesh for the scene object's "mesh" shape: the flattened BVH
    // (Assets/MeshBvh.h) in two storage buffers. Always valid: a placeholder is
    // uploaded at Init so the descriptors never point at nothing. After SetMesh the
    // caller must rewrite the descriptor sets that reference these buffers (the app
    // does it the same way it does after a sky reload) - the VkBuffers are recreated.
    void SetMesh(VmaAllocator allocator, const mesh::MeshBvh& bvh);
    [[nodiscard]] VkBuffer     GetMeshNodeBuffer() const { return m_meshNodes.GetBuffer(); }
    [[nodiscard]] VkBuffer     GetMeshTriBuffer()  const { return m_meshTris.GetBuffer(); }
    [[nodiscard]] VkDeviceSize GetMeshNodeBytes()  const { return m_meshNodeBytes; }
    [[nodiscard]] VkDeviceSize GetMeshTriBytes()   const { return m_meshTriBytes; }
    [[nodiscard]] size_t       GetMeshTriangleCount() const { return m_meshTriCount; }

private:
    Buffer          m_ubo;
    Buffer          m_meshNodes, m_meshTris;
    VkDeviceSize    m_meshNodeBytes = 0, m_meshTriBytes = 0;
    size_t          m_meshTriCount  = 0;
};

} // namespace bhr
