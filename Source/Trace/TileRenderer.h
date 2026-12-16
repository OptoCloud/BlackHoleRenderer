#pragma once

#include "Renderer/Buffer.h"
#include "Renderer/GpuCtx.h"
#include "Renderer/BloomPyramid.h"
#include "Renderer/Image.h"
#include "Renderer/ComputePass.h"
#include "View/CameraData.h"
#include "Utils/Math.h"


#include <vk_mem_alloc.h>

#include <chrono>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace bhr {

class DescriptorAllocator;
class PipelineCache;
class TracedBodyGpu;
struct BlackHoleParams;
class SkyRenderer;

// --------------------------------------------------------------------------
// TileRenderer: tile-based full-quality renderer.
//
// The frame is traced over many frames by a GPU-timed unit scheduler
// (TraceUnits): the image is cut into 8-row stripes of batchWidth-wide units,
// and each frame packs as many units into one submission as its GPU-ms budget
// allows, using per-cost-class timings learned from timestamp queries.
//   Trace (per unit): TileTransport, full-pixel FP64 Hamiltonian RK4 transport
//     with adaptive SSAA (classifies inline), writing the full-frame HdrColor /
//     HitMask / StepCount (+ aux) targets. Units touch disjoint pixels, so they
//     need no barriers between them.
//   Composite (full frame, RecordComposite): bloom + tonemap of the accumulated
//     HDR (or a debug view) into the shared storage image that BlitToSwapchain
//     consumes.
// The preview (SparseRenderer) traces sparse samples in fp32; this path covers
// every pixel in fp64.
// --------------------------------------------------------------------------
class TileRenderer
{
public:
    enum class DebugView : int
    {
        Normal     = 0,
        HitMask    = 1,
        StepCount  = 2,
        ClosestR   = 3,
        SsaaCount  = 4,
        EscapeDir  = 5,
    };

    struct InitInfo
    {
        GpuCtx               gpu;                 // device, allocators, pipeline cache
        VkExtent2D           extent;
        VkImage              outputImage;
        VkImageView          outputImageView;
        TracedBodyGpu*       bodyGpu;             // the traced body's UBO and mesh buffers
        const BlackHoleParams* params;            // the traced body's, owned by the scene; must outlive the renderer
        SkyRenderer*         skyRenderer;
    };

    TileRenderer() = default;
    ~TileRenderer() = default;

    TileRenderer(const TileRenderer&) = delete;
    TileRenderer& operator=(const TileRenderer&) = delete;

    void Init(const InitInfo& info);
    void Shutdown(VkDevice device, VmaAllocator allocator);
    void Resize(const InitInfo& info);
    // Same extent, new output image (the swapchain was recreated at the same size,
    // e.g. after a minimize/restore): re-point the composite at it WITHOUT destroying
    // the accumulation targets, so an in-progress or finished trace survives.
    void RebindOutput(const InitInfo& info);
    VkExtent2D GetExtent() const { return m_extent; }
    // Approximate VRAM held by the full-frame targets for a w x h frame (bytes).
    static uint64_t EstimateTargetBytes(uint32_t w, uint32_t h);

    void Render(VkCommandBuffer cmd, const CameraData& camData);

    // Record only the bloom + tonemap composite for the current debug view into
    // the output image, reading the already-converged HDR / aux buffers. Does no
    // tile tracing, so the screenshot path can replay it per channel cheaply.
    void RecordComposite(VkCommandBuffer cmd, const CameraData& camData);

    // Restart the render: clears the frame to black and re-traces the whole frame
    // on the next Render(). Call when the camera moves or the BH params change.
    void Restart() { m_complete = false; m_needsClear = true; m_bandCursor = 0; m_bandColumn = 0; m_bandTimed = false;
                     m_traceStart = {}; m_traceSeconds = 0.0; m_compositeValid = false; m_seedImage = VK_NULL_HANDLE; }

    // After Restart(): start the frame from `src` (an RGBA16F image of the same size, in GENERAL
    // layout, holding linear HDR such as the preview) instead of black, so the picture the user
    // was looking at stays until the traced units replace it. Cleared again by the next Restart().
    void SeedFromImage(VkImage src, uint32_t w, uint32_t h)
    {
        if (w == m_extent.width && h == m_extent.height) m_seedImage = src;
    }

    // True once every pixel has been traced since the last Restart(). The trace
    // takes many frames (see the unit scheduler below).
    bool IsComplete() const { return m_complete; }

