#include "SparseRenderer.h"
#include "Renderer/VkHelpers.h"

#include "BlackHole/BlackHoleRenderer.h"
#include "FlatSpace/SkyRenderer.h"
#include "Renderer/DescriptorAllocator.h"
#include "Renderer/PipelineCache.h"
#include "Utils/Log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace bhr {

namespace {

constexpr VkFormat kAccumFormat   = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kMaskFormat    = VK_FORMAT_R32_UINT;
constexpr VkFormat kPrevFormat    = VK_FORMAT_R16G16B16A16_SFLOAT;

// Halton low-discrepancy sequence. Base 2 for X, base 3 for Y.
inline float Halton(uint32_t index, uint32_t base)
{
    float f = 1.0f, r = 0.0f;
    uint32_t i = index;
    while (i > 0)
    {
        f /= static_cast<float>(base);
        r += f * static_cast<float>(i % base);
        i /= base;
    }
    return r;
}

// std430 layout for push constants.
struct PushGenerate
{
    uint32_t width;
    uint32_t height;
    uint32_t frameIndex;
    float    density;
    uint32_t resetAccum;
    uint32_t maxSamples;
    float    weakFieldB;
    float    nearDensity;
    uint32_t maskWidth;     // hidden-area mask (0 = none)
    uint32_t maskHeight;
};
static_assert(sizeof(PushGenerate) == 40, "PushGenerate must match the shader's push block");

struct PushFixup
{
    uint32_t workgroupSize;
    uint32_t maxSamples;
};
static_assert(sizeof(PushFixup) == 8, "PushFixup must match the shader's push block");

struct PushTransport
{
    uint32_t width;
    uint32_t height;
    uint32_t maxSamples;
    uint32_t pad3;
    float    jitterX;
    float    jitterY;
    uint32_t pad1;
    uint32_t previewSteps;
    uint32_t frameIndex;
    uint32_t pad0;
};
static_assert(sizeof(PushTransport) == 40, "PushTransport must match the shader's push block");

struct PushReconstruct
{
    uint32_t width;
    uint32_t height;
};
static_assert(sizeof(PushReconstruct) == 8, "PushReconstruct must match the shader's push block");


} // namespace

void SparseRenderer::Init(const InitInfo& info)
{
    m_device          = info.gpu.device;
    m_allocator       = info.gpu.allocator;
    m_extent          = info.extent;
    m_outputImage     = info.outputImage;
    m_outputImageView = info.outputImageView;
    m_bh              = info.blackHoleRenderer;
    m_sky             = info.skyRenderer;

    // Camera UBO
    m_cameraUBO.Create(info.gpu.allocator, sizeof(CameraData),
                       VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                       VMA_MEMORY_USAGE_CPU_TO_GPU);

    CreateTargets(info);
    // The hidden-area mask buffer is always bound; without a mask it is one zero word.
    CreateHiddenMaskBuffer(nullptr, 0, 0);

    m_singlePrecision = info.singlePrecision;
    m_pipelineCache   = info.gpu.pipelineCache;

    CreatePipelines(info.gpu.device, *info.gpu.pipelineCache);

    m_genDS  = info.gpu.descriptorAllocator->Allocate(info.gpu.device, m_generate.SetLayout(0));
    m_fixDS  = info.gpu.descriptorAllocator->Allocate(info.gpu.device, m_fixup.SetLayout(0));
    m_trDS0  = info.gpu.descriptorAllocator->Allocate(info.gpu.device, m_transport.SetLayout(0));
    m_trDS1  = info.gpu.descriptorAllocator->Allocate(info.gpu.device, m_transport.SetLayout(1));
    m_trDS2  = info.gpu.descriptorAllocator->Allocate(info.gpu.device, m_transport.SetLayout(2));
    m_recDS  = info.gpu.descriptorAllocator->Allocate(info.gpu.device, m_reconstruct.SetLayout(0));

    WriteDescriptors(info.gpu.device, info);

    SetQuality(m_quality);
    m_density = m_qualityParams.initialDensity;
    m_needsReset = true;


    LOG_INFO("SparseRenderer initialized ({}x{}, {})",
             m_extent.width, m_extent.height,
             m_singlePrecision ? "float32" : "float64");
}

