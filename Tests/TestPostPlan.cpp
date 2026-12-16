// PlanFrame (PostProcessCore/PostFramePlan.h): the per-frame decisions both post backends
// consume, checked on the CPU for the reference's capabilities and the GPU chain's.

#include "PostProcessCore/PostFramePlan.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <string>
#include <utility>

using namespace bhr::post;
using Settings = PostProcessSettings;

namespace {

constexpr int W = 320, H = 180;

// The GPU chain's capabilities (GpuPostChain.cpp: kGpuCaps).
constexpr PostCaps kGpu{.autoSources = false, .imageGhosts = false, .crackScatter = false,
                        .fuseComposite = true, .maxFftN = 4096};

uint32_t Mask(std::initializer_list<PostStage> stages)
{
    uint32_t m = 0;
    for (PostStage s : stages) m |= 1u << static_cast<uint32_t>(s);
    return m;
}

// Everything off that is on by default, so a case names exactly what it turns on.
Settings Plain()
{
    Settings s;
    s.bloomEnable = false;
    return s;
}

struct Case
{
    std::string                    name;
    std::function<void(Settings&)> set;
    uint32_t                       cpuRuns, gpuRuns;
    uint32_t                       gpuApprox = 0;     // the CPU never approximates
};

using enum PostStage;

const Case kCases[] = {
    {"plain: composite only", [](Settings&) {}, Mask({Composite}), Mask({Composite})},
    {"pyramid bloom", [](Settings& s) { s.bloomEnable = true; s.bloomMode = Settings::BloomMode::Pyramid; },
     Mask({Bloom, Composite}), Mask({Bloom, Composite})},
    {"lens bloom", [](Settings& s) { s.bloomEnable = true; s.bloomMode = Settings::BloomMode::Lens; },
     Mask({Bloom, Composite}), Mask({Bloom, Composite})},
    {"hits need the bloom", [](Settings& s) { s.stressRadiation = 1.0f; },
     Mask({Composite}), Mask({Composite})},
    {"hits with bloom", [](Settings& s) { s.stressRadiation = 1.0f; s.bloomEnable = true; },
     Mask({Hits, Bloom, Composite}), Mask({Hits, Bloom, Composite})},
    {"flare, point ghosts", [](Settings& s) { s.flareEnable = true; s.ghostSource = Settings::GhostSource::Points; },
     Mask({Flare, Composite}), Mask({Flare, Composite})},
    {"flare, image ghosts", [](Settings& s) { s.flareEnable = true; s.ghostSource = Settings::GhostSource::Image; },
     Mask({Flare, Composite}), Mask({Flare, Composite}), kPostApproxImageGhosts},
    {"flare, image ghosts off", [](Settings& s) { s.flareEnable = true; s.ghostsEnable = false; },
     Mask({Flare, Composite}), Mask({Flare, Composite})},
    {"flare, auto sources", [](Settings& s) { s.flareEnable = true; s.ghostSource = Settings::GhostSource::Points; s.autoSourcesEnable = true; },
     Mask({Flare, Composite}), Mask({Flare, Composite}), kPostApproxAutoSources},
    {"auto sources without flare", [](Settings& s) { s.autoSourcesEnable = true; },
     Mask({Composite}), Mask({Composite})},
    {"grain: own step on the CPU, fused on the GPU", [](Settings& s) { s.grainEnable = true; },
     Mask({Composite, Grain}), Mask({Composite})},
    {"classic failure", [](Settings& s) { s.glitchStyle = Settings::GlitchStyle::Classic; s.stressThermal = 1.0f; },
     Mask({Composite, ClassicFailure}), Mask({Composite})},
    {"classic style, no heat", [](Settings& s) { s.glitchStyle = Settings::GlitchStyle::Classic; s.stressRadiation = 0.5f; },
     Mask({Composite}), Mask({Composite})},
    {"physical link", [](Settings& s) { s.glitchStyle = Settings::GlitchStyle::Physical; s.stressLink = 1.0f; },
     Mask({Composite, Link}), Mask({Composite, Link})},
    {"physical link follows heat", [](Settings& s) { s.stressThermal = 1.0f; },
     Mask({Composite, Link}), Mask({Composite, Link})},
    {"link off at zero strength", [](Settings& s) { s.stressLink = 0.0f; },
     Mask({Composite}), Mask({Composite})},
    {"vhs", [](Settings& s) { s.vhsEnable = true; s.vhsWear = 0.5f; },
     Mask({Composite, Vhs}), Mask({Composite, Vhs})},
    {"vhs at zero wear", [](Settings& s) { s.vhsEnable = true; s.vhsWear = 0.0f; },
     Mask({Composite}), Mask({Composite})},
    {"camera style at zero strength", [](Settings& s) { s.glitchStyle = Settings::GlitchStyle::Camera; s.stressDose = 5.0f; },
     Mask({Composite}), Mask({Composite})},
};

class PostPlanCase : public ::testing::TestWithParam<Case> {};

} // namespace

