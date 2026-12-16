#include "TileRenderer.h"
#include "BlackHole/UnitCosts.h"
#include "Renderer/BloomCommon.h"
#include "Renderer/VkHelpers.h"

#include "Trace/TracedBodyGpu.h"
#include "FlatSpace/SkyRenderer.h"
#include "Renderer/DescriptorAllocator.h"
#include "Renderer/PipelineCache.h"
#include "Utils/Log.h"
#include "Utils/Env.h"
#include "Renderer/VkCheck.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <vector>

namespace bhr {

namespace {

constexpr VkFormat kHdrFormat   = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kUintFormat  = VK_FORMAT_R32_UINT;
constexpr VkFormat kFloatFormat = VK_FORMAT_R32_SFLOAT;

// Must match the PushTile struct in TileTransport.hlsl and AnalyticShadow.hlsl.
struct PushTileInfo
{
    uint32_t offsetX;
    uint32_t offsetY;
    uint32_t tileWidth;
    uint32_t tileHeight;
    uint32_t frameWidth;
    uint32_t frameHeight;
    uint32_t tileIndex;
    uint32_t totalTiles;
};
static_assert(sizeof(PushTileInfo) == 32, "PushTileInfo must match HLSL TileInfo");

// Must match Shaders/Composite/Tonemap.hlsl Push.
struct PushTonemap
{
    uint32_t width;
    uint32_t height;
    uint32_t debugView;
    float    exposureEV;
    uint32_t maxStepBudget;
    float    bloomIntensity;
    float    maxClosestR;
    uint32_t maxSsaaSamples;
    float    headroom;
};
static_assert(sizeof(PushTonemap) == 36, "PushTonemap layout mismatch");

} // namespace

void TileRenderer::Init(const InitInfo& info)
{
    m_device      = info.gpu.device;
    m_allocator   = info.gpu.allocator;
    m_extent      = info.extent;
    m_outputImage = info.outputImage;
    m_outputView  = info.outputImageView;
    m_bodyGpu     = info.bodyGpu;
    m_params      = info.params;
    m_sky         = info.skyRenderer;

    m_cameraUBO.Create(info.gpu.allocator, sizeof(CameraData),
                       VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                       VMA_MEMORY_USAGE_CPU_TO_GPU);

    CreateTargets(info);

    CreatePipelines(info.gpu.device, *info.gpu.pipelineCache);

    m_trDS0 = info.gpu.descriptorAllocator->Allocate(info.gpu.device, m_transport.SetLayout(0));
    m_trDS1 = info.gpu.descriptorAllocator->Allocate(info.gpu.device, m_transport.SetLayout(1));
    m_trDS2 = info.gpu.descriptorAllocator->Allocate(info.gpu.device, m_transport.SetLayout(2));
    m_trDS3 = info.gpu.descriptorAllocator->Allocate(info.gpu.device, m_transport.SetLayout(3));
    m_tmDS  = info.gpu.descriptorAllocator->Allocate(info.gpu.device, m_tonemap.SetLayout(0));

    WriteDescriptors(info.gpu.device, info);

    QueryDeviceLimits(info.gpu.physicalDevice);
    {
        VkQueryPoolCreateInfo qi{};
        qi.sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        qi.queryType  = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = kTsSlots * (1u + kCostClasses);
        if (vkCreateQueryPool(info.gpu.device, &qi, nullptr, &m_tsPool) != VK_SUCCESS)
        {
            m_tsPool = VK_NULL_HANDLE;
            LOG_WARN("TileRenderer: no timestamp query pool; the trace scheduler stays at one unit per frame");
        }
        for (auto& sl : m_tsSlots) sl = TsSlot{};
    }

    LOG_INFO("TileRenderer initialized ({}x{}, GPU '{}' ~{} concurrent threads)",
             m_extent.width, m_extent.height,
             m_gpuName, m_concurrentThreads);
}

void TileRenderer::QueryDeviceLimits(VkPhysicalDevice physicalDevice)
{
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physicalDevice, &props);
    m_gpuName    = props.deviceName;
    m_tsPeriodNs = props.limits.timestampPeriod > 0.0f ? props.limits.timestampPeriod : 1.0;

    // How many threads the GPU keeps resident at once (to report how many units
    // fill it). Vendor extensions only need to be SUPPORTED for the query.
    uint32_t extCount = 0;
    vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extCount, nullptr);
    std::vector<VkExtensionProperties> exts(extCount);
    vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extCount, exts.data());
    auto has = [&](const char* name) {
        for (const auto& e : exts)
            if (std::strcmp(e.extensionName, name) == 0) return true;
        return false;
    };

    m_concurrentThreads = 65536; // unknown vendor: assume a mid-size GPU
    if (has(VK_NV_SHADER_SM_BUILTINS_EXTENSION_NAME))
    {
        VkPhysicalDeviceShaderSMBuiltinsPropertiesNV sm{};
        sm.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SM_BUILTINS_PROPERTIES_NV;
        VkPhysicalDeviceProperties2 p2{};
        p2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        p2.pNext = &sm;
        vkGetPhysicalDeviceProperties2(physicalDevice, &p2);
        if (sm.shaderSMCount > 0 && sm.shaderWarpsPerSM > 0)
            m_concurrentThreads = sm.shaderSMCount * sm.shaderWarpsPerSM * 32u;
    }
    else if (has(VK_AMD_SHADER_CORE_PROPERTIES_EXTENSION_NAME))
    {
        VkPhysicalDeviceShaderCorePropertiesAMD core{};
        core.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_CORE_PROPERTIES_AMD;
        VkPhysicalDeviceProperties2 p2{};
        p2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        p2.pNext = &core;
        vkGetPhysicalDeviceProperties2(physicalDevice, &p2);
        const uint64_t t = static_cast<uint64_t>(core.shaderEngineCount) * core.shaderArraysPerEngineCount
                         * core.computeUnitsPerShaderArray * core.simdPerComputeUnit
                         * core.wavefrontsPerSimd * core.wavefrontSize;
        if (t > 0) m_concurrentThreads = static_cast<uint32_t>(std::min<uint64_t>(t, 1u << 24));
    }
}