void SparseRenderer::Shutdown(VkDevice device, VmaAllocator allocator)
{
    if (device == VK_NULL_HANDLE)
        return;

    DestroyPipelines(device);

    DestroyTargets(device, allocator);

    m_hiddenMaskBuf.Destroy(allocator);
    m_cameraUBO.Destroy(allocator);
}

void SparseRenderer::Resize(const InitInfo& info)
{
    // Simply recreate all targets. Pipelines/layouts are stable.
    DestroyTargets(info.gpu.device, info.gpu.allocator);
    m_extent          = info.extent;
    m_outputImage     = info.outputImage;
    m_outputImageView = info.outputImageView;
    CreateTargets(info);
    WriteDescriptors(info.gpu.device, info);


    m_needsReset = true;
    m_activeExtent = {};
    // Newly created images are in UNDEFINED layout — treat next Render() as
    // the first frame so transitions use UNDEFINED as oldLayout.
    m_frameIndex = 0;
}

// --------------------------------------------------------------------------
// Targets
// --------------------------------------------------------------------------
void SparseRenderer::CreateTargets(const InitInfo& info)
{
    const auto w = info.extent.width;
    const auto h = info.extent.height;

    // Written only by the compute passes.
    m_accumColor.Create(info.gpu.allocator, info.gpu.device, w, h, kAccumFormat, VK_IMAGE_USAGE_STORAGE_BIT);
    m_sampleMap.Create(info.gpu.allocator, info.gpu.device, w, h, kMaskFormat, VK_IMAGE_USAGE_STORAGE_BIT);

    const uint32_t maxSamples = w * h;
    m_sampleListBuf.Create(info.gpu.allocator, sizeof(uint32_t) * maxSamples,
                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                           VMA_MEMORY_USAGE_GPU_ONLY);
    m_sampleCountBuf.Create(info.gpu.allocator, sizeof(uint32_t) * 4,
                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                            VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                            VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                            VMA_MEMORY_USAGE_GPU_ONLY);
}

void SparseRenderer::DestroyTargets(VkDevice device, VmaAllocator allocator)
{
    m_accumColor.Destroy(allocator, device);
    m_sampleMap.Destroy(allocator, device);
    m_sampleListBuf.Destroy(allocator);
    m_sampleCountBuf.Destroy(allocator);
}

// --------------------------------------------------------------------------
// Pipeline creation — descriptor set layouts come from SPIRV-Reflect so the
// HLSL is the source of truth for what the shader uses.
// --------------------------------------------------------------------------
void SparseRenderer::CreatePipelines(VkDevice device, PipelineCache& cache)
{
    m_generate.Create(device, &cache, "Shaders/Progressive/GenerateSamples.spv", 1);
    m_fixup.Create(device, &cache, "Shaders/Progressive/FixupIndirect.spv", 1);
    m_transport.Create(device, &cache,
                       m_singlePrecision ? "Shaders/Progressive/SparseTransportF32.spv"
                                         : "Shaders/Progressive/SparseTransport.spv", 3);
    m_reconstruct.Create(device, &cache, "Shaders/Progressive/Reconstruct.spv", 1);
}

void SparseRenderer::DestroyPipelines(VkDevice device)
{
    m_generate.Destroy(device);
    m_fixup.Destroy(device);
    m_transport.Destroy(device);
    if (m_transportF64Ready)
    {
        m_transportF64.Destroy(device);
        m_transportF64Ready = false;
    }
    m_reconstruct.Destroy(device);
}

