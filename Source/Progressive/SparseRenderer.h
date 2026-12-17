#pragma once

#include "Renderer/Buffer.h"
#include "Renderer/GpuCtx.h"
#include "Renderer/Image.h"
#include "Renderer/ComputePass.h"
#include "View/CameraData.h"
#include "Utils/Math.h"

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <memory>

namespace bhr {

class DescriptorAllocator;
class PipelineCache;
class TracedBodyGpu;
class SkyRenderer;

// Fewer rays away from the view centre (VR; Shaders/Progressive/Foveation.hlsli). Thins the
// traced rays only, the analytic far field is drawn at every pixel.
struct Foveation
{
    Vec3  axis{0.0f, 0.0f, -1.0f};   // view centre: a world-space unit direction
    float innerDeg = 20.0f;          // full density within this angle of the axis
    float widthDeg = 25.0f;          // then falling over this many degrees
    float edgeDensity = 1.0f;        // to this share of the density; 1 = off
};

// --------------------------------------------------------------------------
// SparseRenderer: progressive sparse renderer.
//
// Owns the accumulation / sample-list / output resources and runs four
// compute passes per frame:
//   1. GenerateSamples - per-pixel density test, builds compact sample list
//   2. FixupIndirect   - writes the indirect dispatch args from sample count
//   3. SparseTransport - per-sample RK4 null geodesic, writes accumColor
//   4. Reconstruct    : spatial fill-in (Gaussian gather over this frame's
//                        samples; no temporal history), writes outputImage
//
// It writes its final HDR result to the Renderer's shared storage image so
// the existing blit-to-swapchain path still works unchanged.
// --------------------------------------------------------------------------
class SparseRenderer
{
public:
    struct InitInfo
    {
        GpuCtx               gpu;                 // device, allocators, pipeline cache
        VkExtent2D           extent;
        VkImage              outputImage;
        VkImageView          outputImageView;
        TracedBodyGpu*       bodyGpu;
        SkyRenderer*         skyRenderer;
        // True traces with the single-precision build of the transport shader
        // (SparseTransportF32): several times faster, less accurate close to the
        // photon ring / horizon. Fixed at Init.
        bool                 singlePrecision = false;
    };

    enum class QualityPreset : int
    {
        UltraFast = 0,
        Fast      = 1,
        Balanced  = 2,
        Quality   = 3,
    };

    SparseRenderer() = default;
    ~SparseRenderer() = default;

    SparseRenderer(const SparseRenderer&) = delete;
    SparseRenderer& operator=(const SparseRenderer&) = delete;

    void Init(const InitInfo& info);
    void Shutdown(VkDevice device, VmaAllocator allocator);

    /// Recreate internal render targets when the swapchain is resized.
    void Resize(const InitInfo& info);

    /// Render a single progressive pass. Writes HDR output into
    /// info.outputImage (passed at Init time) in VK_IMAGE_LAYOUT_GENERAL.
    void Render(VkCommandBuffer cmd, const CameraData& camData,
                bool cameraMoved);

    /// The same frame as Render(), split in three so a caller with several
    /// SparseRenderers (VR: one per eye) can record all the Begin phases, then all
    /// the Trace dispatches back to back, then all the End phases. With no barrier
    /// between the Trace dispatches the GPU runs them concurrently, which matters
    /// because one dispatch takes at least as long as its slowest ray however few
    /// rays it has.
    void RenderBegin(VkCommandBuffer cmd, const CameraData& camData, bool cameraMoved);
    void RenderTrace(VkCommandBuffer cmd);
    void RenderEnd(VkCommandBuffer cmd);

    void SetQuality(QualityPreset q);
    [[nodiscard]] QualityPreset GetQuality() const { return m_quality; }

    [[nodiscard]] float  GetDensity() const { return m_density; }
    [[nodiscard]] uint32_t GetFramesSinceInvalidation() const { return m_framesSinceInvalidation; }
    /// Approximate fraction of pixels that have been traced at least once
    /// since the last camera invalidation, in [0, 1].

