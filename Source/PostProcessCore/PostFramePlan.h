#pragma once

// PostProcessCore/PostFramePlan.h - every per-frame decision of the post-process chain, made
// once for both backends (CpuPostProcessBackend and GpuPostChain): which stages run, the
// bloom variant, the per-frame blocks the stages read, and where a backend's capabilities
// make it approximate the CPU reference. PlanFrame is a pure function of the settings, the
// frame size, the backend's capabilities and the host models it was handed; no Vulkan, so
// every decision is testable on the CPU (Tests/TestPostPlan.cpp).
//
// The stage order is data: kPostStages, checked at compile time (phases never go back from
// display-referred to linear, and the output dither is last).

#include "PostProcessCore/LensBloom.h"
#include "PostProcessCore/LensCrack.h"
#include "PostProcessCore/PostFrameBuilders.h"
#include "PostProcessCore/Vhs.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bhr::post {

// The chain's stages, in execution order (kPostStages is indexed by this enum).
enum class PostStage : uint8_t
{
    Optics,          // Camera style: defocus, astigmatism, cracked element (+ crack scatter)
    Smear,           // Camera style: blooming spill along the columns
    Hits,            // radiation hits into a private bloom source
    Bloom,           // pyramid or lens-PSF bloom (FramePlan::lensBloom)
    Flare,           // PSF starburst, ghosts, anamorphic streaks
    Composite,       // exposure .. tone map .. gamma: linear in, display-referred out
    Grain,           // film grain
    ClassicFailure,  // Classic style readout failure
    Link,            // Physical style link and codec failure
    Vhs,             // VHS record and playback
    Dither,          // quantisation for an 8-bit sink
    Count
};
inline constexpr size_t kPostStageCount = static_cast<size_t>(PostStage::Count);

// Linear: scene-referred HDR. Display: display-referred, after the tone map. Output: the
// sink's quantisation, run by the sink (the display pass, the PNG writer), never by the
// chain, so EXR outputs stay undithered.
enum class PostPhase : uint8_t { Linear, Display, Output };

struct PostStageInfo
{
    PostStage        id;
    PostPhase        phase;
    std::string_view name;
};

inline constexpr std::array<PostStageInfo, kPostStageCount> kPostStages = {{
    {PostStage::Optics,         PostPhase::Linear,  "optics"},
    {PostStage::Smear,          PostPhase::Linear,  "smear"},
    {PostStage::Hits,           PostPhase::Linear,  "hits"},
    {PostStage::Bloom,          PostPhase::Linear,  "bloom"},
    {PostStage::Flare,          PostPhase::Linear,  "flare"},
    {PostStage::Composite,      PostPhase::Display, "composite"},
    {PostStage::Grain,          PostPhase::Display, "grain"},
    {PostStage::ClassicFailure, PostPhase::Display, "classicFailure"},
    {PostStage::Link,           PostPhase::Display, "link"},
    {PostStage::Vhs,            PostPhase::Display, "vhs"},
    {PostStage::Dither,         PostPhase::Output,  "dither"},
}};

// Row i describes stage i; phases never decrease (no display stage before a linear one);
// the dither is the last stage and the only output one.
constexpr bool PostStageOrderValid(const std::array<PostStageInfo, kPostStageCount>& t)
{
    for (size_t i = 0; i < t.size(); ++i)
    {
        if (static_cast<size_t>(t[i].id) != i) return false;
        if (i > 0 && t[i].phase < t[i - 1].phase) return false;
        if ((t[i].phase == PostPhase::Output) != (t[i].id == PostStage::Dither)) return false;
    }
    return t.back().id == PostStage::Dither;
}
static_assert(PostStageOrderValid(kPostStages), "post stage order (kPostStages)");

// Where a frame's grade differs from the CPU reference (GpuPostChain::LastApproximations).
inline constexpr uint32_t kPostApproxAutoSources   = 1u << 0;
inline constexpr uint32_t kPostApproxImageGhosts   = 1u << 1;
inline constexpr uint32_t kPostApproxCrackScatter  = 1u << 2;
inline constexpr uint32_t kPostApproxLensGridLimit = 1u << 3;

// What a backend can run. The defaults are the CPU reference's.
struct PostCaps
{
    bool     autoSources   = true;    // scan the HDR for unresolved flare sources
    bool     imageGhosts   = true;    // whole-image ghosts (one FFT pair per ghost)
    bool     crackScatter  = true;    // light scattered by the crack faces (FFTs per bin)
    bool     fuseComposite = false;   // grain and Classic failure inside the composite step
    uint32_t maxFftN       = 0;       // longest lens-bloom FFT line; 0 = no limit
};

// The host models a decision depends on, as the backend holds them for this frame.
struct PlanModels
{
    const LensCrackField* crack = nullptr;   // built for these settings and this size; null: none
};

struct FramePlan
{
    int      w = 0, h = 0;
    int      mipW = 0, mipH = 0;         // bloom level 0 = flare layer (half resolution)
    uint32_t runs   = 0;                 // bit per PostStage the backend runs as its own step
    uint32_t approx = 0;                 // kPostApprox* bits
    PostParams params{};                 // MakePostParams, with the backend's substitutions

    bool camera         = false;         // Camera style composite (cam), else the sensor (upset)
    bool cracked        = false;         // the crack field is active
    bool crackScatter   = false;         // Optics adds the crack-face scatter
    bool lensBloom      = false;         // Bloom variant: lens PSF by FFT, else the pyramid
    bool autoSources    = false;         // Flare: scan the image for unresolved sources
    bool imageGhosts    = false;         // Flare: whole-image ghosts
    bool grain          = false;         // film grain on (own step or inside the composite)
    bool classicFailure = false;         // Classic failure on (own step or inside the composite)

    CamOptics   optics{};
    CamFrame    cam{};                   // hasSmear set when Smear runs
    SensorUpset upset{};
    LinkFrame   link{};
    float       smearA = 0.0f, smearK = 0.0f;   // blooming spill recursion and normalisation
    LensBloomGrid lensGrid{};
    VhsFrame    vhs{};

    [[nodiscard]] bool Runs(PostStage s) const { return (runs >> static_cast<uint32_t>(s)) & 1u; }
};

// The frame's decisions for a w x h frame (w, h > 0) of the resolved settings.
[[nodiscard]] FramePlan PlanFrame(const PostProcessSettings& s, int w, int h, const PostCaps& caps,
                                  const PlanModels& models);

} // namespace bhr::post
