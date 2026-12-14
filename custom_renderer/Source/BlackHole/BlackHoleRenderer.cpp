#include "BlackHoleRenderer.h"
#include "Renderer/VkHelpers.h"

#include <cstring>

namespace bhr {

void BlackHoleRenderer::Init(VmaAllocator allocator)
{
    m_ubo.Create(allocator, sizeof(GpuBlackHole),
                 VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                 VMA_MEMORY_USAGE_CPU_TO_GPU);
    Upload(allocator);
    SetMesh(allocator, mesh::MakePlaceholder());
}

void BlackHoleRenderer::Shutdown(VmaAllocator allocator)
{
    m_ubo.Destroy(allocator);
    m_meshNodes.Destroy(allocator);
    m_meshTris.Destroy(allocator);
}

void BlackHoleRenderer::SetMesh(VmaAllocator allocator, const mesh::MeshBvh& bvh)
{
    m_meshNodes.Destroy(allocator);
    m_meshTris.Destroy(allocator);

    m_meshNodeBytes = bvh.nodes.size() * sizeof(mesh::GpuBvhNode);
    m_meshTriBytes  = bvh.tris.size()  * sizeof(mesh::GpuTri);
    m_meshTriCount  = bvh.tris.size();

    m_meshNodes.Create(allocator, m_meshNodeBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU);
    m_meshTris.Create (allocator, m_meshTriBytes,  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU);

    std::memcpy(m_meshNodes.Map(allocator), bvh.nodes.data(), m_meshNodeBytes);
    m_meshNodes.Unmap(allocator);
    std::memcpy(m_meshTris.Map(allocator), bvh.tris.data(), m_meshTriBytes);
    m_meshTris.Unmap(allocator);
}

void BlackHoleRenderer::Upload(VmaAllocator allocator)
{
    Upload(allocator, m_params);
}

void BlackHoleRenderer::Upload(VmaAllocator allocator, const BlackHoleParams& params)
{
    const GpuBlackHole gpu = ToGpu(params);
    void* mapped = m_ubo.Map(allocator);
    std::memcpy(mapped, &gpu, sizeof(GpuBlackHole));
    m_ubo.Unmap(allocator);
}

void BlackHoleRenderer::Record(VkCommandBuffer cmd)
{
    Record(cmd, m_params);
}

void BlackHoleRenderer::Record(VkCommandBuffer cmd, const BlackHoleParams& params)
{
    static_assert(sizeof(GpuBlackHole) % 4 == 0 && sizeof(GpuBlackHole) <= 65536);
    const GpuBlackHole gpu = ToGpu(params);
    CmdUpdateUniform(cmd, m_ubo.GetBuffer(), &gpu, static_cast<uint32_t>(sizeof(GpuBlackHole)));
}

VkDeviceSize BlackHoleRenderer::GetUBOSize() {
    return sizeof(GpuBlackHole);
}

} // namespace bhr