    /// Render only the top-left `width` x `height` pixels of the output image
    /// (clamped to the allocated extent; 0 = the full extent). The camera is
    /// mapped onto that sub-rectangle, so this is a free per-frame resolution
    /// change: no reallocation. Reset to the full extent by Resize().
    void SetActiveExtent(uint32_t width, uint32_t height);
    [[nodiscard]] VkExtent2D GetActiveExtent() const;

    /// Pin the per-frame sample density (fraction of pixels traced) instead of
    /// the preset-driven "coarse while moving, refine when still" schedule.
    /// <= 0 restores the schedule. For callers that pace the frame themselves
    /// (VR: the head never stops moving, so there is nothing to refine toward).
    void SetFixedDensity(float density) { m_fixedDensity = density; }

    /// > 0: rays whose impact parameter exceeds this many M (and clears the disk,
    /// star and scene object) take a closed-form weak-field deflection instead of
    /// the geodesic integrator; they are shaded in the GenerateSamples pass and
    /// never enter the sample list. 0 (default) integrates every ray. Used by VR,
    /// where the wide field of view makes those rays most of the frame.
    /// < 0: automatic threshold per pixel (series error under a quarter pixel), with
    /// |impactM| as the floor; the integrated rays keep the progressive density (desktop).
    void SetWeakFieldImpact(float impactM) { m_weakFieldB = impactM; }
    /// Rays whose p_t exceeds this are redshifted out of sight: black, never traced
    /// (BlackHole/RedshiftCull.h). Only with the weak-field split on. <= 0 (default) = off.
    void SetRedshiftCull(float cullPt) { m_cullPt = cullPt; }
    // The camera is so far from the hole that the float32 metric overflows (r^4 and r^3 pass
    // 3.4e38 near 1e9 world units): trace with the float64 pipeline until it comes back.
    // The float64 pipeline is built on first use. No effect when the renderer is float64.
    void SetFarCamera(bool beyondFloat32) { m_farCamera = beyondFloat32; }
    static constexpr float kFloat32MaxRadius = 1.0e8f;   // world units; r^4 = 1e32 is still safe

    /// With the weak-field split on: the fraction of the rays that need the
    /// geodesic integrator that is traced per frame (1 = all). It replaces the
    /// sample density for those rays and never thins the cheap weak-field ones,
    /// so the far sky stays sharp while the costly region near the hole is filled
    /// in from sparse samples.
    void SetNearDensity(float density) { m_nearDensity = density; }
    /// Off by default.
    void SetFoveation(const Foveation& f) { m_foveation = f; }
    /// Geodesic step cap for this renderer (0 = the shader's preview default).
    /// Rays that run out are drawn black, so too low a cap fattens the shadow edge.
    void SetPreviewSteps(uint32_t steps) { m_previewSteps = steps; }

    /// Hidden-area mask (VR): `mask` is width x height bytes, row-major, nonzero where the
    /// headset's lenses never show the pixel (VR/HiddenAreaMask.h). It covers the full view
    /// at any active extent. Those pixels are written black and never traced. nullptr
    /// removes it. Setup-time call: it waits for the device to go idle.
    void SetCockpit(bool on) { if (on != m_cockpit) { m_cockpit = on; Invalidate(); } }
    void SetHiddenAreaMask(const uint8_t* mask, uint32_t width, uint32_t height);
    [[nodiscard]] bool HasHiddenAreaMask() const { return m_hiddenMaskW != 0; }

    /// Force a full reset of the accumulation state.
    void Invalidate() { m_needsReset = true; }
    /// True while an Invalidate() has not been picked up by a Render() yet.
    [[nodiscard]] bool NeedsReset() const { return m_needsReset; }


private:
    void CreateTargets(const InitInfo& info);
    void DestroyTargets(VkDevice device, VmaAllocator allocator);

    void CreatePipelines(VkDevice device, PipelineCache& cache);
    void DestroyPipelines(VkDevice device);

    void WriteDescriptors(VkDevice device, const InitInfo& info);
    void CreateHiddenMaskBuffer(const uint8_t* mask, uint32_t width, uint32_t height);