uint64_t TileRenderer::EstimateTargetBytes(uint32_t w, uint32_t h)
{
    // hdr 8 + hitMask 4 + stepCount 4 + closestR 4 + ssaaCount 4 + escapeDir 8 = 32 B/px,
    // bloom pyramid ~3 B/px, the app's display image 8 B/px.
    return static_cast<uint64_t>(w) * h * 43u;
}

void TileRenderer::RebindOutput(const InitInfo& info)
{
    m_outputImage = info.outputImage;
    m_outputView  = info.outputImageView;
    WriteDescriptors(info.gpu.device, info);
}

void TileRenderer::SeedUnitCosts(const double (&ms)[kCostClasses], int ssaa)
{
    for (int c = 0; c < kCostClasses; ++c)
        m_costMs[c] = std::max(0.0, ms[c]);
    MonotoneUnitCosts(m_costMs, kCostClasses);    // a stored glitch must not admit every unit in one frame
    m_costSsaa = ssaa;
}

double TileRenderer::GetProgress() const
{
    if (m_complete) return 1.0;
    const uint64_t total = GetTotalPixels();
    return total ? static_cast<double>(GetTracedPixels()) / static_cast<double>(total) : 0.0;
}

uint64_t TileRenderer::GetTracedPixels() const
{
    const uint64_t w = m_extent.width, h = m_extent.height;
    if (m_complete) return w * h;
    const uint64_t cursor = std::min<uint64_t>(m_bandCursor, h);
    uint64_t traced = cursor * w;
    if (!m_analyticMode && cursor < h)   // bounded units walk the current 8-row stripe left to right
        traced += static_cast<uint64_t>(m_bandColumn) * std::min<uint64_t>(8u, h - cursor);
    return std::min(traced, w * h);
}

double TileRenderer::GetTraceSeconds() const
{
    if (m_complete) return m_traceSeconds;
    if (m_traceStart == std::chrono::steady_clock::time_point{}) return 0.0;
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - m_traceStart).count();
}

void TileRenderer::CollectTimestamps()
{
    if (m_tsPool == VK_NULL_HANDLE) return;
    for (uint32_t slotIndex = 0; slotIndex < kTsSlots; ++slotIndex)
    {
        TsSlot& sl = m_tsSlots[slotIndex];
        if (!sl.pending || sl.frame + kTsLag > m_tsFrame)
            continue;
        uint64_t ts[1 + kCostClasses] = {};
        const VkResult r = vkGetQueryPoolResults(m_device, m_tsPool, slotIndex * (1u + kCostClasses),
                                                 1u + kCostClasses, sizeof(ts), ts, sizeof(uint64_t),
                                                 VK_QUERY_RESULT_64_BIT);
        if (r == VK_NOT_READY)
            continue;                    // try again next frame
        sl.pending = false;
        if (r != VK_SUCCESS)
            continue;

        double   totalMs    = 0.0;
        uint32_t totalUnits = 0;
        for (int c = 0; c < kCostClasses; ++c)
        {
            const double ms = (ts[c + 1] >= ts[c])
                ? static_cast<double>(ts[c + 1] - ts[c]) * m_tsPeriodNs * 1e-6 : 0.0;
            totalMs    += ms;
            totalUnits += sl.units[c];
            if (sl.units[c] == 0 || sl.classPixels[c] == 0 || ms <= 0.0)
                continue;
            // Normalised to a full-size unit: live frames may trace narrower units.
            const double sample = ms * static_cast<double>(m_unitPixels) / static_cast<double>(sl.classPixels[c]);
            double& cost = m_costMs[c];
            // Grow fast (an expensive region must shrink the next frames at once),
            // shrink slowly (one cheap frame must not let the next one overshoot).
            if (cost <= 0.0)        cost = sample;
            else if (sample > cost) cost = 0.4 * cost + 0.6 * sample;
            else                    cost = 0.85 * cost + 0.15 * sample;
        }
        MonotoneUnitCosts(m_costMs, kCostClasses);
        m_gpuMsTotal += totalMs;
        if (totalUnits > 0 && totalMs > 0.0)
        {
            m_lastTraceMs = totalMs;
            m_traceMsEma  = (m_traceMsEma <= 0.0) ? totalMs : 0.8 * m_traceMsEma + 0.2 * totalMs;
            const double pxs = static_cast<double>(sl.pixels) / (totalMs * 1e-3);
            m_pxPerSecEma = (m_pxPerSecEma <= 0.0) ? pxs : 0.8 * m_pxPerSecEma + 0.2 * pxs;
        }
    }
}