// --------------------------------------------------------------------------
// Descriptor writes — recall these every time the backing images change
// (init + resize).
// --------------------------------------------------------------------------
void SparseRenderer::WriteDescriptors(VkDevice device, const InitInfo& info)
{
    // Images / buffers used across multiple sets.
    VkDescriptorBufferInfo sampleListInfo{};
    sampleListInfo.buffer = m_sampleListBuf.GetBuffer();
    sampleListInfo.offset = 0;
    sampleListInfo.range  = m_sampleListBuf.GetSize();

    VkDescriptorBufferInfo sampleCountInfo{};
    sampleCountInfo.buffer = m_sampleCountBuf.GetBuffer();
    sampleCountInfo.offset = 0;
    sampleCountInfo.range  = m_sampleCountBuf.GetSize();

    VkDescriptorImageInfo accumInfo{};
    accumInfo.imageView   = m_accumColor.GetView();
    accumInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo sampleMapInfo{};
    sampleMapInfo.imageView   = m_sampleMap.GetView();
    sampleMapInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo outputInfo{};
    outputInfo.imageView   = m_outputImageView;
    outputInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorBufferInfo camInfo{};
    camInfo.buffer = m_cameraUBO.GetBuffer();
    camInfo.offset = 0;
    camInfo.range  = sizeof(CameraData);

    VkDescriptorBufferInfo bhInfo{};
    bhInfo.buffer = m_bh->GetUBO();
    bhInfo.offset = 0;
    bhInfo.range  = m_bh->GetUBOSize();

    VkDescriptorImageInfo skyImageInfo{};
    skyImageInfo.imageView   = m_sky->GetCubemapView();
    skyImageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkDescriptorImageInfo skySamplerInfo{};
    skySamplerInfo.sampler = m_sky->GetSampler();

    std::array<VkWriteDescriptorSet, 26> writes{};
    uint32_t n = 0;

    // Generate set
    writes[n++] = MakeBufferWrite(m_genDS, 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &sampleListInfo);
    writes[n++] = MakeBufferWrite(m_genDS, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &sampleCountInfo);
    writes[n++] = MakeImageWrite (m_genDS, 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  &sampleMapInfo);
    // Weak-field split: this pass also shades the far-field rays (see the shader).
    writes[n++] = MakeBufferWrite(m_genDS, 3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &camInfo);
    writes[n++] = MakeBufferWrite(m_genDS, 4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &bhInfo);
    writes[n++] = MakeImageWrite (m_genDS, 5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  &accumInfo);
    writes[n++] = MakeImageWrite (m_genDS, 6, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,  &skyImageInfo);
    writes[n++] = MakeImageWrite (m_genDS, 7, VK_DESCRIPTOR_TYPE_SAMPLER,        &skySamplerInfo);
    VkDescriptorBufferInfo maskInfo{m_hiddenMaskBuf.GetBuffer(), 0, VK_WHOLE_SIZE};
    writes[n++] = MakeBufferWrite(m_genDS, 8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &maskInfo);

    // Fixup set
    writes[n++] = MakeBufferWrite(m_fixDS, 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &sampleCountInfo);

    // Transport sets
    writes[n++] = MakeBufferWrite(m_trDS0, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &camInfo);
    writes[n++] = MakeBufferWrite(m_trDS0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &sampleListInfo);
    writes[n++] = MakeBufferWrite(m_trDS0, 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &sampleCountInfo);
    writes[n++] = MakeImageWrite (m_trDS0, 3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  &accumInfo);
    writes[n++] = MakeBufferWrite(m_trDS1, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &bhInfo);
    writes[n++] = MakeImageWrite (m_trDS2, 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,  &skyImageInfo);
    writes[n++] = MakeImageWrite (m_trDS2, 1, VK_DESCRIPTOR_TYPE_SAMPLER,        &skySamplerInfo);

    // Reconstruct set — spatial fill only (preview). Bindings match the
    // simplified Reconstruct.hlsl: 0 accumColor, 1 sampleMap, 2 output, all
    // storage images. Temporal reprojection / prevFrame / camera were removed.
    writes[n++] = MakeImageWrite (m_recDS, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &accumInfo);
    writes[n++] = MakeImageWrite (m_recDS, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &sampleMapInfo);
    writes[n++] = MakeImageWrite (m_recDS, 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &outputInfo);

    vkUpdateDescriptorSets(device, n, writes.data(), 0, nullptr);
}