    // Spatial-fill reconstruct dispatch (preview). Assumes accumColor/sampleMap GENERAL-readable,
    // output GENERAL-writable.
    void RecordReconstruct(VkCommandBuffer cmd, uint32_t w, uint32_t h);

    void UpdateDensity(bool cameraMoved);

    static void BarrierImage(VkCommandBuffer cmd, VkImage image,
                             VkImageLayout oldLayout, VkImageLayout newLayout,
                             VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                             VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess,
                             VkImageAspectFlags aspect);

    // --- Per-pass parameters ---
    struct QualityParams
    {
        float    initialDensity;
        float    refinementMultiplier;
    };

    // --- Owned render targets ---
    Image m_accumColor;        // RGBA16F storage - written by SparseTransport
    Image m_sampleMap;         // R32UINT  storage - per-frame sampled flag

    // --- Compact dispatch buffers ---
    Buffer m_sampleListBuf;     // uint[width*height]
    Buffer m_sampleCountBuf;    // uint[4]: count, indirectX, indirectY, indirectZ
    Buffer m_hiddenMaskBuf;     // 1 bit per mask pixel (one zero word without a mask)
    bool m_cockpit = false;
    uint32_t m_hiddenMaskW = 0; // 0 = no mask
    uint32_t m_hiddenMaskH = 0;

    // --- Compute passes + their descriptor sets ---
    ComputePass     m_generate;      // set 0 (ssbos + sampleMap)
    VkDescriptorSet m_genDS = VK_NULL_HANDLE;

    ComputePass     m_fixup;         // set 0 (count ssbo)
    VkDescriptorSet m_fixDS = VK_NULL_HANDLE;

    ComputePass     m_transport;     // set 0 (camera + list + accum), set 1 (bh), set 2 (sky)
    ComputePass     m_transportF64;  // float64 twin of a float32 m_transport, same layout; far cameras only
    bool            m_transportF64Ready = false;
    bool            m_farCamera         = false;
    PipelineCache*  m_pipelineCache     = nullptr;
    VkDescriptorSet m_trDS0 = VK_NULL_HANDLE;
    VkDescriptorSet m_trDS1 = VK_NULL_HANDLE;
    VkDescriptorSet m_trDS2 = VK_NULL_HANDLE;

    ComputePass     m_reconstruct;   // set 0 (camera + all accum + prev + output)
    VkDescriptorSet m_recDS = VK_NULL_HANDLE;

    // Camera UBO - SparseRenderer uploads CameraData here each frame. We
    // keep our own UBO rather than sharing with Renderer so the render-mode
    // switch is clean.
    Buffer m_cameraUBO;

    // --- External handles captured at Init ---
    VkDevice         m_device          = VK_NULL_HANDLE;
    VmaAllocator     m_allocator       = VK_NULL_HANDLE;
    VkImage          m_outputImage     = VK_NULL_HANDLE;
    VkImageView      m_outputImageView = VK_NULL_HANDLE;

    // --- State ---
    VkExtent2D   m_extent{};
    VkExtent2D   m_activeExtent{};                  // {0,0} = full extent
    float        m_fixedDensity            = 0.0f; // <= 0: preset schedule
    float        m_weakFieldB              = 0.0f; // 0 = integrate every ray; > 0 fixed threshold (M);
                                                   // < 0 automatic, quarter-pixel accurate, |value| the floor
    float        m_cullPt                  = 0.0f; // redshift cull on p_t; 0 = off
    float        m_nearDensity             = 1.0f; // fraction of integrated rays traced per frame
    uint32_t     m_previewSteps            = 0;    // 0 = shader default
    Foveation    m_foveation{};
    bool         m_singlePrecision         = false;
    uint32_t     m_frameIndex              = 0;
    uint32_t     m_framesSinceInvalidation = 0;
    bool         m_needsReset              = true;
    float        m_density                 = 0.0625f; // 1/16

    QualityPreset m_quality = QualityPreset::Balanced;
    QualityParams m_qualityParams{};

    // Cached layouts for rebinding after resize
    TracedBodyGpu* m_bodyGpu = nullptr;
    SkyRenderer*       m_sky = nullptr;
};

} // namespace bhr