int TileRenderer::UnitCostClass(uint32_t x0, uint32_t y0, uint32_t width, uint32_t rows,
                                const CameraData& camData) const
{
    // Straight-line impact parameter of the unit's rays about the hole: the
    // closest any of its (unbent) rays passes to the centre. Bending only matters
    // near the hole, so this ranks units by cost well enough to size a frame.
    const auto&  p    = Params();
    const DVec3  c    = p.center;
    const DVec3  o    = DVec3(camData.positionWS);
    const double M    = std::max(p.mass, 1e-9);
    const double rInf = p.InfluenceRadius();
    constexpr double kRingImpactM = 9.0;   // shadow (~5.2 M) + photon ring + margin, in M
    const double w = static_cast<double>(m_extent.width);
    const double h = static_cast<double>(m_extent.height);

    auto impact = [&](double px, double py) {
        // Mirror ReconstructWorldRayF (Shaders/Common/Camera.hlsl).
        const float ndcX = static_cast<float>((px / w) * 2.0 - 1.0);
        const float ndcY = static_cast<float>(-((py / h) * 2.0 - 1.0));
        const Vec4  n  = camData.invViewProj * Vec4(ndcX, ndcY, 0.0f, 1.0f);
        const Vec4  f  = camData.invViewProj * Vec4(ndcX, ndcY, 1.0f, 1.0f);
        const DVec3 dn = DVec3(n.x, n.y, n.z) / static_cast<double>(n.w);
        const DVec3 df = DVec3(f.x, f.y, f.z) / static_cast<double>(f.w);
        DVec3 d = df - dn;
        const double len = std::sqrt(glm::dot(d, d));
        if (len < 1e-30) return 1e30;
        d /= len;
        const DVec3  oc    = c - o;
        const double along = glm::dot(oc, d);
        if (along <= 0.0) return std::sqrt(glm::dot(oc, oc));   // hole behind this ray
        const DVec3 perp = oc - d * along;
        return std::sqrt(glm::dot(perp, perp));
    };

    const double fx0 = x0 + 0.5, fy0 = y0 + 0.5;
    const double fx1 = static_cast<double>(x0 + width) - 0.5, fy1 = static_cast<double>(y0 + rows) - 0.5;
    double b = std::min(std::min(impact(fx0, fy0), impact(fx1, fy0)),
                        std::min(impact(fx0, fy1), impact(fx1, fy1)));
    // The hole's own screen position may fall INSIDE the unit (a distant hole can
    // be smaller than a unit): also test the rect point nearest to it.
    const Vec4 clip = camData.viewProj * Vec4(Vec3(c), 1.0f);
    if (clip.w > 0.0f)
    {
        const double sx = ( static_cast<double>(clip.x) / clip.w * 0.5 + 0.5) * w;
        const double sy = (-static_cast<double>(clip.y) / clip.w * 0.5 + 0.5) * h;
        b = std::min(b, impact(std::clamp(sx, fx0, fx1), std::clamp(sy, fy0, fy1)));
    }
    if (b < kRingImpactM * M) return 2;
    if (b < rInf)             return 1;
    return 0;
}

void TileRenderer::Shutdown(VkDevice device, VmaAllocator allocator)
{
    if (device == VK_NULL_HANDLE) return;

    if (m_tsPool != VK_NULL_HANDLE)
    {
        vkDestroyQueryPool(device, m_tsPool, nullptr);
        m_tsPool = VK_NULL_HANDLE;
    }

    DestroyPipelines(device);

    DestroyTargets(device, allocator);
    m_cameraUBO.Destroy(allocator);
}

void TileRenderer::Resize(const InitInfo& info)
{
    DestroyTargets(info.gpu.device, info.gpu.allocator);
    m_extent      = info.extent;
    m_outputImage = info.outputImage;
    m_outputView  = info.outputImageView;
    CreateTargets(info);
    WriteDescriptors(info.gpu.device, info);
}


// --------------------------------------------------------------------------
// Targets
// --------------------------------------------------------------------------
void TileRenderer::CreateTargets(const InitInfo& info)
{
    // STORAGE for the compute passes + TRANSFER_DST for the progressive
    // clear-to-black at the start of each sweep (vkCmdClearColorImage).
    const VkImageUsageFlags accUsage =
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    m_hdrColor.Create(info.gpu.allocator, info.gpu.device,
                      info.extent.width, info.extent.height,
                      kHdrFormat, accUsage);
    m_hitMask.Create(info.gpu.allocator, info.gpu.device,
                     info.extent.width, info.extent.height,
                     kUintFormat, accUsage);
    m_stepCount.Create(info.gpu.allocator, info.gpu.device,
                       info.extent.width, info.extent.height,
                       kUintFormat, accUsage);
    m_closestR.Create(info.gpu.allocator, info.gpu.device,
                      info.extent.width, info.extent.height,
                      kFloatFormat, accUsage);
    m_ssaaCount.Create(info.gpu.allocator, info.gpu.device,
                       info.extent.width, info.extent.height,
                       kUintFormat, accUsage);
    m_escapeDir.Create(info.gpu.allocator, info.gpu.device,
                       info.extent.width, info.extent.height,
                       kHdrFormat, accUsage);

    m_bloom.CreateImages(info.gpu.device, info.gpu.allocator, info.extent);

}

