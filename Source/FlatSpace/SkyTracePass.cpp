#include "FlatSpace/SkyTracePass.h"
#include "FlatSpace/SkyRenderer.h"
#include "Renderer/Renderer.h"
#include "Renderer/VkHelpers.h"
#include "Utils/Log.h"

namespace bhr {

void SkyTracePass::Init(Renderer& renderer, const SkyRenderer& sky, VkBuffer blackHoleUbo, VkDeviceSize uboSize)
{
    m_device = renderer.GetDevice();

    // Camera UBO (persistently mapped)
    m_cameraUBO.Create(renderer.GetAllocator(), sizeof(CameraData),
                       VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                       VMA_MEMORY_USAGE_CPU_TO_GPU);

    // Load the shader and reflect its layouts from the SPIR-V.
    m_pass.Create(m_device, &renderer.GetPipelineCache(), "Shaders/FlatSpace/SkyTrace.spv", 2);
    m_ds0 = renderer.GetDescriptorAllocator().Allocate(m_device, m_pass.SetLayout(0));
    m_ds1 = renderer.GetDescriptorAllocator().Allocate(m_device, m_pass.SetLayout(1));

    // Set 0, binding 0: the camera UBO (binding 1, the target, is BindTarget's).
    VkDescriptorBufferInfo bufInfo{};
    bufInfo.buffer = m_cameraUBO.GetBuffer();
    bufInfo.offset = 0;
    bufInfo.range  = sizeof(CameraData);

    VkWriteDescriptorSet w{};
    w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet          = m_ds0;
    w.dstBinding      = 0;
    w.descriptorCount = 1;
    w.descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    w.pBufferInfo     = &bufInfo;
    vkUpdateDescriptorSets(m_device, 1, &w, 0, nullptr);

    BindTarget(renderer);
    SetSky(sky);
    BindBlackHoleBuffer(blackHoleUbo, uboSize);

    const VkExtent2D extent = renderer.GetRenderExtent();
    LOG_INFO("Sky compute pipeline created ({}x{})", extent.width, extent.height);
}

void SkyTracePass::Shutdown(VkDevice device, VmaAllocator allocator)
{
    m_pass.Destroy(device);
    m_cameraUBO.Destroy(allocator);
    m_ds0 = VK_NULL_HANDLE;   // the sets go with the renderer's descriptor pools
    m_ds1 = VK_NULL_HANDLE;
    m_device = VK_NULL_HANDLE;
}

void SkyTracePass::BindTarget(const Renderer& renderer)
{
    VkDescriptorImageInfo imgInfo{};
    imgInfo.imageView   = renderer.GetStorageImageView();
    imgInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkWriteDescriptorSet w{};
    w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet          = m_ds0;
    w.dstBinding      = 1;
    w.descriptorCount = 1;
    w.descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w.pImageInfo      = &imgInfo;
    vkUpdateDescriptorSets(m_device, 1, &w, 0, nullptr);
    m_targetGeneration = renderer.StorageImageGeneration();
}

void SkyTracePass::SetSky(const SkyRenderer& sky)
{
    // Set 1: cubemap (binding 0, SAMPLED_IMAGE) + sampler (binding 1, SAMPLER)
    VkDescriptorImageInfo cubemapInfo{};
    cubemapInfo.imageView   = sky.GetCubemapView();
    cubemapInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkDescriptorImageInfo samplerInfo{};
    samplerInfo.sampler = sky.GetSampler();

    std::array<VkWriteDescriptorSet, 2> writes{};
    writes[0].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet          = m_ds1;
    writes[0].dstBinding      = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType  = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    writes[0].pImageInfo      = &cubemapInfo;

    writes[1].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet          = m_ds1;
    writes[1].dstBinding      = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType  = VK_DESCRIPTOR_TYPE_SAMPLER;
    writes[1].pImageInfo      = &samplerInfo;

    vkUpdateDescriptorSets(m_device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
}

void SkyTracePass::BindBlackHoleBuffer(VkBuffer buffer, VkDeviceSize size)
{
    VkDescriptorBufferInfo info{};
    info.buffer = buffer;
    info.offset = 0;
    info.range  = size;

    VkWriteDescriptorSet w{};
    w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet          = m_ds1;
    w.dstBinding      = 2;
    w.descriptorCount = 1;
    w.descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    w.pBufferInfo     = &info;
    vkUpdateDescriptorSets(m_device, 1, &w, 0, nullptr);
}

void SkyTracePass::Dispatch(Renderer& renderer, const CameraData& camData)
{
    // A recreated storage image (resize, render extent) is rebound before its first use. Every
    // recreate waits for the device, so no frame in flight still reads the old binding.
    if (m_targetGeneration != renderer.StorageImageGeneration())
        BindTarget(renderer);

    const VkCommandBuffer cmd    = renderer.GetCurrentCmd();
    const VkExtent2D      extent = renderer.GetRenderExtent();
    GpuTimestamps&        stamps = renderer.GetTimestampsMut();

    // Upload camera data
    CmdUpdateUniform(cmd, m_cameraUBO.GetBuffer(), &camData, static_cast<uint32_t>(sizeof(CameraData)));

    stamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, "SkyBegin");

    // Transition storage image to GENERAL
    CmdImageBarrier(cmd, renderer.GetStorageImage(),
                    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                    VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);

    const std::array<VkDescriptorSet, 2> sets = {m_ds0, m_ds1};
    m_pass.Bind(cmd, sets.data(), static_cast<uint32_t>(sets.size()));

    // Push constants: width, height, the far tier's point lens and point of light.
    struct { uint32_t width, height, pad0, pad1; std::array<float, 4> lens; std::array<float, 4> point; } pc{
        extent.width, extent.height, m_cockpit ? 1u : 0u, 0u, m_lens, m_point};
    static_assert(sizeof(pc) == 48);
    m_pass.Push(cmd, pc);

    vkCmdDispatch(cmd, (extent.width + 7) / 8, (extent.height + 7) / 8, 1);

    stamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, "SkyEnd");
}

} // namespace bhr