TEST_P(PostPlanCase, StagesAndApproximations)
{
    const Case& c = GetParam();
    Settings s = Plain();
    c.set(s);
    const FramePlan cpu = PlanFrame(s, W, H, PostCaps{}, {});
    const FramePlan gpu = PlanFrame(s, W, H, kGpu, {});
    EXPECT_EQ(cpu.runs, c.cpuRuns) << c.name;
    EXPECT_EQ(gpu.runs, c.gpuRuns) << c.name;
    EXPECT_EQ(cpu.approx, 0u) << c.name;
    EXPECT_EQ(gpu.approx, c.gpuApprox) << c.name;
    EXPECT_FALSE(cpu.Runs(Dither)) << "the sinks dither, never the chain";
    // The effect flags are the same on both; only the step they run in differs.
    EXPECT_EQ(cpu.grain, s.grainEnable);
    EXPECT_EQ(gpu.grain, cpu.grain);
    EXPECT_EQ(gpu.classicFailure, cpu.classicFailure);
}

INSTANTIATE_TEST_SUITE_P(Table, PostPlanCase, ::testing::ValuesIn(kCases),
                         [](const ::testing::TestParamInfo<Case>& i) { return "Case" + std::to_string(i.index); });

TEST(PostPlan, StageTableOrder)
{
    static_assert(PostStageOrderValid(kPostStages));
    auto table = kPostStages;
    std::swap(table[static_cast<size_t>(Bloom)], table[static_cast<size_t>(Composite)]);
    EXPECT_FALSE(PostStageOrderValid(table)) << "rows out of order";
    table = kPostStages;
    table[static_cast<size_t>(Hits)].phase = PostPhase::Display;      // a display stage before the linear bloom
    EXPECT_FALSE(PostStageOrderValid(table));
    table = kPostStages;
    table[static_cast<size_t>(Vhs)].phase = PostPhase::Output;        // output before the dither
    EXPECT_FALSE(PostStageOrderValid(table));
    EXPECT_EQ(kPostStages.back().id, Dither);
}

TEST(PostPlan, LensBloomVariantAndGridLimit)
{
    Settings s = Plain();
    s.bloomEnable = true;
    s.bloomMode = Settings::BloomMode::Lens;
    const FramePlan cpu = PlanFrame(s, W, H, PostCaps{}, {});
    ASSERT_TRUE(cpu.lensBloom);
    EXPECT_EQ(cpu.lensGrid.nx, LensBloomGridSize(s, cpu.mipW, cpu.mipH).nx);
    EXPECT_EQ(cpu.params.bloomMode, MakePostParams(s).bloomMode);

    // A grid longer than the backend's FFT: pyramid instead, and the composite is told.
    PostCaps small = kGpu;
    small.maxFftN = static_cast<uint32_t>(cpu.lensGrid.nx / 2);
    const FramePlan gpu = PlanFrame(s, W, H, small, {});
    EXPECT_FALSE(gpu.lensBloom);
    EXPECT_TRUE(gpu.Runs(Bloom));
    EXPECT_EQ(gpu.approx, kPostApproxLensGridLimit);
    EXPECT_EQ(gpu.params.bloomMode, kBloomPyramid);

    s.bloomMode = Settings::BloomMode::Pyramid;
    EXPECT_FALSE(PlanFrame(s, W, H, PostCaps{}, {}).lensBloom);
}

TEST(PostPlan, ImageGhostsBecomePointGhostsOnTheGpu)
{
    Settings s = Plain();
    s.flareEnable = true;
    s.ghostSource = Settings::GhostSource::Image;
    EXPECT_TRUE(PlanFrame(s, W, H, PostCaps{}, {}).imageGhosts);
    EXPECT_EQ(PlanFrame(s, W, H, PostCaps{}, {}).params.ghostSource, MakePostParams(s).ghostSource);
    const FramePlan gpu = PlanFrame(s, W, H, kGpu, {});
    EXPECT_FALSE(gpu.imageGhosts);
    EXPECT_EQ(gpu.params.ghostSource, kGhostPoints);
}