// --------------------------------------------------------------------------
// Hidden-area mask
// --------------------------------------------------------------------------
void SparseRenderer::CreateHiddenMaskBuffer(const uint8_t* mask, uint32_t width, uint32_t height)
{
    const bool on = mask != nullptr && width > 0 && height > 0;
    const size_t words = on ? (static_cast<size_t>(width) * height + 31) / 32 : 1;
    m_hiddenMaskBuf.Create(m_allocator, words * sizeof(uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                           VMA_MEMORY_USAGE_CPU_TO_GPU);
    std::vector<uint32_t> bits(words, 0u);
    if (on)
        for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i)
            if (mask[i])
                bits[i >> 5] |= 1u << (i & 31u);
    void* dst = m_hiddenMaskBuf.Map(m_allocator);
    std::memcpy(dst, bits.data(), words * sizeof(uint32_t));
    m_hiddenMaskBuf.Flush(m_allocator);
    m_hiddenMaskBuf.Unmap(m_allocator);
    m_hiddenMaskW = on ? width : 0u;
    m_hiddenMaskH = on ? height : 0u;
}

void SparseRenderer::SetHiddenAreaMask(const uint8_t* mask, uint32_t width, uint32_t height)
{
    // The old buffer may still be read by a frame in flight; this is a setup-time call.
    vkDeviceWaitIdle(m_device);
    m_hiddenMaskBuf.Destroy(m_allocator);
    CreateHiddenMaskBuffer(mask, width, height);
    VkDescriptorBufferInfo maskInfo{m_hiddenMaskBuf.GetBuffer(), 0, VK_WHOLE_SIZE};
    const VkWriteDescriptorSet w = MakeBufferWrite(m_genDS, 8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &maskInfo);
    vkUpdateDescriptorSets(m_device, 1, &w, 0, nullptr);
}

// --------------------------------------------------------------------------
// Quality presets
// --------------------------------------------------------------------------
void SparseRenderer::SetQuality(QualityPreset q)
{
    m_quality = q;
    switch (q)
    {
        case QualityPreset::UltraFast:
            m_qualityParams = {1.0f / 64.0f, 4.0f};
            break;
        case QualityPreset::Fast:
            m_qualityParams = {1.0f / 16.0f, 2.0f};
            break;
        case QualityPreset::Balanced:
            m_qualityParams = {1.0f / 4.0f, 2.0f};
            break;
        case QualityPreset::Quality:
            m_qualityParams = {1.0f, 1.0f};
            break;
    }
}

void SparseRenderer::SetActiveExtent(uint32_t width, uint32_t height)
{
    if (width == 0 || height == 0)
    {
        m_activeExtent = {};
        return;
    }
    m_activeExtent = {std::min(width, m_extent.width), std::min(height, m_extent.height)};
}

VkExtent2D SparseRenderer::GetActiveExtent() const
{
    return (m_activeExtent.width != 0) ? m_activeExtent : m_extent;
}

void SparseRenderer::UpdateDensity(bool cameraMoved)
{
    if (m_fixedDensity > 0.0f)
    {
        m_density = std::min(m_fixedDensity, 1.0f);
        m_framesSinceInvalidation = 0;
        m_needsReset = false;
        return;
    }
    if (cameraMoved || m_needsReset)
    {
        m_density = m_qualityParams.initialDensity;
        m_framesSinceInvalidation = 0;
        m_needsReset = false;
    }
    else
    {
        m_density = std::min(1.0f, m_density * m_qualityParams.refinementMultiplier);
        ++m_framesSinceInvalidation;
    }
}

