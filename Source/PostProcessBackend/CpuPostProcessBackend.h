#pragma once

// PostProcessBackend/CpuPostProcessBackend.h: the CPU post-process grade, the reference
// the GPU chain (PostProcessGpu/GpuPostChain) is checked against. Runs the shared
// PostProcessCore per-pixel math on a CPU thread pool over plain host Half4 buffers it
// owns. No Vulkan; it serves the app's render-mode grade, FlareLab, the PostProcessor
// CLI and the tests. The caller writes linear HDR into InputBuffer(), calls Grade(), and
// reads the display-referred result from OutputBuffer().

#include "PostProcessCore/Fft.h"
#include "PostProcessCore/PostSettings.h"
#include "PostProcessCore/LensCrack.h"
#include "PostProcessCore/LensFlareModel.h"

#include <array>
#include <vector>

namespace bhr::post {

class CpuPostProcessBackend
{
public:
    CpuPostProcessBackend() = default;

    CpuPostProcessBackend(const CpuPostProcessBackend&) = delete;
    CpuPostProcessBackend& operator=(const CpuPostProcessBackend&) = delete;

    // Allocates the w x h buffers (always succeeds).
    bool Init(uint32_t frameWidth, uint32_t frameHeight);
    void Shutdown();
    void Resize(uint32_t frameWidth, uint32_t frameHeight);

    // Host frame buffers, w*h Half4 each: linear HDR in, the grade out.
    Half4*   InputBuffer()  { return m_input.data(); }
    Half4*   OutputBuffer() { return m_output.data(); }
    uint32_t Width()  const { return m_width; }
    uint32_t Height() const { return m_height; }

    // The whole chain on InputBuffer() -> OutputBuffer(): optics, hits, bloom, flare,
    // composite, grain, failure, VHS. Stages whose effects are off do nothing, so with
    // every stress strength 0 and VHS off it is the plain grade. InputBuffer() is never
    // modified.
    void Grade(const PostProcessSettings& settings)
    {
        StageOptics(settings);
        StageSensorHits(settings);
        StageBloom(settings);
        StageFlare(settings);
        StageComposite(settings);
        StageGrain(settings);
        StageSensorFailure(settings);
        StageVhs(settings);
    }

private:
    void StageBloom(const PostProcessSettings& settings);
    void StageFlare(const PostProcessSettings& settings);
    void StageComposite(const PostProcessSettings& settings);
    void StageGrain(const PostProcessSettings& settings);
    void StageOptics(const PostProcessSettings& settings);
    void StageSensorHits(const PostProcessSettings& settings);
    void StageSensorFailure(const PostProcessSettings& settings);
    void StageVhs(const PostProcessSettings& settings);

    uint32_t m_width = 0, m_height = 0;

    std::vector<Half4> m_input;   // linear HDR in
    std::vector<Half4> m_output;  // graded out

    // Bloom bright pyramid (kBloomLevels half-res levels). mip0 holds the final
    // accumulated bloom after StageBloom; StageComposite samples it.
    std::array<std::vector<Half4>, kBloomLevels> m_bloom;
    std::array<uint32_t, kBloomLevels>           m_bloomW{};
    std::array<uint32_t, kBloomLevels>           m_bloomH{};

    // Lens flare: a half-res flare layer filled by StageFlare (sampled by the
    // composite), plus the host-precomputed model (PSF + ghost table, rebuilt
    // only when the aperture/lens settings change) and the per-frame emitters.
    std::vector<Half4>        m_flare;
    uint32_t                  m_flareW = 0, m_flareH = 0;
    LensFlareModel            m_flareModel;
    std::vector<FlareEmitter> m_emitters;

    // Lens-PSF bloom (BloomMode::Lens): the half-res exposed image is convolved
    // with the lens PSF by FFT on a zero-padded power-of-two grid (padding >= the
    // kernel radius, so nothing wraps around). The kernel's spectrum depends only
    // on the settings and the frame size and is rebuilt when either changes.
    void StageLensBloom(const PostProcessSettings& s, const Half4* src);
    std::array<std::vector<Cplx>, 3> m_lensKernel;   // per channel, spectrum
    std::vector<Cplx>                m_lensGrid;     // scratch, one channel
    size_t                           m_lensNx = 0, m_lensNy = 0;
    uint64_t                         m_lensKernelHash = 0;

    // Whole-image ghosts (GhostSource::Image), added to the flare layer: per ghost,
    // the quarter-res exposed image scaled through the frame centre and convolved
    // (FFT) with that ghost's iris, accumulated in frequency space.
    void StageImageGhosts(const PostProcessSettings& s);

        // Camera stress: private bloom source = input + radiation hits (the caller's
    // input buffer is never modified). Valid only between StageSensorHits and
    // the StageBloom that consumes it.
    std::vector<Half4> m_hitSource;
    bool               m_hitSourceValid = false;
    std::vector<Half4> m_failSource;   // display image the link-failure gather reads

    // Camera style: the image the failing optics form (pre-exposure, like the input)
    // and the sensor's blooming spill (exposed units). Valid from StageOptics until
    // the StageComposite that consumes them.
    std::vector<Half4> m_optics;
    std::vector<Half4> m_smear;
    bool               m_opticsValid = false;
    bool               m_smearValid  = false;
    const Half4* StressSource() const { return m_opticsValid ? m_optics.data() : m_input.data(); }

    // Cracked front element (LensCrack.h): per-texel fragment shares and crack-face
    // light, and the light those faces diffract and scatter (quarter-res FFT, one
    // kernel spectrum per orientation bin and channel, cached per grid size).
    void StageCrackScatter(const PostProcessSettings& s);
    LensCrackField                 m_crackField;
    std::vector<std::vector<Cplx>> m_crackKernel;    // kCrackBins * 3
    std::vector<Cplx>              m_crackGrid, m_crackAcc;
    size_t                         m_crackNx = 0, m_crackNy = 0;
    int                            m_crackKernelQh = 0;
    float                          m_crackKernelGlow = 0.0f;

    // VHS (StageVhs): the display image the record chain reads, and the chain's work buffer.
    std::vector<Half4> m_vhsIn;
    std::vector<float> m_vhsWork;
};

} // namespace bhr::post
