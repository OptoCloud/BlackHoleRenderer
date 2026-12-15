#pragma once

// PostProcessBackend/CpuPostProcessBackend.h: the post-process backend (the only
// one since the CUDA backend was removed). Runs the shared PostProcessCore
// per-pixel math on a CPU thread pool over plain host Half4 buffers. No Vulkan,
// no CUDA; it serves the app's "Post FX" grade, FlareLab and the PostProcessor CLI.

#include "PostProcessCore/IPostProcessBackend.h"
#include "PostProcessCore/Fft.h"
#include "PostProcessCore/LensCrack.h"
#include "PostProcessCore/LensFlareModel.h"

#include <array>
#include <vector>

namespace bhr::post {

class CpuPostProcessBackend final : public IPostProcessBackend
{
public:
    CpuPostProcessBackend() = default;
    ~CpuPostProcessBackend() override = default;

    CpuPostProcessBackend(const CpuPostProcessBackend&) = delete;
    CpuPostProcessBackend& operator=(const CpuPostProcessBackend&) = delete;

    bool Init(uint32_t frameWidth, uint32_t frameHeight) override;
    void Shutdown() override;
    void Resize(uint32_t frameWidth, uint32_t frameHeight) override;

    Half4*   InputBuffer()  override { return m_input.data(); }
    Half4*   OutputBuffer() override { return m_output.data(); }
    uint32_t Width()  const override { return m_width; }
    uint32_t Height() const override { return m_height; }

    void StageBloom(const PostProcessSettings& settings) override;
    void StageFlare(const PostProcessSettings& settings) override;
    void StageComposite(const PostProcessSettings& settings) override;
    void StageGrain(const PostProcessSettings& settings) override;
    void StageOptics(const PostProcessSettings& settings) override;
    void StageSensorHits(const PostProcessSettings& settings) override;
    void StageSensorFailure(const PostProcessSettings& settings) override;
    void StageVhs(const PostProcessSettings& settings) override;

    bool       IsAvailable() const override { return m_width > 0 && m_height > 0; }
    const char* Name()        const override { return "CPU"; }

private:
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