// --------------------------------------------------------------------------
// Barrier helper
// --------------------------------------------------------------------------
void SparseRenderer::BarrierImage(VkCommandBuffer cmd, VkImage image,
                                VkImageLayout oldLayout, VkImageLayout newLayout,
                                VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                                VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess,
                                VkImageAspectFlags aspect)
{
    CmdImageBarrier(cmd, image, oldLayout, newLayout, srcStage, srcAccess, dstStage, dstAccess, aspect);
}

// --------------------------------------------------------------------------
// Render
// --------------------------------------------------------------------------
void SparseRenderer::Render(VkCommandBuffer cmd, const CameraData& camData,
                            bool cameraMoved)
{
    RenderBegin(cmd, camData, cameraMoved);
    RenderTrace(cmd);
    RenderEnd(cmd);
}

void SparseRenderer::RenderBegin(VkCommandBuffer cmd, const CameraData& camData,
                                 bool cameraMoved)
{
    UpdateDensity(cameraMoved);

    // --- Camera UBO upload (Reconstruct reads camera.invViewProj for temporal
    // reprojection, so it is needed on both the HLSL and backend paths).
    CmdUpdateUniform(cmd, m_cameraUBO.GetBuffer(), &camData, static_cast<uint32_t>(sizeof(CameraData)));

    // The active extent (<= the allocated one) is what every pass below renders:
    // the shaders take the frame size from push constants, never from the images.
    const VkExtent2D active = GetActiveExtent();
    const uint32_t w = active.width;
    const uint32_t h = active.height;
    const uint32_t maxSamples = w * h;

    // --- Transition render targets to their required layouts.
    //
    // On the very first frame all images are genuinely uninitialized so
    // UNDEFINED is correct. On subsequent frames we must use the actual
    // layout each image was left in at the end of the previous frame,
    // otherwise the driver is permitted to discard the contents — which
    // would destroy the prev-frame buffer.
    //
    // End-of-frame layout state after Render() returns:
    //   m_accumColor  -> GENERAL           (last write: SparseTransport)
    //   m_sampleMap   -> GENERAL           (last write: GenerateSamples / SparseTransport)
    //   m_outputImage -> GENERAL           (restored via barrier after copy)

    const bool firstFrame = (m_frameIndex == 0);

    // accumColor — fully rewritten each frame, UNDEFINED is safe even on
    // subsequent frames, but using GENERAL avoids any implicit discard.
    BarrierImage(cmd, m_accumColor.GetImage(),
                 firstFrame ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL,
                 VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                 VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT);

    // sampleMap — per-frame flag, fully overwritten; same reasoning.
    BarrierImage(cmd, m_sampleMap.GetImage(),
                 firstFrame ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL,
                 VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                 VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT);


    // outputImage — fully rewritten by Reconstruct; GENERAL from previous
    // frame's restore barrier (or UNDEFINED on first frame).
    BarrierImage(cmd, m_outputImage,
                 firstFrame ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL,
                 VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT);

    // --- Reset sample count buffer to zero each frame.
    vkCmdFillBuffer(cmd, m_sampleCountBuf.GetBuffer(), 0,
                    m_sampleCountBuf.GetSize(), 0);

    // Barrier so the shader sees the zeroed counter.
    {
        VkBufferMemoryBarrier2 bb{};
        bb.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
        bb.srcStageMask  = VK_PIPELINE_STAGE_2_CLEAR_BIT;
        bb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        bb.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        bb.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
        bb.buffer = m_sampleCountBuf.GetBuffer();
        bb.offset = 0;
        bb.size = VK_WHOLE_SIZE;

        VkDependencyInfo dep{};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.bufferMemoryBarrierCount = 1;
        dep.pBufferMemoryBarriers = &bb;
        vkCmdPipelineBarrier2(cmd, &dep);
    }

    // --- Pass 1: GenerateSamples
    m_generate.Bind(cmd, &m_genDS, 1);
    PushGenerate pg{};
    pg.width        = w;
    pg.height       = h;
    pg.frameIndex   = m_frameIndex;
    pg.density      = m_density;
    pg.resetAccum   = cameraMoved ? 1u : 0u;
    pg.maxSamples   = maxSamples;
    pg.weakFieldB   = m_weakFieldB;
    // Automatic split (desktop): the integrated rays keep the progressive density ramp.
    pg.nearDensity  = m_weakFieldB < 0.0f ? m_density : m_nearDensity;
    pg.maskWidth    = m_hiddenMaskW;
    pg.maskHeight   = m_hiddenMaskH;
    m_generate.Push(cmd, pg);
    vkCmdDispatch(cmd, (w + 7) / 8, (h + 7) / 8, 1);

    // Barrier: Generate -> Fixup (count ssbo)
    CmdComputeBarrier(cmd);

    // --- Pass 2: FixupIndirect
    m_fixup.Bind(cmd, &m_fixDS, 1);
    PushFixup pf{};
    pf.workgroupSize = 64;
    pf.maxSamples    = maxSamples;
    m_fixup.Push(cmd, pf);
    vkCmdDispatch(cmd, 1, 1, 1);

    // Barrier: Fixup -> Transport (count + indirect read)
    CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
                     VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);

}