void TileRenderer::DestroyTargets(VkDevice device, VmaAllocator allocator)
{
    m_hdrColor.Destroy(allocator, device);
    m_hitMask.Destroy(allocator, device);
    m_stepCount.Destroy(allocator, device);
    m_closestR.Destroy(allocator, device);
    m_ssaaCount.Destroy(allocator, device);
    m_escapeDir.Destroy(allocator, device);
    m_bloom.DestroyImages(device, allocator);
}

// --------------------------------------------------------------------------
// Pipelines — descriptor set layouts + push ranges are all derived by
// SPIRV-Reflect directly from the compiled .spv files. No hand-maintained
// VkDescriptorSetLayoutBinding arrays, nothing to drift against the HLSL.
// --------------------------------------------------------------------------
void TileRenderer::CreatePipelines(VkDevice device, PipelineCache& cache)
{
    m_transport.Create(device, &cache, "Shaders/BlackHole/TileTransport.spv", 4);
    // Same bindings / push constants as Transport: its layout and descriptor sets.
    m_analytic.CreateSharingLayout(device, &cache, "Shaders/BlackHole/AnalyticShadow.spv", m_transport);
    m_tonemap.Create(device, &cache, "Shaders/Composite/Tonemap.spv", 1);
    // Bloom: the shared chain (Renderer/BloomPyramid)
    m_bloomPipes.Create(device, cache);
}

void TileRenderer::DestroyPipelines(VkDevice device)
{
    m_analytic.Destroy(device);    // before the layout it borrows
    m_transport.Destroy(device);
    m_tonemap.Destroy(device);
    m_bloomPipes.Destroy(device);
}

// --------------------------------------------------------------------------
// Descriptor writes
// --------------------------------------------------------------------------
void TileRenderer::WriteDescriptors(VkDevice device, const InitInfo& info) {
    VkDescriptorBufferInfo camInfo{};
    camInfo.buffer = m_cameraUBO.GetBuffer();
    camInfo.offset = 0;
    camInfo.range  = sizeof(CameraData);

    VkDescriptorBufferInfo bhInfo{};
    bhInfo.buffer = m_bodyGpu->GetUBO();
    bhInfo.offset = 0;
    bhInfo.range  = TracedBodyGpu::GetUBOSize();

    VkDescriptorImageInfo hdrInfo{};
    hdrInfo.imageView   = m_hdrColor.GetView();
    hdrInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo maskInfo{};
    maskInfo.imageView   = m_hitMask.GetView();
    maskInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo stepInfo{};
    stepInfo.imageView   = m_stepCount.GetView();
    stepInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo closestRInfo{};
    closestRInfo.imageView   = m_closestR.GetView();
    closestRInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo ssaaCountInfo{};
    ssaaCountInfo.imageView   = m_ssaaCount.GetView();
    ssaaCountInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo escapeDirInfo{};
    escapeDirInfo.imageView   = m_escapeDir.GetView();
    escapeDirInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo outInfo{};
    outInfo.imageView   = m_outputView;
    outInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo skyInfo{};
    skyInfo.sampler     = m_sky->GetSampler();
    skyInfo.imageView   = m_sky->GetCubemapView();
    skyInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkDescriptorImageInfo bloomLevel0Info{};
    bloomLevel0Info.imageView   = m_bloom.Level0View();
    bloomLevel0Info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    // Imported-mesh BVH (set 3). TracedBodyGpu always holds valid buffers (a
    // placeholder until a model is loaded), so these are never null.
    VkDescriptorBufferInfo meshNodeInfo{};
    meshNodeInfo.buffer = m_bodyGpu->GetMeshNodeBuffer();
    meshNodeInfo.range  = m_bodyGpu->GetMeshNodeBytes();
    VkDescriptorBufferInfo meshTriInfo{};
    meshTriInfo.buffer = m_bodyGpu->GetMeshTriBuffer();
    meshTriInfo.range  = m_bodyGpu->GetMeshTriBytes();

    std::array<VkWriteDescriptorSet, 40> writes{};
    uint32_t n = 0;

    // Transport DS0, DS1, DS2
    writes[n++] = MakeBufferWrite(m_trDS0, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &camInfo);
    writes[n++] = MakeImageWrite (m_trDS0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  &hdrInfo);
    writes[n++] = MakeImageWrite (m_trDS0, 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  &maskInfo);
    writes[n++] = MakeImageWrite (m_trDS0, 3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  &stepInfo);
    writes[n++] = MakeImageWrite (m_trDS0, 4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  &closestRInfo);
    writes[n++] = MakeImageWrite (m_trDS0, 5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  &ssaaCountInfo);
    writes[n++] = MakeImageWrite (m_trDS0, 6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  &escapeDirInfo);
    writes[n++] = MakeBufferWrite(m_trDS1, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &bhInfo);
    writes[n++] = MakeImageWrite (m_trDS2, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &skyInfo);
    if (m_trDS3 != VK_NULL_HANDLE)
    {
        writes[n++] = MakeBufferWrite(m_trDS3, 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &meshNodeInfo);
        writes[n++] = MakeBufferWrite(m_trDS3, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &meshTriInfo);
    }

    // Tonemap DS
    writes[n++] = MakeImageWrite (m_tmDS, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &hdrInfo);
    writes[n++] = MakeImageWrite (m_tmDS, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &maskInfo);
    writes[n++] = MakeImageWrite (m_tmDS, 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &stepInfo);
    writes[n++] = MakeImageWrite (m_tmDS, 3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &outInfo);
    writes[n++] = MakeImageWrite (m_tmDS, 4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &bloomLevel0Info);
    writes[n++] = MakeImageWrite (m_tmDS, 5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &closestRInfo);
    writes[n++] = MakeImageWrite (m_tmDS, 6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ssaaCountInfo);
    writes[n++] = MakeImageWrite (m_tmDS, 7, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &escapeDirInfo);

    vkUpdateDescriptorSets(device, n, writes.data(), 0, nullptr);

    // The bloom chain reads the HDR image and owns its mip levels.
    m_bloom.Bind(device, *info.gpu.descriptorAllocator, m_bloomPipes, m_hdrColor.GetView());
}

