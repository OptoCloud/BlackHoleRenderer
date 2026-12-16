#pragma once

// PostProcessGpu/GpuPostChain.h - the post-process grade on the GPU: the same per-pixel
// effects as the CPU backend (one source, Shaders/Post/PostShared.hlsli), run as compute
// passes over one RGBA16F input image. Used for the realtime desktop preview and the VR
// eyes (one chain per view); the CPU backend stays the export reference.
//
// Passes, in the order of CpuPostProcessBackend::Grade:
//   optics (Camera style) -> blooming spill -> radiation hits -> bloom (pyramid, or the
//   lens-PSF bloom by GPU FFT) -> flare layer -> composite + grain + Classic failure
//   -> link failure (Physical style) -> VHS record/playback (the recording medium, one
//   pass per stage of Post/PostVhs.hlsli).
//
// What the live chain does NOT do (LastApproximations() says when a frame needed it):
//   - auto-extracted flare sources (a CPU scan of the HDR): explicit lights only;
//   - whole-image ghosts (dozens of FFTs a frame): drawn as point ghosts instead;
//   - crack-face scatter of the cracked lens (24 FFTs a frame): direct light only;
//   - lens-PSF bloom on a grid longer than kPostFftMaxN: pyramid bloom instead.
//
// Host-side models (flare PSF and ghost table, lens kernel spectrum, crack field) are
// built on the CPU by the same code as the CPU backend, cached by settings, uploaded
// when they change. Which passes run and the per-frame blocks come from PlanFrame
// (PostProcessCore/PostFramePlan.h), the same decisions the CPU backend makes.

#include "Renderer/Buffer.h"
#include "Renderer/ComputePass.h"
#include "Renderer/Image.h"
#include "PostProcessCore/Fft.h"
#include "PostProcessCore/LensCrack.h"
#include "PostProcessCore/LensFlareModel.h"
#include "PostProcessCore/PostFrameBuilders.h"
#include "PostProcessCore/PostFramePlan.h"

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace bhr {

class DescriptorAllocator;
class PipelineCache;

struct GpuPostContext
{
    VkDevice             device      = VK_NULL_HANDLE;
    VmaAllocator         allocator   = VK_NULL_HANDLE;
    DescriptorAllocator* descriptors = nullptr;
    PipelineCache*       cache       = nullptr;      // may be null
    VkQueue              queue       = VK_NULL_HANDLE; // big uploads (one-shot submits)
    uint32_t             queueFamily = 0;
    std::string          shaderDir   = "Shaders";    // where Post/*.spv are
};

class GpuPostChain
{
public:
    // Bits of LastApproximations(): where this frame's grade differs from the CPU export
    // (decided by PlanFrame, PostProcessCore/PostFramePlan.h).
    enum Approx : uint32_t
    {
        kApproxAutoSources   = post::kPostApproxAutoSources,
        kApproxImageGhosts   = post::kPostApproxImageGhosts,
        kApproxCrackScatter  = post::kPostApproxCrackScatter,
        kApproxLensGridLimit = post::kPostApproxLensGridLimit,
    };

    GpuPostChain() = default;
    GpuPostChain(const GpuPostChain&) = delete;
    GpuPostChain& operator=(const GpuPostChain&) = delete;

    // `input`: the RGBA16F storage image to grade (GENERAL), at most maxExtent; it must
    // outlive the chain. Throws on failure.
    void Init(const GpuPostContext& ctx, VkExtent2D maxExtent, VkImageView input);
    void Shutdown();
    [[nodiscard]] bool IsReady() const { return m_ready; }

    // Record the grade of the top-left `active` rectangle of the input. On entry the
    // input is in GENERAL with its writes pending (a compute barrier is recorded first);
    // on exit the output image is in GENERAL, compute-written. settings.frameIndex is
    // replaced by `frameIndex`. May submit a one-shot upload first when a lens model
    // changed (the frame's own command buffer is not affected).
    void Record(VkCommandBuffer cmd, VkExtent2D active, const post::PostProcessSettings& settings,
                uint32_t frameIndex);

    [[nodiscard]] VkImage     GetOutputImage() const { return m_out.GetImage(); }
    [[nodiscard]] VkImageView GetOutputView()  const { return m_out.GetView(); }
    [[nodiscard]] uint32_t    LastApproximations() const { return m_approx; }

private:
    enum class Pass
    {
        kOptics, kSmear, kHits, kBright, kDown, kUp, kLensLoad, kFft, kFftMul, kLensStore,
        kFlare, kComposite, kLink, kVhs, kPassCount
    };
    struct PassData
    {
        ComputePass                               cp;
        std::vector<VkDescriptorSetLayoutBinding> bindings;   // reflected set 0
    };

    struct GrowBuffer
    {
        Buffer       buf;
        VkDeviceSize capacity = 0;
    };

    VkDescriptorSet Set(Pass pass, VkImageView src, VkImageView dst);
    bool Grow(GrowBuffer& b, VkDeviceSize bytes, VkBufferUsageFlags usage);   // true: reallocated
    void UploadOneShot(VkBuffer dst, const void* data, VkDeviceSize bytes);
    void UploadPsf(const post::LensFlareModel& model);
    void Dispatch(VkCommandBuffer cmd, Pass pass, VkImageView src, VkImageView dst,
                  const void* push, uint32_t gx, uint32_t gy, uint32_t gz);
    void RecordFft(VkCommandBuffer cmd, uint32_t n, uint32_t lines, uint32_t elemStride,
                   uint32_t lineStride, uint32_t chanStride, int sign);

    GpuPostContext m_ctx;
    bool           m_ready = false;
    VkExtent2D     m_max{};
    VkImageView    m_input = VK_NULL_HANDLE;
    uint32_t       m_approx = 0;

    std::array<PassData, static_cast<size_t>(Pass::kPassCount)> m_pass;
    std::map<std::tuple<int, VkImageView, VkImageView>, VkDescriptorSet> m_sets;

    // Images (RGBA16F, GENERAL). Full size: optics, hits, smear, tmp, out; half: bloom
    // levels (level 0 doubles as the lens-bloom target), flare; the PSF.
    Image m_optics, m_hits, m_smear, m_tmp, m_out, m_flare, m_psf;
    std::array<Image, post::kBloomLevels> m_bloom;

    // Buffers.
    Buffer     m_frame, m_emitters, m_ghosts, m_twiddle;
    GrowBuffer m_crackW, m_crackS, m_crackShift, m_fft, m_kernel, m_scratch, m_vhsWork;
    Buffer     m_vhsFrame;

    // Host-side models and what they were built from.
    post::LensFlareModel                 m_flareModel;
    uint64_t                             m_psfUploaded = 0;     // model hash on the GPU
    bool                                 m_psfValid    = false;
    std::array<std::vector<post::Cplx>, 3> m_lensKernel;
    uint64_t                             m_lensKernelHash = 0;
    post::LensCrackField                 m_crackField;
    uint64_t                             m_crackKey = 0;        // LensCrackKey of m_crackField
    std::vector<post::FlareEmitter>      m_emitterScratch;
};

} // namespace bhr