TEST(PostPlan, AutoSourcesOnlyWhereTheImageIsOnTheHost)
{
    Settings s = Plain();
    s.flareEnable = true;
    s.autoSourcesEnable = true;
    EXPECT_TRUE(PlanFrame(s, W, H, PostCaps{}, {}).autoSources);
    EXPECT_FALSE(PlanFrame(s, W, H, kGpu, {}).autoSources);
}

TEST(PostPlan, CameraStyleOpticsSmearAndComposite)
{
    Settings s = Plain();
    s.glitchStyle = Settings::GlitchStyle::Camera;
    s.stressThermal = 1.0f;
    s.stressTidalCA = 1.0f;
    const FramePlan p = PlanFrame(s, W, H, PostCaps{}, {});
    ASSERT_TRUE(p.camera);
    const CamOptics o = BuildCamOptics(s, W, H);
    CamFrame f = BuildCamFrame(s, W, H);
    const bool smear = f.sat < 1e3f && f.reset == 0u;
    EXPECT_EQ(p.Runs(Optics), o.active != 0u);
    EXPECT_EQ(p.Runs(Smear), smear);
    EXPECT_EQ(p.cam.hasSmear, smear ? 1u : 0u);
    EXPECT_EQ(p.optics.taps, o.taps);
    EXPECT_FALSE(p.Runs(Link)) << "the camera style has no link";
    if (smear)
    {
        const float a = std::exp(-1.0f / std::max(f.bloomLen, 0.5f));
        EXPECT_EQ(p.smearA, a);
        EXPECT_EQ(p.smearK, 0.5f * (1.0f - a) / a);
    }
    // The sensor block belongs to the other styles.
    s.glitchStyle = Settings::GlitchStyle::Physical;
    const FramePlan q = PlanFrame(s, W, H, PostCaps{}, {});
    EXPECT_FALSE(q.camera);
    EXPECT_FALSE(q.Runs(Optics));
    EXPECT_FALSE(q.Runs(Smear));
}

TEST(PostPlan, CrackedLensRunsOpticsAndScatterOnlyOnTheCpu)
{
    Settings s = Plain();
    s.glitchStyle = Settings::GlitchStyle::Camera;
    s.stressThermal = 0.1f;     // camera style on, optics barely blurred
    LensCrackField crack;
    crack.nFrag = 2;
    const FramePlan none = PlanFrame(s, W, H, PostCaps{}, {});
    const FramePlan cpu  = PlanFrame(s, W, H, PostCaps{}, {&crack});
    EXPECT_TRUE(cpu.cracked);
    EXPECT_TRUE(cpu.Runs(Optics));
    EXPECT_TRUE(cpu.crackScatter);
    EXPECT_EQ(none.Runs(Optics), BuildCamOptics(s, W, H).active != 0u);

    // The GPU leaves the scatter out, and says so only when there is light to scatter.
    FramePlan gpu = PlanFrame(s, W, H, kGpu, {&crack});
    EXPECT_TRUE(gpu.Runs(Optics));
    EXPECT_FALSE(gpu.crackScatter);
    EXPECT_EQ(gpu.approx, 0u);
    crack.binTotal[3] = 0.5f;
    gpu = PlanFrame(s, W, H, kGpu, {&crack});
    EXPECT_EQ(gpu.approx, kPostApproxCrackScatter);

    // A crack field is ignored outside the camera style.
    s.glitchStyle = Settings::GlitchStyle::Physical;
    EXPECT_FALSE(PlanFrame(s, W, H, PostCaps{}, {&crack}).cracked);
}

TEST(PostPlan, FrameBlocksMatchTheBuilders)
{
    Settings s = Plain();
    s.stressThermal = 1.0f;
    s.stressRadiation = 0.5f;
    s.stressSeed = 7u;
    s.frameIndex = 3u;
    const FramePlan p = PlanFrame(s, W, H, PostCaps{}, {});
    const SensorUpset u = SensorUpsetAt(s);
    EXPECT_EQ(p.upset.gain, u.gain);
    EXPECT_EQ(p.upset.reset, u.reset);
    const LinkFrame l = BuildLinkFrame(s, W, H);
    EXPECT_EQ(p.link.active, l.active);
    EXPECT_EQ(p.link.nDrops, l.nDrops);
    EXPECT_EQ(p.mipW, static_cast<int>(BloomMipDim(W, 0)));
    EXPECT_EQ(p.mipH, static_cast<int>(BloomMipDim(H, 0)));

    s.vhsEnable = true;
    s.vhsWear = 1.0f;
    const FramePlan v = PlanFrame(s, W, H, PostCaps{}, {});
    EXPECT_EQ(v.vhs.gens, BuildVhsFrame(s, W, H).gens);
    EXPECT_GE(v.vhs.gens, 1u);
}