// --------------------------------------------------------------------------
// Barriers
// --------------------------------------------------------------------------
void TileRenderer::BarrierImage(VkCommandBuffer cmd, VkImage image,
                                VkImageLayout oldLayout, VkImageLayout newLayout,
                                VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                                VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess,
                                VkImageAspectFlags aspect)
{
    CmdImageBarrier(cmd, image, oldLayout, newLayout, srcStage, srcAccess, dstStage, dstAccess, aspect);
}

void TileRenderer::TileBarrier(VkCommandBuffer cmd)
{
    // Compute writes of one pass visible to the next (the sweep's clear has its own barrier).
    CmdComputeBarrier(cmd);
}

// --------------------------------------------------------------------------
// Render
// --------------------------------------------------------------------------
void TileRenderer::Render(VkCommandBuffer cmd, const CameraData& camData)
{
    // Upload camera UBO.
    CmdUpdateUniform(cmd, m_cameraUBO.GetBuffer(), &camData, static_cast<uint32_t>(sizeof(CameraData)));

    const uint32_t w = m_extent.width;
    const uint32_t h = m_extent.height;

    // Progressive sweep: on Restart() the accumulation buffers are discarded and
    // cleared to black; otherwise we PRESERVE the tiles rendered on previous
    // frames (GENERAL -> GENERAL). The output image is fully rewritten by the
    // tonemap every frame, so it is always discarded (UNDEFINED).
    const VkImageLayout         accOld = m_needsClear ? VK_IMAGE_LAYOUT_UNDEFINED
                                                      : VK_IMAGE_LAYOUT_GENERAL;
    const VkPipelineStageFlags2 accSrcStage = m_needsClear
        ? VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT
        : VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    const VkAccessFlags2 accSrcAccess = m_needsClear
        ? 0 : (VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    // When clearing, the destination is the transfer-stage clear; otherwise the compute tile passes.
    const VkPipelineStageFlags2 accDstStage = m_needsClear
        ? VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT      // the clears, and the copy of a seed image
        : VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    const VkAccessFlags2 accDstAccess = m_needsClear
        ? VK_ACCESS_2_TRANSFER_WRITE_BIT
        : (VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT);

    BarrierImage(cmd, m_hdrColor.GetImage(), accOld, VK_IMAGE_LAYOUT_GENERAL,
                 accSrcStage, accSrcAccess, accDstStage, accDstAccess,
                 VK_IMAGE_ASPECT_COLOR_BIT);
    BarrierImage(cmd, m_hitMask.GetImage(), accOld, VK_IMAGE_LAYOUT_GENERAL,
                 accSrcStage, accSrcAccess, accDstStage, accDstAccess,
                 VK_IMAGE_ASPECT_COLOR_BIT);
    BarrierImage(cmd, m_stepCount.GetImage(), accOld, VK_IMAGE_LAYOUT_GENERAL,
                 accSrcStage, accSrcAccess, accDstStage, accDstAccess,
                 VK_IMAGE_ASPECT_COLOR_BIT);
    BarrierImage(cmd, m_closestR.GetImage(), accOld, VK_IMAGE_LAYOUT_GENERAL,
                 accSrcStage, accSrcAccess, accDstStage, accDstAccess,
                 VK_IMAGE_ASPECT_COLOR_BIT);
    BarrierImage(cmd, m_ssaaCount.GetImage(), accOld, VK_IMAGE_LAYOUT_GENERAL,
                 accSrcStage, accSrcAccess, accDstStage, accDstAccess,
                 VK_IMAGE_ASPECT_COLOR_BIT);
    BarrierImage(cmd, m_escapeDir.GetImage(), accOld, VK_IMAGE_LAYOUT_GENERAL,
                 accSrcStage, accSrcAccess, accDstStage, accDstAccess,
                 VK_IMAGE_ASPECT_COLOR_BIT);
    // The output image transition lives in RecordComposite (it is the only
    // writer of that image), so it is shared by the live path and the
    // screenshot path that re-runs the composite alone.

    // Clear the accumulation buffers to black at the start of a sweep so that
    // not-yet-rendered tiles read as black until the sweep reaches them.
    if (m_needsClear)
    {
        VkClearColorValue black{};   // all-zero: 0.0f for HDR, 0u for the uint aux
        VkImageSubresourceRange range{};
        range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        range.levelCount = 1;
        range.layerCount = 1;
        if (m_seedImage != VK_NULL_HANDLE)
        {
            // Keep the picture that was on screen (the preview) under the units that are traced.
            CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                             VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            VkImageCopy copy{};
            copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.dstSubresource = copy.srcSubresource;
            copy.extent         = {w, h, 1};
            vkCmdCopyImage(cmd, m_seedImage, VK_IMAGE_LAYOUT_GENERAL, m_hdrColor.GetImage(), VK_IMAGE_LAYOUT_GENERAL,
                           1, &copy);
            m_seedImage = VK_NULL_HANDLE;
        }
        else
            vkCmdClearColorImage(cmd, m_hdrColor.GetImage(),  VK_IMAGE_LAYOUT_GENERAL, &black, 1, &range);
        vkCmdClearColorImage(cmd, m_hitMask.GetImage(),   VK_IMAGE_LAYOUT_GENERAL, &black, 1, &range);
        vkCmdClearColorImage(cmd, m_stepCount.GetImage(), VK_IMAGE_LAYOUT_GENERAL, &black, 1, &range);
        vkCmdClearColorImage(cmd, m_ssaaCount.GetImage(), VK_IMAGE_LAYOUT_GENERAL, &black, 1, &range);
        vkCmdClearColorImage(cmd, m_escapeDir.GetImage(), VK_IMAGE_LAYOUT_GENERAL, &black, 1, &range);

        // Clear closestR to 1e30 so unrendered tiles read as "untraced" in the heatmap.
        VkClearColorValue farValue{};
        farValue.float32[0] = 1e30f;
        vkCmdClearColorImage(cmd, m_closestR.GetImage(), VK_IMAGE_LAYOUT_GENERAL, &farValue, 1, &range);

        // The clear (transfer) writes must be visible to the tile compute passes.
        CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);

        m_needsClear = false;
    }

    // --- Trace the frame in BANDS, one band per rendered frame ---
    // Runs until the cursor reaches the bottom after a Restart(); then idles (only the
    // composite below re-runs, for debug-view / exposure changes). See m_bandCursor
    // in the header for why this is not one full-frame dispatch.
    const bool unitScheduled = !m_complete && !m_analyticMode;
    if (!m_complete && m_traceStart == std::chrono::steady_clock::time_point{})
        m_traceStart = std::chrono::steady_clock::now();

    if (unitScheduled)
    {
        TraceUnits(cmd, camData);
    }
    else if (!m_complete)
    {
        // Analytic mode keeps the original schedule: one band per frame.
        // Adapt the band height to what the GPU actually managed. With the frame
        // loop throttled by the in-flight fences, the time between two consecutive
        // band submissions IS the band's GPU time (plus a little). Aim for ~80 ms:
        // far below the 2 s watchdog, short enough that the UI stays responsive, long
        // enough that dispatch overhead is negligible. Shrink fast, grow gently.
        const auto now = std::chrono::steady_clock::now();
        if (m_bandRows == 0)
            m_bandRows = std::max(8u, (h / 64u + 7u) & ~7u);          // cautious first band
        else if (m_bandTimed)
        {
            const double ms = std::chrono::duration<double, std::milli>(now - m_bandStart).count();
            const double target = 80.0;
            double scale = (ms > 1.0) ? target / ms : 1.5;
            scale = std::clamp(scale, 0.25, 1.5);
            const uint32_t rows = static_cast<uint32_t>(std::max(8.0, m_bandRows * scale));
            m_bandRows = std::clamp((rows + 7u) & ~7u, 8u, h);
        }
        m_bandStart = now;
        m_bandTimed = true;

        // Full-width bands (this path is the analytic shadow only; the numerical trace
        // goes through TraceUnits).
        const uint32_t y0   = std::min(m_bandCursor, h);
        const uint32_t rows = std::min(m_bandRows, h - y0);
        const PushTileInfo pc{ 0u, y0, w, rows, w, h, 0u, 1u };
        {
            const uint32_t groupsX = (w + 7) / 8;
            const uint32_t groupsY = (rows + 7) / 8;
            const VkDescriptorSet trSets[] = {m_trDS0, m_trDS1, m_trDS2, m_trDS3};
            m_analytic.Bind(cmd, trSets, m_trDS3 != VK_NULL_HANDLE ? 4u : 3u);
            m_analytic.Push(cmd, pc);
            vkCmdDispatch(cmd, groupsX, groupsY, 1);

            TileBarrier(cmd);   // HDR writes visible to the composite
        }
        m_bandCursor = y0 + rows;
        if (m_bandCursor >= h)
        {
            m_complete  = true;
            m_bandTimed = false;   // keep the learned band height for the next frame
        }
    }
    if (m_complete && m_traceSeconds == 0.0 && m_traceStart != std::chrono::steady_clock::time_point{})
        m_traceSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_traceStart).count();

    // Nothing is shown while a non-live trace runs; the completing frame composites.
    if (m_suppressComposite && !m_complete)
        return;

    // --- Phase B0 + B: bloom pyramid + full-frame tonemap composite ---
    // Factored out so the screenshot path can re-run the composite alone (with a
    // different debug view) on the already-converged buffers, without re-tracing.
    RecordComposite(cmd, camData);
}