    void SetDebugView(DebugView v) { m_debugView = v; }
    DebugView GetDebugView() const { return m_debugView; }

    // The converged linear-HDR image (RGBA16F, GENERAL layout after Render).
    // Exposed so the CPU post-process path can read it back and grade it.
    VkImage GetHdrColorImage() const { return m_hdrColor.GetImage(); }
    VkImageView GetHdrColorView() const { return m_hdrColor.GetView(); }

    // Raw aux/debug buffers (GENERAL layout after Render), for the multi-layer
    // EXR capture. hitMask/stepCount/ssaaCount are R32_UINT, closestR is R32F,
    // escapeDir is RGBA16F.
    VkImage GetHitMaskImage() const   { return m_hitMask.GetImage(); }
    VkImage GetStepCountImage() const { return m_stepCount.GetImage(); }
    VkImage GetClosestRImage() const  { return m_closestR.GetImage(); }
    VkImage GetSsaaCountImage() const { return m_ssaaCount.GetImage(); }
    VkImage GetEscapeDirImage() const { return m_escapeDir.GetImage(); }

    // When set (CPU post owns the Normal view), RecordComposite skips the
    // Normal-view bloom+tonemap write so an externally-uploaded graded image in
    // the display target survives. Debug views are unaffected. Default off.
    void SetSkipNormalComposite(bool s) { m_skipNormalComposite = s; }
    // Analytic mode: replace the numerical RK4 transport with the closed-form
    // Kerr shadow + photon-ring pass (AnalyticShadow.hlsl). Same descriptors.
    void SetAnalyticMode(bool on) { m_analyticMode = on; }
    bool GetAnalyticMode() const { return m_analyticMode; }
    void SetExposureEV(float ev) { m_exposureEV = ev; }
    float GetExposureEV() const { return m_exposureEV; }
    void SetBloomIntensity(float b) { m_bloomIntensity = b; }
    float GetBloomIntensity() const { return m_bloomIntensity; }
    // Peak / paper white of an HDR display (1 = SDR): the composite's Reinhard curve rolls off
    // to it instead of to 1, so highlights go above paper white. Never below 1.
    void SetDisplayHeadroom(float h) { m_headroom = h > 1.0f ? h : 1.0f; }
    float GetDisplayHeadroom() const { return m_headroom; }

    // ---- Trace scheduling -----------------------------
    // The frame is traced in small fixed UNITS (batchWidth x 8 pixels, the size
    // proven safe against the Windows GPU watchdog). Every frame records as many
    // units as fit in a GPU-time budget; units write disjoint pixels and need no
    // barrier between them, so the GPU overlaps them (no per-unit tail stall).
    // Unit cost is measured with GPU timestamps, separately for units whose
    // straight rays pass near the hole ("near": photon ring, disk, capture -
    // expensive) and the rest ("far": nearly straight sky rays - cheap), so a
    // frame that walks from cheap sky rows into the ring rows is sized by the
    // near cost before it is dispatched instead of after it already blew the TDR.
    //
    // Live tile view: small budget (UI stays responsive). Non-live (background,
    // headless, sequence): large budget = the sweet spot where per-submission
    // overhead is amortised, capped well below the 2 s watchdog.
    static constexpr double kMaxSubmitMs = 1000.0;
    void   SetFrameBudgetMs(double ms) { m_budgetMs = std::clamp(ms, 4.0, kMaxSubmitMs); }
    double GetFrameBudgetMs() const { return m_budgetMs; }
    // While the trace is incomplete, skip the bloom/tonemap composite (the
    // display keeps whatever it showed). The frame the trace completes composites.
    void SetSuppressCompositeWhileTracing(bool on) { m_suppressComposite = on; }
    bool GetSuppressCompositeWhileTracing() const { return m_suppressComposite; }
    // A3: 0..1 fraction of pixels traced since the last Restart().
    double   GetProgress() const;
    uint64_t GetTracedPixels() const;
    uint64_t GetTotalPixels() const { return static_cast<uint64_t>(m_extent.width) * m_extent.height; }
    // Wall-clock seconds spent since the trace (re)started; frozen once complete.
    double   GetTraceSeconds() const;
    // Measurements (GPU timestamps, a few frames late).
    double   GetTraceMsPerFrame() const { return m_traceMsEma; }      // smoothed GPU ms of trace work per frame
    double   GetLastTraceMs() const     { return m_lastTraceMs; }     // most recent measured frame
    // Scheduler's predicted GPU ms for the submission just recorded (no readback lag).
    double   GetPredictedMsLastFrame() const { return m_predictedMsLast; }
    // Sum of all measured trace GPU time since Init (ms; grows by the timestamp readback).
    double   GetGpuMsTotal() const { return m_gpuMsTotal; }
    double   GetPixelsPerSecond() const { return m_pxPerSecEma; }     // smoothed GPU-time throughput
    uint32_t GetUnitsLastFrame() const  { return m_unitsLastFrame; }
    // Unit cost classes: 0 = far (straight ray misses the influence sphere),
    // 1 = near (passes through it: disk / object / lensing), 2 = ring (passes
    // within kRingImpactM of the hole: shadow + photon ring, the slowest rays).
    static constexpr int kCostClasses = 3;
    double   GetUnitCostMs(int cls) const { return m_costMs[cls]; }
    uint32_t GetUnitPixels() const      { return m_unitPixels; }
    uint32_t GetOccupancyUnits() const  { return m_occupancyUnits; }
    // Calibration cache: seed / read the learned unit costs, keyed by the
    // caller (GPU + resolution + SSAA + quality).
    void SeedUnitCosts(const double (&ms)[kCostClasses], int ssaa);
    int  GetCostSsaa() const { return m_costSsaa; }
    std::string GetGpuName() const { return m_gpuName; }
    // F1 (draft quality): supersample count the scheduler should assume (0 = use
    // the black-hole params). The shader reads SSAA from the BH UBO; the caller
    // uploads matching params.
    void SetSsaaOverride(int n) { m_ssaaOverride = n; }

private:
    void CreateTargets(const InitInfo& info);
    void DestroyTargets(VkDevice device, VmaAllocator allocator);
    void CreatePipelines(VkDevice device, PipelineCache& cache);
    void DestroyPipelines(VkDevice device);
    void WriteDescriptors(VkDevice device, const InitInfo& info);

