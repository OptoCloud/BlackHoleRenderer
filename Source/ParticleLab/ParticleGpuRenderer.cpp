#include "ParticleLab/ParticleGpuRenderer.h"

#include "Renderer/ShaderModule.h"
#include "Utils/Log.h"

#include <glm/gtc/type_ptr.hpp>

#include <array>
#include <cstring>
#include <stdexcept>

namespace bhr::particlelab {

namespace {

// std140/dx-layout push constant block - must match Push in ParticleCommon.hlsli
// (8 * float4 = 128 bytes).
struct GpuPush
{
    float c0[4], c1[4], c2[4], c3[4];  // view-projection columns
    float view[4];                      // width, height, pointRadius, rInner
    float misc[4];                      // rOuter, exposure, horizonCx, horizonCy
    float misc2[4];                     // horizonRadius, count, bgR, bgG
    float misc3[4];                     // bgB, pad, pad, pad
};
static_assert(sizeof(GpuPush) == 128, "push constant block must be 128 bytes");

VkPipeline MakeComputePipeline(VkDevice device, VkPipelineLayout layout, const char* spv)
{
    ShaderModule sm;
    sm.LoadFromFile(device, spv);
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = sm.GetModule();
    ci.stage.pName  = "main";
    ci.layout       = layout;
    VkPipeline pipe = VK_NULL_HANDLE;
    VkResult r = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &ci, nullptr, &pipe);
    sm.Destroy(device);
    if (r != VK_SUCCESS) throw std::runtime_error(std::string("compute pipeline failed: ") + spv);
    return pipe;
}

} // namespace

