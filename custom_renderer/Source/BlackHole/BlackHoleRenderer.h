#pragma once

#include "BlackHoleParams.h"
#include "Assets/MeshBvh.h"
#include "Renderer/Buffer.h"

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

namespace bhr {

// --------------------------------------------------------------------------
// BlackHoleRenderer — owns the persistent UBO for a single black hole.
//
// For Milestone 3 this is deliberately minimal: a CPU parameter block,
// a VMA-managed uniform buffer, and an Upload() method that the sparse
// renderer calls every frame before dispatching geodesic work.
//
// Later milestones will extend this with per-BH LOD state, LUT textures,
// and multi-BH buffers.
// --------------------------------------------------------------------------
class BlackHoleRenderer
{
public:
    BlackHoleRenderer() = default;
    ~BlackHoleRenderer() = default;

    BlackHoleRenderer(const BlackHoleRenderer&) = delete;
    BlackHoleRenderer& operator=(const BlackHoleRenderer&) = delete;

    void Init(VmaAllocator allocator);
    void Shutdown(VmaAllocator allocator);

    /// Upload the current CPU params to the GPU UBO.
    void Upload(VmaAllocator allocator);
    // Upload an arbitrary parameter set (e.g. the draft-quality copy) without
    // touching Params().
    void Upload(VmaAllocator allocator, const BlackHoleParams& params);
    // The per-frame path: the same write recorded into `cmd` (CmdUpdateUniform), so a
    // frame still in flight keeps reading its own parameters. Host Upload is for
    // set-up and for code that waits for the GPU anyway.
    void Record(VkCommandBuffer cmd);
    void Record(VkCommandBuffer cmd, const BlackHoleParams& params);

    // CPU-side parameters, editable by ImGui.
    BlackHoleParams& Params() { return m_params; }
    [[nodiscard]] const BlackHoleParams& Params() const { return m_params; }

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
    BlackHoleParams m_params;
    Buffer          m_ubo;
    Buffer          m_meshNodes, m_meshTris;
    VkDeviceSize    m_meshNodeBytes = 0, m_meshTriBytes = 0;
    size_t          m_meshTriCount  = 0;
};

} // namespace bhr