// --------------------------------------------------------------------------
// TraceUnits: the calibrated unit scheduler (HLSL numerical path).
//
// Walks the frame in the same order and with the same unit geometry as the old
// one-batch-per-frame loop (8-row stripes, batchWidth-wide units, left to right),
// so the image is identical; only how many units go into one submission changes.
// TileTransport classifies inline, and every unit writes only its own pixels, so the
// units need no barrier between them and the GPU overlaps them (no tail stall).
// --------------------------------------------------------------------------
void TileRenderer::TraceUnits(VkCommandBuffer cmd, const CameraData& camData)
{
    const uint32_t w = m_extent.width;
    const uint32_t h = m_extent.height;

    CollectTimestamps();

    const int ssaa = std::clamp(m_ssaaOverride > 0 ? m_ssaaOverride : Params().ssaaSamples, 1, 16);
    const uint32_t quality    = static_cast<uint32_t>(ssaa);
    const uint32_t batchWidth = std::max(8u, (256u / std::max(1u, quality / 4u)) & ~7u);
    m_unitPixels     = batchWidth * 8u;
    m_occupancyUnits = std::max(1u, m_concurrentThreads / std::max(1u, m_unitPixels));
    if (m_costSsaa != ssaa)
    {
        // Unit size and per-ray work changed: the learned costs no longer apply.
        for (double& c : m_costMs) c = 0.0;
        m_costSsaa = ssaa;
    }

    // Per-class cost used for planning. An unmeasured class borrows a pessimistic
    // multiple of a measured cheaper one; with nothing measured at all the frame
    // takes a single unit (that frame is the measurement).
    double cost[kCostClasses];
    for (int c = 0; c < kCostClasses; ++c) cost[c] = m_costMs[c];
    MonotoneUnitCosts(cost, kCostClasses);
    if (cost[1] <= 0.0 && cost[0] > 0.0) cost[1] = cost[0] * 16.0;
    if (cost[2] <= 0.0 && cost[1] > 0.0) cost[2] = cost[1] * 8.0;
    if (cost[2] <= 0.0 && cost[0] > 0.0) cost[2] = cost[0] * 128.0;

    struct Unit { uint32_t x0, y0, width, rows; };
    std::vector<Unit> units[kCostClasses];
    uint64_t classPixels[kCostClasses] = {};
    double   predicted = 0.0;
    uint32_t count     = 0;
    uint64_t pixels    = 0;
    uint32_t cx = std::min(m_bandColumn, w), cy = std::min(m_bandCursor, h);
    // BHR_TRACE_MAX_UNITS=N caps units per frame (debug; 1 = the old one-batch-per-frame schedule).
    static const uint32_t kMaxUnitsPerFrame = [] {
        double v = 0.0;
        return EnvNumber("BHR_TRACE_MAX_UNITS", v, 0.0, 65536.0) && v >= 1.0 ? static_cast<uint32_t>(v) : (1u << 16);
    }();
    while (cy < h && count < kMaxUnitsPerFrame)
    {
        uint32_t width = std::min(batchWidth, w - cx);
        const uint32_t rows  = std::min(8u, h - cy);
        const int cls = UnitCostClass(cx, cy, width, rows, camData);
        // Cost scales with the unit's pixels (a stripe's last unit can be narrower).
        const double perPx = cost[cls] > 0.0 ? cost[cls] / static_cast<double>(m_unitPixels) : 0.0;
        if (count > 0)
        {
            if (cost[cls] <= 0.0) break;                     // unmeasured: measure it alone next frame
            if (predicted + perPx * width * rows > m_budgetMs) break;
        }
        else if (perPx > 0.0 && perPx * width * rows > m_budgetMs && width > 8u)
        {
            // Narrow live units: one full unit near the photon ring costs several live budgets, and the
            // first unit is always admitted, so the UI dropped to ~3 fps. Trace a narrower
            // slice of the stripe instead (multiple of 8 px, at least 8).
            const double fit = m_budgetMs / (perPx * rows);
            width = std::clamp(static_cast<uint32_t>(fit) & ~7u, 8u, width);
        }
        units[cls].push_back({ cx, cy, width, rows });
        predicted += perPx * width * rows;
        pixels    += static_cast<uint64_t>(width) * rows;
        classPixels[cls] += static_cast<uint64_t>(width) * rows;
        ++count;
        cx += width;
        if (cx >= w) { cx = 0; cy += rows; }
    }
    m_unitsLastFrame  = count;
    m_predictedMsLast = predicted;

    // Timestamp slot for this frame (skipped if the ring is still busy).
    const uint32_t slot  = static_cast<uint32_t>(m_tsFrame % kTsSlots);
    const bool     timed = (m_tsPool != VK_NULL_HANDLE) && !m_tsSlots[slot].pending;
    const uint32_t q0    = slot * (1u + kCostClasses);
    if (timed)
    {
        vkCmdResetQueryPool(cmd, m_tsPool, q0, 1u + kCostClasses);
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, m_tsPool, q0);
    }

    const VkDescriptorSet trSets[] = {m_trDS0, m_trDS1, m_trDS2, m_trDS3};
    m_transport.Bind(cmd, trSets, m_trDS3 != VK_NULL_HANDLE ? 4u : 3u);
    static const bool logBatches = EnvFlag("BHR_TRACE_BATCH");   // read once, not per frame
    for (int c = 0; c < kCostClasses; ++c)
    {
        for (const Unit& u : units[c])
        {
            const PushTileInfo pc{ u.x0, u.y0, u.width, u.rows, w, h, 0u, 1u };
            m_transport.Push(cmd, pc);
            vkCmdDispatch(cmd, (u.width + 7) / 8, (u.rows + 7) / 8, 1);
            if (logBatches)
                LOG_INFO("Trace batch ({}, {}) {}x{} class {}", u.x0, u.y0, u.width, u.rows, c);
        }
        if (timed)
            vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, m_tsPool,
                                 q0 + 1u + static_cast<uint32_t>(c));
    }
    if (logBatches)
        spdlog::default_logger()->flush();
    if (timed)
    {
        TsSlot& sl = m_tsSlots[slot];
        sl.pending = true;
        sl.frame   = m_tsFrame;
        for (int c = 0; c < kCostClasses; ++c)
        {
            sl.units[c]       = static_cast<uint32_t>(units[c].size());
            sl.classPixels[c] = classPixels[c];
        }
        sl.pixels  = pixels;
    }
    ++m_tsFrame;

    // Trace writes visible to the composite / next frame (RecordComposite also
    // barriers, but it may be suppressed).
    TileBarrier(cmd);

    m_bandColumn = cx;
    m_bandCursor = cy;
    if (m_bandCursor >= h)
    {
        m_complete  = true;
        m_bandTimed = false;
    }
}