void SparseRenderer::RenderTrace(VkCommandBuffer cmd)
{
    const VkExtent2D active = GetActiveExtent();
    const uint32_t w = active.width;
    const uint32_t h = active.height;
    const uint32_t maxSamples = w * h;

    // --- Pass 3: SparseTransport (indirect)
    const VkDescriptorSet trSets[] = {m_trDS0, m_trDS1, m_trDS2};
    const bool useF64 = m_singlePrecision && m_farCamera;
    if (useF64 && !m_transportF64Ready)
    {
        m_transportF64.CreateSharingLayout(m_device, m_pipelineCache, "Shaders/Progressive/SparseTransport.spv", m_transport);
        m_transportF64Ready = true;
        LOG_INFO("SparseRenderer: camera beyond {:g} world units, tracing the preview in float64", kFloat32MaxRadius);
    }
    const ComputePass& transport = useF64 ? m_transportF64 : m_transport;
    transport.Bind(cmd, trSets, 3);
    // No jitter: the preview keeps no history to average it, so a per-frame sub-pixel offset
    // only made every edge and lensed star shimmer (and the settled picture froze on a random
    // phase). Rays go through the pixel centre, like the weak-field pixels.
    PushTransport pt{ w, h, maxSamples, 0u, 0.0f, 0.0f, 0u, m_previewSteps, m_frameIndex, 0u };
    transport.Push(cmd, pt);
    vkCmdDispatchIndirect(cmd, m_sampleCountBuf.GetBuffer(),
                          sizeof(uint32_t) /* skip count, point at indirect args */);
}

void SparseRenderer::RenderEnd(VkCommandBuffer cmd)
{
    const VkExtent2D active = GetActiveExtent();
    const uint32_t w = active.width;
    const uint32_t h = active.height;

    // Barrier: Transport -> Reconstruct (accum + mask)
    CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);

    RecordReconstruct(cmd, w, h);
}

// --------------------------------------------------------------------------
// RecordReconstruct — spatial fill (preview) + per-frame counter. Shared by the
// HLSL and backend sparse paths. Assumes on entry: accumColor/sampleMap
// GENERAL-readable, output GENERAL-writable. No temporal history / prevFrame —
// the sparse path is a rough framing preview, not the final image. Output is
// left in GENERAL (compute write); the caller's swapchain blit barriers it.
// --------------------------------------------------------------------------
void SparseRenderer::RecordReconstruct(VkCommandBuffer cmd, uint32_t w, uint32_t h)
{
    m_reconstruct.Bind(cmd, &m_recDS, 1);
    PushReconstruct pr{ w, h };
    m_reconstruct.Push(cmd, pr);
    vkCmdDispatch(cmd, (w + 7) / 8, (h + 7) / 8, 1);

    ++m_frameIndex;
}

} // namespace bhr