    static void BarrierImage(VkCommandBuffer cmd, VkImage image,
                             VkImageLayout oldLayout, VkImageLayout newLayout,
                             VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                             VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess,
                             VkImageAspectFlags aspect);

    static void TileBarrier(VkCommandBuffer cmd);

    // Trace scheduling helpers (see the public block above).
    void CollectTimestamps();
    void TraceUnits(VkCommandBuffer cmd, const CameraData& camData);
    int  UnitCostClass(uint32_t x0, uint32_t y0, uint32_t width, uint32_t rows, const CameraData& camData) const;
    void QueryDeviceLimits(VkPhysicalDevice physicalDevice);


    // Full-frame targets
    Image m_hdrColor;       // RGBA16F
    Image m_hitMask;        // R32UINT
    Image m_stepCount;      // R32UINT
    Image m_closestR;       // R32F   — closest radial approach per pixel
    Image m_ssaaCount;      // R32UINT — SSAA sample count per pixel
    Image m_escapeDir;      // RGBA16F — escape direction (or straight ray dir if not escaped)

    // Bloom pyramid: 5 half-resolution levels (mip0=W/2, mip1=W/4, ..., mip4=W/32).


    // Transport: set 0 (camera + full-frame outputs), set 1 (BH), set 2 (sky),
    // set 3 (imported-mesh BVH: nodes, triangles). The analytic shadow has the same
    // bindings and push constants, so it shares the Transport pipeline layout and sets.
    ComputePass           m_transport;
    ComputePass           m_analytic;
    VkDescriptorSet       m_trDS0         = VK_NULL_HANDLE;
    VkDescriptorSet       m_trDS1         = VK_NULL_HANDLE;
    VkDescriptorSet       m_trDS2         = VK_NULL_HANDLE;
    VkDescriptorSet       m_trDS3         = VK_NULL_HANDLE;

    // Tonemap: set 0 (hdr + aux + output + bloom)
    ComputePass           m_tonemap;
    VkDescriptorSet       m_tmDS          = VK_NULL_HANDLE;

    // Bloom: pipelines and this image's pyramid (Renderer/BloomPyramid).
    BloomPipelines m_bloomPipes;
    BloomPyramid   m_bloom;

    Buffer m_cameraUBO;

    // External handles
    VkDevice     m_device      = VK_NULL_HANDLE;
    VmaAllocator m_allocator   = VK_NULL_HANDLE;
    VkImage      m_outputImage = VK_NULL_HANDLE;
    VkImageView  m_outputView  = VK_NULL_HANDLE;
    VkExtent2D   m_extent{};