void ParticleGpuRenderer::Init(VkDevice device, VmaAllocator allocator)
{
    m_device    = device;
    m_allocator = allocator;

    // DS layout: 0 = HDR target (storage image), 1 = particle buffer (SSBO).
    std::array<VkDescriptorSetLayoutBinding, 2> binds{};
    binds[0].binding = 0;
    binds[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    binds[0].descriptorCount = 1;
    binds[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    binds[1].binding = 1;
    binds[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    binds[1].descriptorCount = 1;
    binds[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 2; li.pBindings = binds.data();
    vkCreateDescriptorSetLayout(device, &li, nullptr, &m_dsLayout);

    VkPushConstantRange pcr{};
    pcr.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    pcr.size = sizeof(GpuPush);
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1; pli.pSetLayouts = &m_dsLayout;
    pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
    vkCreatePipelineLayout(device, &pli, nullptr, &m_pipeLayout);

    m_clearPipe   = MakeComputePipeline(device, m_pipeLayout, "Shaders/ParticleLab/ParticleClear.spv");
    m_splatPipe   = MakeComputePipeline(device, m_pipeLayout, "Shaders/ParticleLab/ParticleSplat.spv");
    m_tonemapPipe = MakeComputePipeline(device, m_pipeLayout, "Shaders/ParticleLab/ParticleTonemap.spv");

    // Two sets per frame: host-upload path + interop path.
    const std::array<VkDescriptorPoolSize, 2> sizes = {{
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  FRAMES_IN_FLIGHT * 2},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, FRAMES_IN_FLIGHT * 2},
    }};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = FRAMES_IN_FLIGHT * 2;
    poolInfo.poolSizeCount = 2; poolInfo.pPoolSizes = sizes.data();
    vkCreateDescriptorPool(device, &poolInfo, nullptr, &m_pool);

    for (uint32_t i = 0; i < FRAMES_IN_FLIGHT; ++i)
    {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = m_pool; ai.descriptorSetCount = 1; ai.pSetLayouts = &m_dsLayout;
        vkAllocateDescriptorSets(device, &ai, &m_sets[i]);
        vkAllocateDescriptorSets(device, &ai, &m_extSets[i]);
        m_capacity[i] = 0;
        m_extBound[i] = VK_NULL_HANDLE;
    }
}

void ParticleGpuRenderer::SetTarget(VkImageView targetView, uint32_t width, uint32_t height)
{
    m_targetView = targetView;
    m_width = width; m_height = height;
    WriteImageDescriptors();
}

void ParticleGpuRenderer::WriteImageDescriptors()
{
    if (m_targetView == VK_NULL_HANDLE) return;
    VkDescriptorImageInfo img{};
    img.imageView = m_targetView;
    img.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    // Binding 0 (the target image) for both the host and interop sets of each frame.
    std::array<VkWriteDescriptorSet, FRAMES_IN_FLIGHT * 2> writes{};
    for (uint32_t i = 0; i < FRAMES_IN_FLIGHT; ++i)
    {
        for (int half = 0; half < 2; ++half)
        {
            auto& w = writes[i * 2 + half];
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = (half == 0) ? m_sets[i] : m_extSets[i];
            w.dstBinding = 0;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            w.pImageInfo = &img;
        }
    }
    vkUpdateDescriptorSets(m_device, FRAMES_IN_FLIGHT * 2, writes.data(), 0, nullptr);
}

void ParticleGpuRenderer::BindExternal(uint32_t frame, VkBuffer buffer)
{
    if (buffer == VK_NULL_HANDLE || buffer == m_extBound[frame]) return;
    VkDescriptorBufferInfo buf{};
    buf.buffer = buffer;
    buf.range  = VK_WHOLE_SIZE;
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = m_extSets[frame];
    w.dstBinding = 1;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w.pBufferInfo = &buf;
    vkUpdateDescriptorSets(m_device, 1, &w, 0, nullptr);
    m_extBound[frame] = buffer;
}

void ParticleGpuRenderer::EnsureCapacity(uint32_t frame, uint32_t count)
{
    if (count <= m_capacity[frame]) return;

    uint32_t cap = count + count / 2 + 256;        // grow with slack
    m_buffers[frame].Destroy(m_allocator);
    m_buffers[frame].Create(m_allocator, static_cast<VkDeviceSize>(cap) * sizeof(GpuPoint),
                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU);
    m_capacity[frame] = cap;

    VkDescriptorBufferInfo buf{};
    buf.buffer = m_buffers[frame].GetBuffer();
    buf.range  = VK_WHOLE_SIZE;
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = m_sets[frame];
    w.dstBinding = 1;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w.pBufferInfo = &buf;
    vkUpdateDescriptorSets(m_device, 1, &w, 0, nullptr);
}

void ParticleGpuRenderer::Record(VkCommandBuffer cmd, uint32_t frame,
                                 const RenderSource& src, const RenderParams& rp)
{
    const bool interop = (src.externalBuffer != VK_NULL_HANDLE);
    const uint32_t count = src.count;
    VkDescriptorSet set;

    if (interop)
    {
        // The backend already wrote the points into the shared buffer on the GPU;
        // just point this frame's interop set at it (rewrites only on change).
        BindExternal(frame, src.externalBuffer);
        set = m_extSets[frame];
    }
    else
    {
        EnsureCapacity(frame, count);
        if (count > 0 && src.cpuPoints)
        {
            void* dst = m_buffers[frame].Map(m_allocator);
            std::memcpy(dst, src.cpuPoints, static_cast<size_t>(count) * sizeof(GpuPoint));
            m_buffers[frame].Unmap(m_allocator);
        }
        set = m_sets[frame];
    }

    GpuPush pc{};
    const float* m = glm::value_ptr(rp.viewProj);   // column-major: [col0..col3]
    std::memcpy(pc.c0, m + 0,  sizeof(float) * 4);
    std::memcpy(pc.c1, m + 4,  sizeof(float) * 4);
    std::memcpy(pc.c2, m + 8,  sizeof(float) * 4);
    std::memcpy(pc.c3, m + 12, sizeof(float) * 4);
    pc.view[0] = rp.width;   pc.view[1] = rp.height;
    pc.view[2] = rp.pointRadius; pc.view[3] = rp.rInner;
    pc.misc[0] = rp.rOuter;  pc.misc[1] = rp.exposure;
    pc.misc[2] = rp.horizonCenter.x; pc.misc[3] = rp.horizonCenter.y;
    pc.misc2[0] = rp.horizonRadius;  pc.misc2[1] = static_cast<float>(count);
    pc.misc2[2] = rp.background.x;    pc.misc2[3] = rp.background.y;
    pc.misc3[0] = rp.background.z;
    pc.misc3[1] = static_cast<float>(rp.colorMode);
    pc.misc3[2] = rp.tempMin;
    pc.misc3[3] = rp.tempMax;

    // The target stays in GENERAL across all three passes; a global memory barrier
    // serialises each pass's writes before the next pass reads them. No image
    // handle needed here - the caller keeps the layout in GENERAL.
    auto memBarrier = [&]() {
        VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        b.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        b.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
        b.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        b.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &b;
        vkCmdPipelineBarrier2(cmd, &dep);
    };

    const uint32_t gx = (m_width + 15) / 16, gy = (m_height + 15) / 16;

    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeLayout, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, m_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);

    // Clear -> splat -> tonemap, serialised on the shared target image.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_clearPipe);
    vkCmdDispatch(cmd, gx, gy, 1);
    memBarrier();

    if (count > 0)
    {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_splatPipe);
        vkCmdDispatch(cmd, (count + 63) / 64, 1, 1);
        memBarrier();
    }

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_tonemapPipe);
    vkCmdDispatch(cmd, gx, gy, 1);
}

void ParticleGpuRenderer::Shutdown()
{
    if (!m_device) return;
    for (auto& b : m_buffers) b.Destroy(m_allocator);
    auto kill = [&](auto& h, auto fn) { if (h) { fn(m_device, h, nullptr); h = VK_NULL_HANDLE; } };
    kill(m_clearPipe,   vkDestroyPipeline);
    kill(m_splatPipe,   vkDestroyPipeline);
    kill(m_tonemapPipe, vkDestroyPipeline);
    kill(m_pipeLayout,  vkDestroyPipelineLayout);
    kill(m_dsLayout,    vkDestroyDescriptorSetLayout);
    kill(m_pool,        vkDestroyDescriptorPool);
    m_device = VK_NULL_HANDLE;
}

} // namespace bhr::particlelab