// --------------------------------------------------------------------------
// RecordComposite — bloom pyramid + tonemap into the output image.
//
// Reads the converged HDR / aux buffers (assumed already in GENERAL) and writes
// the final image into m_outputImage. Records no tile tracing, so it is cheap to
// replay per debug view. Used both by Render() every frame and by the multi-
// channel screenshot capture, which re-runs it once per channel.
// --------------------------------------------------------------------------
void TileRenderer::RecordComposite(VkCommandBuffer cmd, const CameraData& camData)
{
    // CPU post-process owns the Normal view: leave the display image alone so the
    // externally-uploaded graded result survives. Debug views still composite.
    if (m_skipNormalComposite && m_debugView == DebugView::Normal)
        return;

    const uint32_t w = m_extent.width;
    const uint32_t h = m_extent.height;

    CompositeKey key;
    key.out = m_outputImage; key.w = w; key.h = h; key.debugView = static_cast<uint32_t>(m_debugView);
    key.maxSteps = static_cast<uint32_t>(Params().maxSteps); key.ssaa = static_cast<uint32_t>(std::max(1, Params().ssaaSamples));
    key.exposureEV = m_exposureEV; key.bloom = m_bloomIntensity; key.headroom = m_headroom;
    key.influence = static_cast<float>(Params().InfluenceRadius()); key.skipNormal = m_skipNormalComposite;
    if (m_complete && m_compositeValid && key == m_compositeKey)
        return;                         // the image on screen is already this composite
    m_compositeKey   = key;
    m_compositeValid = m_complete;      // a partial trace composites every frame

    // Fully rewritten by the tonemap: prior contents discarded (UNDEFINED), GENERAL for the write.
    BarrierImage(cmd, m_outputImage,
                 VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT);
    // --- Phase B0: bloom pyramid (downsample chain + upsample chain) ---
    TileBarrier(cmd);  // ensure all tiles' HDR writes are visible

    m_bloom.Record(cmd, m_bloomPipes, VkExtent2D{w, h}, {std::exp2(m_exposureEV), 1.0f, 0.5f, 0.85f});

    // --- Phase B: full-frame tonemap (+ bloom composite) ---
    m_tonemap.Bind(cmd, &m_tmDS, 1);

    PushTonemap tm{};
    tm.width          = w;
    tm.height         = h;
    tm.debugView      = static_cast<uint32_t>(m_debugView);
    tm.exposureEV     = m_exposureEV;
    tm.maxStepBudget  = static_cast<uint32_t>(Params().maxSteps);
    tm.bloomIntensity = m_bloomIntensity;
    tm.maxClosestR    = static_cast<float>(Params().InfluenceRadius());
    tm.maxSsaaSamples = static_cast<uint32_t>(std::max(1, Params().ssaaSamples));
    tm.headroom       = m_headroom;
    m_tonemap.Push(cmd, tm);
    vkCmdDispatch(cmd, (w + 7) / 8, (h + 7) / 8, 1);
}

} // namespace bhr