    TracedBodyGpu* m_bodyGpu = nullptr;
    const BlackHoleParams* m_params = nullptr;   // InitInfo::params
    [[nodiscard]] const BlackHoleParams& Params() const { return *m_params; }
    SkyRenderer*       m_sky = nullptr;


    // Tunables
    DebugView m_debugView  = DebugView::Normal;
    bool      m_skipNormalComposite = false;
    float     m_exposureEV = 0.0f;
    bool      m_analyticMode = false;
    float     m_bloomIntensity = 1.0f;
    float     m_headroom = 1.0f;

    // Single full-frame render state: trace the whole frame in one pass after a
    // Restart() (which also clears to black), then idle (re-tonemap only) until
    // the next Restart(). No progressive tiling.
    bool m_complete   = false;
    bool m_needsClear = true;

    // What the last composite (bloom + tonemap) was made from. Once the trace is complete the
    // composite only needs to run again when one of these changes: re-running it every frame
    // cost six barriers, the bloom pyramid and a full-resolution tonemap for an identical image.
    struct CompositeKey
    {
        VkImage  out = VK_NULL_HANDLE;
        uint32_t w = 0, h = 0, debugView = 0, maxSteps = 0, ssaa = 0;
        float    exposureEV = 0.f, bloom = 0.f, influence = 0.f, headroom = 1.f;
        bool     skipNormal = false;
        bool operator==(const CompositeKey&) const = default;
    };
    VkImage      m_seedImage = VK_NULL_HANDLE;
    CompositeKey m_compositeKey{};
    bool         m_compositeValid = false;

    // Banded trace. The frame is traced in horizontal bands, one band per rendered
    // frame, so that no single queue submission can outlive the OS GPU watchdog
    // (Windows TDR: ~2 s, after which the DEVICE IS LOST and the app dies). A heavy
    // frame - high supersampling, camera close to the hole, a huge window - simply
    // takes more bands. The band height adapts to the measured frame time.
    uint32_t m_bandCursor = 0;       // first untraced row
    uint32_t m_bandRows   = 0;       // current band height (0 = pick the initial size)
    uint32_t m_bandColumn = 0;       // bounded numerical batches within the current band
    bool     m_bandTimed  = false;   // m_bandStart holds the previous band's start time
    std::chrono::steady_clock::time_point m_bandStart{};

    // Unit scheduler state (and its calibration cache).
    double   m_budgetMs       = 50.0;   // GPU ms of trace work per frame
    bool     m_suppressComposite = false;
    int      m_ssaaOverride   = 0;
    double   m_costMs[kCostClasses] = {}; // learned GPU ms per FULL-size unit per class (0 = unknown)
    int      m_costSsaa       = 0;      // SSAA the costs were learned at (unit size depends on it)
    uint32_t m_unitPixels     = 0;      // pixels in a full unit at the current SSAA
    uint32_t m_unitsLastFrame = 0;
    uint32_t m_concurrentThreads = 65536; // threads the GPU runs at once (SMs x warps x 32)
    uint32_t m_occupancyUnits = 64;     // units needed to fill every SM once
    double   m_traceMsEma     = 0.0;
    double   m_lastTraceMs    = 0.0;
    double   m_predictedMsLast = 0.0;
    double   m_gpuMsTotal      = 0.0;
    double   m_pxPerSecEma    = 0.0;
    std::string m_gpuName;
    std::chrono::steady_clock::time_point m_traceStart{};
    double   m_traceSeconds   = 0.0;    // frozen duration once complete

    // GPU timestamps: kTsSlots ring, 1 + kCostClasses queries per slot (start,
    // then one after each class's units). A slot is read only kTsLag frames after it was recorded
    // (FRAMES_IN_FLIGHT = 3), so its results are final when read.
    static constexpr uint32_t kTsSlots = 8;
    static constexpr uint32_t kTsLag   = 4;
    struct TsSlot
    {
        bool     pending = false;
        uint64_t frame   = 0;
        uint32_t units[kCostClasses] = {};
        uint64_t classPixels[kCostClasses] = {};   // per class: units may be narrower than a full unit
        uint64_t pixels  = 0;
    };
    VkQueryPool m_tsPool   = VK_NULL_HANDLE;
    double      m_tsPeriodNs = 1.0;
    TsSlot      m_tsSlots[kTsSlots]{};
    uint64_t    m_tsFrame  = 0;
};

} // namespace bhr
