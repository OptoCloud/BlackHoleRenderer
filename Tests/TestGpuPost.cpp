// TestGpuPost.cpp - drift tests: the GPU post chain (Source/PostProcessGpu/GpuPostChain,
// Shaders/Post/*.hlsl) against the CPU backend (the export reference) on the same input.
// Both run the same per-pixel source (Shaders/Post/PostShared.hlsli), so what may differ
// is only floating point: GPU transcendentals (exp2/log2/pow/sin/cos, a few ulp in the
// Vulkan precision rules) against the MSVC CRT, fused multiply-adds, the FFT's summation
// order (lens bloom), and the half-float rounding between stages (2^-11 relative, so a
// flip of one rounding is <= 4.9e-4 on a display value <= 1).
//
// Every GPU store rounds to half exactly like the CPU (round to nearest even,
// Post/PostGpu.hlsli RoundHalf), so the only drift left is the last float bit flipping a
// half rounding now and then.
// Tolerances (display-referred values in [0,1]):
//   kMaxAbs  = 1e-3: two half-float steps at 1.0 (2 x 2^-11); measured worst case 1 step
//              (4.9e-4), 2 steps in the Classic style (a flip before its own rounding).
//   kMeanAbs = 1e-5: measured <= 6e-7; one systematic half-ulp bias would be ~2e-4 and a
//              wrong constant or stage order far more.
//   The stress styles draw their random events from integer hashes (exact on both), so
//   they meet the same bounds. Stages the live chain approximates (LastApproximations)
//   are checked only for the flag, or away from what they leave out.
//
// Device: the first Vulkan 1.3 device, discrete first (BHR_TEST_GPU=<substring> picks
// one); none -> SKIPPED. Every submission is one small frame (320x180), far under the
// ~2 s TDR limit; GpuPostPerf times 1280x720.

#include <fmt/format.h>
#include <gtest/gtest.h>

#include "PostProcessBackend/CpuPostProcessBackend.h"
#include "PostProcessCore/LensCrack.h"
#include "PostProcessCore/OutputDither.h"
#include "PostProcessCore/PostEffects.h"
#include "PostProcessGpu/GpuPostChain.h"
#include "PostProcessGpu/HeadlessGpuPost.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace bhr;
using namespace bhr::post;

namespace {

constexpr float kMaxAbs   = 1e-3f;
constexpr float kMeanAbs  = 1e-5f;

// One headless device + chain for the whole suite: PostProcessGpu/HeadlessGpuPost, the
// same class PostProcessor --gpu runs.
class GpuPostHarness
{
public:
    static HeadlessGpuPost& Get()
    {
        static GpuPostHarness h;
        return h.m_gpu;
    }
    static const std::string& Why()
    {
        Get();
        return s_why;
    }

private:
    GpuPostHarness() { m_gpu.Init(BHR_SHADER_DIR, &s_why); }
    HeadlessGpuPost           m_gpu;
    static inline std::string s_why;
};

#define REQUIRE_GPU_POST()                                                                 \
    do {                                                                                   \
        if (!GpuPostHarness::Get().Ok()) GTEST_SKIP() << GpuPostHarness::Why();            \
    } while (0)

// A small HDR scene: sky gradient, a lit disk with texture, bright point sources, a thin
// very bright line (the fold of a disk) and a few saturated blobs.
std::vector<Half4> Scene(int w, int h)
{
    std::vector<Half4> img(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const float u = (x + 0.5f) / w, v = (y + 0.5f) / h;
            Vec3 c(0.02f + 0.3f * v, 0.03f + 0.2f * u, 0.08f + 0.1f * u * v);
            const float dx = (u - 0.55f) * w / h, dy = v - 0.5f;
            const float r = std::sqrt(dx * dx + dy * dy);
            if (r < 0.3f && r > 0.1f)
                c += Vec3(3.0f, 1.8f, 0.9f) * (0.6f + 0.4f * std::sin(40.0f * r + 7.0f * u)) * (0.3f / r);
            if (std::abs(dy + 0.02f * std::sin(9.0f * u)) < 0.004f && u > 0.2f && u < 0.9f)
                c += Vec3(60.0f, 45.0f, 30.0f);
            const float px[4][2] = {{0.2f, 0.25f}, {0.8f, 0.2f}, {0.33f, 0.8f}, {0.7f, 0.75f}};
            for (const auto& p : px)
            {
                const float ex = (u - p[0]) * w, ey = (v - p[1]) * h;
                c += Vec3(400.0f, 300.0f, 500.0f) * std::exp(-(ex * ex + ey * ey) / 1.5f);
            }
            img[static_cast<size_t>(y) * w + x] = geo::ToHalf4(c, 1.0f);
        }
    return img;
}

std::vector<Half4> Cpu(const PostProcessSettings& s, int w, int h, const std::vector<Half4>& in)
{
    CpuPostProcessBackend b;
    b.Init(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
    std::memcpy(b.InputBuffer(), in.data(), in.size() * sizeof(Half4));
    b.Grade(s);
    return std::vector<Half4>(b.OutputBuffer(), b.OutputBuffer() + in.size());
}

struct Drift { float maxAbs = 0.0f; double meanAbs = 0.0; double fracOver = 0.0; };

Drift Compare(const std::vector<Half4>& a, const std::vector<Half4>& b, float tol)
{
    Drift d;
    size_t over = 0;
    for (size_t i = 0; i < a.size(); ++i)
    {
        const uint16_t* pa = &a[i].x;
        const uint16_t* pb = &b[i].x;
        float worst = 0.0f;
        for (int c = 0; c < 3; ++c)
        {
            const float e = std::fabs(geo::HalfBitsToFloat(pa[c]) - geo::HalfBitsToFloat(pb[c]));
            worst = std::max(worst, std::isfinite(e) ? e : 1e9f);
            d.meanAbs += std::isfinite(e) ? e : 1.0;
        }
        d.maxAbs = std::max(d.maxAbs, worst);
        over += worst > tol;
    }
    d.meanAbs /= 3.0 * static_cast<double>(a.size());
    d.fracOver = static_cast<double>(over) / static_cast<double>(a.size());
    return d;
}

// One case: CPU vs GPU on the scene at w x h; returns the drift (printed).
Drift RunCase(const char* name, const PostProcessSettings& s, uint32_t expectApprox = 0, int w = 320, int h = 180)
{
    const std::vector<Half4> in = Scene(w, h);
    uint32_t approx = 0;
    const std::vector<Half4> gpu = GpuPostHarness::Get().Run(s, w, h, in, nullptr, &approx);
    const std::vector<Half4> cpu = Cpu(s, w, h, in);
    const Drift d = Compare(cpu, gpu, kMaxAbs);
    fmt::print("  [{}] max {:.3g} mean {:.3g} frac>{:.0e} {:.3g} approx 0x{:x}\n", name, d.maxAbs, d.meanAbs,
                kMaxAbs, d.fracOver, approx);
    EXPECT_EQ(approx, expectApprox) << name;
    return d;
}

void ExpectClose(const Drift& d, float maxAbs = kMaxAbs)
{
    EXPECT_LE(d.maxAbs, maxAbs);
    EXPECT_LE(d.meanAbs, kMeanAbs);
}

PostProcessSettings Base()
{
    PostProcessSettings s;
    s.frameIndex = 17u;
    return s;
}

} // namespace

TEST(GpuPost, ToneMapsAndExposure)
{
    REQUIRE_GPU_POST();
    for (TonemapOperator op : {TonemapOperator::None, TonemapOperator::Reinhard, TonemapOperator::ACES, TonemapOperator::AgX})
    {
        PostProcessSettings s = Base();
        s.bloomEnable = false;
        s.tonemap = op;
        s.exposureEV = -1.5f;
        ExpectClose(RunCase("tonemap", s));
    }
}

// A display with headroom: the GPU chain (PostParams::displayHeadroom through the uploaded
// frame constants) against the CPU backend on the same source, and the independent fact
// that the highlights end above paper white (1) for Reinhard, ACES and AgX, below the peak.
TEST(GpuPost, ToneMapsWithDisplayHeadroom)
{
    REQUIRE_GPU_POST();
    const float headroom = 4.0f;
    for (TonemapOperator op : {TonemapOperator::Reinhard, TonemapOperator::ACES, TonemapOperator::AgX})
    {
        PostProcessSettings s = Base();
        s.bloomEnable = false;
        s.tonemap = op;
        s.exposureEV = 1.0f;
        s.gamma = 1.0f;
        s.displayHeadroom = headroom;
        ExpectClose(RunCase("tonemap headroom", s));

        const std::vector<Half4> gpu = GpuPostHarness::Get().Run(s, 320, 180, Scene(320, 180), nullptr, nullptr);
        float peak = 0.0f;
        for (const Half4& p : gpu)
            peak = std::max(peak, geo::HalfBitsToFloat(p.x));
        EXPECT_GT(peak, 1.05f) << "op " << static_cast<int>(op);          // above paper white
        EXPECT_LT(peak, headroom * 1.001f) << "op " << static_cast<int>(op); // never past the peak
    }
}

TEST(GpuPost, PyramidBloomCaVignetteGrain)
{
    REQUIRE_GPU_POST();
    PostProcessSettings s = Base();
    s.bloomMode = PostProcessSettings::BloomMode::Pyramid;
    s.bloomIntensity = 0.3f;
    s.lateralCA = 3.0f;
    s.vignette = 0.7f;
    s.grainEnable = true;
    s.grainStrength = 0.1f;
    s.tonemap = TonemapOperator::AgX;
    ExpectClose(RunCase("pyramid+ca+vignette+grain", s));
}

TEST(GpuPost, LensBloomByGpuFft)
{
    REQUIRE_GPU_POST();
    PostProcessSettings s = Base();            // the default: lens-PSF bloom with diffraction
    ExpectClose(RunCase("lens bloom", s));
    s.diffractionEnable = false;
    s.bloomIntensity = 0.2f;
    ExpectClose(RunCase("lens bloom, halo only", s));
}

TEST(GpuPost, FlareExplicitLightsPointGhostsStreak)
{
    REQUIRE_GPU_POST();
    PostProcessSettings s = Base();
    s.bloomMode = PostProcessSettings::BloomMode::Pyramid;
    s.flareEnable = true;
    s.flareIntensity = 0.5f;
    s.ghostSource = PostProcessSettings::GhostSource::Points;
    s.anamorphicStreak = 0.5f;
    s.flareLightCount = 2;
    s.flareLightUV[0] = Vec2(0.2f, 0.25f);   s.flareLightColor[0] = Vec3(400.0f, 300.0f, 500.0f);
    s.flareLightUV[1] = Vec2(0.7f, 0.75f);   s.flareLightColor[1] = Vec3(200.0f, 250.0f, 100.0f);
    ExpectClose(RunCase("flare points", s));
    // Image ghosts are a CPU-only stage: the live chain draws point ghosts and says so.
    s.ghostSource = PostProcessSettings::GhostSource::Image;
    RunCase("flare, image ghosts (approximated)", s, GpuPostChain::kApproxImageGhosts);
}

TEST(GpuPost, SensorNoiseAndPhysicalLink)
{
    REQUIRE_GPU_POST();
    PostProcessSettings s = Base();
    s.sensorNoiseEnable = true;
    s.stressRadiation = 0.5f;
    s.stressTidalCA = 0.4f;
    s.stressThermal = 0.6f;
    s.glitchStyle = PostProcessSettings::GlitchStyle::Physical;
    ExpectClose(RunCase("physical", s));
}

TEST(GpuPost, ClassicFailure)
{
    REQUIRE_GPU_POST();
    PostProcessSettings s = Base();
    s.stressThermal = 0.8f;
    s.stressRadiation = 0.3f;
    s.glitchStyle = PostProcessSettings::GlitchStyle::Classic;
    ExpectClose(RunCase("classic", s));
}

TEST(GpuPost, CameraStyleOpticsSmearSensor)
{
    REQUIRE_GPU_POST();
    PostProcessSettings s = Base();
    s.glitchStyle = PostProcessSettings::GlitchStyle::Camera;
    s.stressRadiation = 0.6f;
    s.stressTidalCA = 0.5f;               // below the first crack: no crack-face scatter
    s.stressTidalPeak = 0.5f;
    s.stressThermal = 0.5f;
    ASSERT_EQ(LensCrackKey(s, 320, 180), 0u);
    ExpectClose(RunCase("camera", s));
}

TEST(GpuPost, CameraStyleCrackDirectLight)
{
    REQUIRE_GPU_POST();
    // A cracked lens: the GPU draws the fragments' direct light, not the light the crack
    // faces scatter (a CPU-only FFT stage), so it is checked against the CPU grade with
    // the faces' scatter left out of the comparison: only where the crack takes no light.
    PostProcessSettings s = Base();
    s.glitchStyle = PostProcessSettings::GlitchStyle::Camera;
    // Cover glass: its faces touch only pixels near a crack, leaving most of the frame
    // free of the CPU-only scatter (a lens element's faces lie in every footprint).
    s.crackSite = PostProcessSettings::CrackSite::CoverGlass;
    s.stressTidalCA = 0.3f;
    s.stressTidalPeak = 1.0f;
    s.fractureAxis[0] = 0.4f;
    s.fractureAxis[1] = kFractureAxisRadial;
    const int w = 320, h = 180;
    const std::vector<Half4> in = Scene(w, h);
    uint32_t approx = 0;
    const std::vector<Half4> gpu = GpuPostHarness::Get().Run(s, w, h, in, nullptr, &approx);
    const std::vector<Half4> cpu = Cpu(s, w, h, in);
    EXPECT_EQ(approx, GpuPostChain::kApproxCrackScatter);
    LensCrackField f;
    BuildLensCrackField(BuildLensCrackNet(s, w, h), s, w, h, f);
    ASSERT_TRUE(f.Active());
    // The scatter reaches up to half a frame height (streaks): compare only pixels far
    // from any crack face, where the scatter adds little, with the flip tolerance.
    size_t n = 0, over = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            if (SampleLensCrack(f, x, y).direct < 0.999f) continue;
            ++n;
            const size_t i = static_cast<size_t>(y) * w + x;
            for (int c = 0; c < 3; ++c)
            {
                const float e = std::fabs(geo::HalfBitsToFloat((&cpu[i].x)[c]) - geo::HalfBitsToFloat((&gpu[i].x)[c]));
                if (e > 0.05f) { ++over; break; }
            }
        }
    fmt::print("  [camera crack] {} pixels off the faces, {} differ by > 0.05\n", n, over);
    ASSERT_GT(n, static_cast<size_t>(w * h / 2));
    EXPECT_LE(static_cast<double>(over), 0.05 * static_cast<double>(n));
}

// The effect system resolves the grade on the host; the GPU chain and the CPU backend
// both grade the resolved settings, so a driver-driven grade drifts no more than a static one.
TEST(GpuPost, EffectSystemResolvedGrade)
{
    REQUIRE_GPU_POST();
    PostProcessSettings a = Base();
    a.glitchStyle = PostProcessSettings::GlitchStyle::Physical;
    a.grainEnable = true;
    a.sensorNoiseEnable = true;
    a.fxResponse[static_cast<int>(PostEffect::Grain)] = PostResponseOf(kDriverThermal);
    PostResponse& b = a.fxResponse[static_cast<int>(PostEffect::Bloom)];
    b.count = 2;
    b.term[1] = {kDriverRadiation, 2.0f, 0.2f, 1.5f};
    a.linkMax = 0.7f;
    PostDriverTrack track;
    for (int i = 0; i < 48; ++i)
    {
        PostDriverSample smp;
        smp.v[static_cast<int>(PostDriverBase::Radiation)] = 0.02 * i;
        smp.v[static_cast<int>(PostDriverBase::Tidal)]     = 0.01 * i;
        smp.v[static_cast<int>(PostDriverBase::Thermal)]   = 0.5 + 0.005 * i;
        track.frames.push_back(smp);
    }
    PostProcessSettings s = ResolvePostFrame(a, PostFrameInSequence(track, a, 40));
    s.frameIndex = 40;
    ASSERT_GT(s.stressRadiation, 0.5f);
    ASSERT_GT(s.bloomIntensity, a.bloomIntensity);
    ExpectClose(RunCase("effect system (physical, driven)", s));
}

// The VHS chain (Post/PostVhs.hlsli) on the GPU against the CPU reference. Float rounding
// differs (FMA contraction, the order of the IIR sums), and the chain has threshold events
// that turn a rounding difference into a visible one: an FM phase slip (click) when noise
// takes the carrier near zero, the dropout compensator's hysteresis, the sync slicer feeding
// the H PLL, the colour killer. A tape in good shape has few events: almost every pixel
// within 2/255 and the mean drift far below one code. A wrecked one is chaotic: the same
// tape statistically (block means, noise level), not pixel for pixel.
struct VhsDrift { Drift px; double blockMean = 0.0; double noiseRatio = 1.0; };

VhsDrift VhsCompare(const char* name, const PostProcessSettings& s)
{
    const int w = 320, h = 180, B = 16;
    const std::vector<Half4> in = Scene(w, h);
    const std::vector<Half4> gpu = GpuPostHarness::Get().Run(s, w, h, in);
    const std::vector<Half4> cpu = Cpu(s, w, h, in);
    VhsDrift d;
    d.px = Compare(cpu, gpu, 2.0f / 255.0f);
    auto val = [](const std::vector<Half4>& img, size_t i, int c) { return geo::HalfBitsToFloat((&img[i].x)[c]); };
    // 16 x 16 block means, and the pixel-to-pixel noise (horizontal differences).
    double bm = 0.0, nc = 0.0, ng = 0.0;
    int blocks = 0;
    for (int by = 0; by + B <= h; by += B)
        for (int bx = 0; bx + B <= w; bx += B)
            for (int c = 0; c < 3; ++c)
            {
                double a = 0.0, b = 0.0;
                for (int y = by; y < by + B; ++y)
                    for (int x = bx; x < bx + B; ++x)
                    {
                        const size_t i = static_cast<size_t>(y) * w + x;
                        a += val(cpu, i, c); b += val(gpu, i, c);
                        if (x + 1 < bx + B)
                        {
                            const double ec = val(cpu, i + 1, c) - val(cpu, i, c), eg = val(gpu, i + 1, c) - val(gpu, i, c);
                            nc += ec * ec; ng += eg * eg;
                        }
                    }
                bm += std::fabs(a - b) / (B * B);
                ++blocks;
            }
    d.blockMean = bm / blocks;
    d.noiseRatio = std::sqrt(ng / std::max(nc, 1e-12));
    fmt::print("  [{}] max {:.3g} mean {:.3g} pixels > 2/255: {:.4g}  block mean {:.3g}  noise gpu/cpu {:.3f}\n", name, d.px.maxAbs,
                d.px.meanAbs, d.px.fracOver, d.blockMean, d.noiseRatio);
    return d;
}

TEST(GpuPost, VhsMatchesCpu)
{
    REQUIRE_GPU_POST();
    PostProcessSettings s = Base();
    s.vhsEnable = true;
    s.vhsWear = 0.3f;
    VhsDrift d = VhsCompare("vhs ntsc sp 0.3", s);
    EXPECT_LE(d.px.meanAbs, 2e-4);
    EXPECT_LE(d.px.fracOver, 2e-3);
    s.vhsFormat = PostProcessSettings::VhsFormat::PAL;
    s.vhsWear = 0.5f;
    d = VhsCompare("vhs pal sp 0.5", s);
    EXPECT_LE(d.px.meanAbs, 2e-4);
    EXPECT_LE(d.px.fracOver, 2e-3);
}

TEST(GpuPost, VhsWreckedTapeSameStatistics)
{
    REQUIRE_GPU_POST();
    PostProcessSettings s = Base();
    s.vhsEnable = true;
    s.vhsSpeed = PostProcessSettings::VhsSpeed::EP;
    s.vhsWear = 1.0f;
    s.vhsGenerations = 2;
    s.vhsTracking = 0.3f;
    s.vhsHeadClog = 0.3f;
    s.vhsDisplay = PostProcessSettings::VhsDisplay::LineTBC;
    const VhsDrift d = VhsCompare("vhs ntsc ep 1.0, clog, 2 generations, tbc", s);
    // Block means within 2 % of full scale; noise level within 10 %.
    EXPECT_LE(d.blockMean, 0.02);
    EXPECT_NEAR(d.noiseRatio, 1.0, 0.1);
}

// The preview display transform (Renderer/DisplayPass, Composite/PreviewDisplay.hlsl) against
// the closed form of the full render's normal view without bloom (Composite/Tonemap.hlsl):
// y = x e / (x e + 1), e = 2^EV, on the half-float input as stored. The only error is the
// half-float store: the hardware conversion may truncate (the reason the post chain rounds
// by hand, Post/PostGpu.hlsli RoundHalf), so up to one half ulp below 1.0, 2^-11; a float
// exp2 a few ulp off adds ~1e-7. The pass does not round by hand: 2^-11 is an eighth of
// an 8-bit display step. Bound: 2^-11 plus that float slack.
TEST(GpuPost, PreviewDisplayIsExposedReinhard)
{
    REQUIRE_GPU_POST();
    const int w = 320, h = 180;
    const std::vector<Half4> in = Scene(w, h);
    constexpr float kTol = 1.0f / 2048.0f + 1e-6f;
    struct Case { float ev; int aw, ah; };
    for (const Case c : {Case{0.0f, 0, 0}, Case{-1.5f, 0, 0}, Case{2.5f, 0, 0}, Case{-4.0f, 203, 97}})
    {
        const std::vector<Half4> gpu = GpuPostHarness::Get().RunPreviewDisplay({.exposureEV = c.ev}, w, h, in, c.aw, c.ah);
        ASSERT_EQ(gpu.size(), in.size());
        const int aw = c.aw > 0 ? c.aw : w, ah = c.ah > 0 ? c.ah : h;
        const float e = std::exp2(c.ev);
        float worst = 0.0f;
        for (int y = 0; y < ah; ++y)
            for (int x = 0; x < aw; ++x)
            {
                const size_t i = static_cast<size_t>(y) * w + x;
                for (int ch = 0; ch < 3; ++ch)
                {
                    const float v   = geo::HalfBitsToFloat((&in[i].x)[ch]) * e;
                    const float ref = v / (v + 1.0f);
                    const float got = geo::HalfBitsToFloat((&gpu[i].x)[ch]);
                    worst = std::max(worst, std::isfinite(got) ? std::fabs(got - ref) : 1e9f);
                }
                ASSERT_EQ(geo::HalfBitsToFloat(gpu[i].w), 1.0f);
            }
        fmt::print("  [preview display EV {:+.1f}, {}x{}] max {:.3g}\n", c.ev, aw, ah, worst);
        EXPECT_LE(worst, kTol);
    }
}

TEST(GpuPost, PreviewDisplayContainsInvalidRadiance)
{
    REQUIRE_GPU_POST();
    // Exact binary16 +Inf, NaN, -Inf and opaque alpha.
    const std::vector<Half4> in(64, Half4{0x7c00, 0x7e00, 0xfc00, 0x3c00});
    const auto out = GpuPostHarness::Get().RunPreviewDisplay({.exposureEV = 0.0f}, 8, 8, in);
    ASSERT_EQ(out.size(), in.size());
    for (const auto& pixel : out)
    {
        // One half ulp below white allows truncation on the storage image write.
        ASSERT_NEAR(geo::HalfBitsToFloat(pixel.x), 65504.0f / 65505.0f, 1.0f / 2048.0f);
        ASSERT_EQ(geo::HalfBitsToFloat(pixel.y), 0.0f);
        ASSERT_EQ(geo::HalfBitsToFloat(pixel.z), 0.0f);
    }
}

// ---- Output dither (Composite/PreviewDisplay.hlsl, Post/PostDither.hlsli) ----
// The pass writes the linear value of the 8-bit sRGB code it chose; the sRGB target (the
// swapchain, a VR submit image) re-encodes it. Here the codes are recovered on the CPU in
// double precision.

namespace {

double SrgbEncodeD(double l) { return l <= 0.0031308 ? 12.92 * l : 1.055 * std::pow(l, 1.0 / 2.4) - 0.055; }
double SrgbDecodeD(double e) { return e <= 0.04045 ? e / 12.92 : std::pow((e + 0.055) / 1.055, 2.4); }

// How far from an integer code a stored value may land: the pass stores the decoded code
// as a half, and the hardware conversion may truncate (one half ulp, 2^-10 relative, below).
// The worst case over the 256 codes of that relative error, plus 1e-3 for float pow.
double OnCodeTolerance()
{
    double worst = 0.0;
    for (int k = 1; k < 256; ++k)
        worst = std::max(worst, std::fabs(255.0 * SrgbEncodeD(SrgbDecodeD(k / 255.0) * (1.0 - 1.0 / 1024.0)) - k));
    return worst + 1e-3;
}

// The test picture, display-referred linear: rows 0-31 a dark gradient of sRGB codes 2 to
// 12 over 1024 px (runs of ~100 px per code without dither), rows 32-63 four flat bands
// between codes. target[] holds each sample's exact code position, 255 x sRGB(stored half).
struct DitherScene
{
    static constexpr int kW = 1024, kH = 64;
    static constexpr std::array<double, 4> kFlat = {6.25, 6.4, 6.75, 7.1};
    std::vector<Half4>  img;
    std::vector<double> target;   // per sample (pixel x 3 channels)
};

DitherScene MakeDitherScene()
{
    DitherScene d;
    d.img.resize(static_cast<size_t>(DitherScene::kW) * DitherScene::kH);
    d.target.resize(d.img.size() * 3);
    for (int y = 0; y < DitherScene::kH; ++y)
        for (int x = 0; x < DitherScene::kW; ++x)
        {
            const double code = y < 32 ? 2.0 + 10.0 * x / (DitherScene::kW - 1) : DitherScene::kFlat[(y - 32) / 8];
            const float  lin  = static_cast<float>(SrgbDecodeD(code / 255.0));
            const size_t i    = static_cast<size_t>(y) * DitherScene::kW + x;
            d.img[i] = geo::ToHalf4(Vec3(lin, lin * 1.02f, lin * 0.97f), 1.0f);
            for (int c = 0; c < 3; ++c)
                d.target[i * 3 + c] = 255.0 * SrgbEncodeD(geo::HalfBitsToFloat((&d.img[i].x)[c]));
        }
    return d;
}

// The codes an 8-bit sRGB target stores for `out`; false (and a failure) if a value is off a code.
std::vector<int> CodesOf(const std::vector<Half4>& out, double tol, bool requireOnCode)
{
    std::vector<int> codes(out.size() * 3);
    double worst = 0.0;
    for (size_t i = 0; i < out.size(); ++i)
        for (int c = 0; c < 3; ++c)
        {
            const double e = 255.0 * SrgbEncodeD(std::clamp(static_cast<double>(geo::HalfBitsToFloat((&out[i].x)[c])), 0.0, 1.0));
            codes[i * 3 + c] = static_cast<int>(std::lround(e));
            worst = std::max(worst, std::fabs(e - std::round(e)));
        }
    if (requireOnCode)
        EXPECT_LE(worst, tol) << "a dithered value is not the linear value of an 8-bit code";
    return codes;
}

// Runs of one code along the gradient rows (channel 0): the longest and the mean length.
// Banding is long runs. With TPDF dither of 1 LSB two neighbours (independent noise) get the
// same code with probability at most 9/16 + 2/64 = 0.59375 (exactly on a code: P(k) = 3/4,
// P(k +- 1) = 1/8), so the mean run is at most 1 / (1 - 0.59375) = 2.46 px; plain rounding
// of this gradient gives ~100 px.
constexpr double kDitherMaxMeanRun = 1.0 / (1.0 - 0.59375);

struct Runs { int longest = 0; double mean = 0.0; };

Runs RunsOf(const std::vector<int>& codes)
{
    Runs r;
    int count = 0;
    for (int y = 0; y < 32; ++y)
    {
        int run = 1;
        for (int x = 1; x < DitherScene::kW; ++x)
        {
            const size_t i = static_cast<size_t>(y) * DitherScene::kW + x;
            run = codes[i * 3] == codes[(i - 1) * 3] ? run + 1 : 1;
            r.longest = std::max(r.longest, run);
            count += run == 1;
        }
        ++count;
    }
    r.mean = 32.0 * DitherScene::kW / count;
    return r;
}

DisplayParams Copy(float strength, uint32_t seed)
{
    return {.transform = DisplayTransform::Passthrough, .ditherStrength = strength, .ditherSeed = seed};
}

} // namespace

// ditherStrength 0 is today's display path bit for bit: the copy transform returns its
// input unchanged (HDR values above 1 and alpha included), which is what the blit took
// before the pass existed; the Reinhard transform's strength-0 output is checked against its
// closed form by PreviewDisplayIsExposedReinhard (default params: dither off).
TEST(GpuPost, DitherOffIsBitIdentical)
{
    REQUIRE_GPU_POST();
    const int w = 320, h = 180;
    const std::vector<Half4> in = Scene(w, h);
    const std::vector<Half4> out = GpuPostHarness::Get().RunPreviewDisplay(Copy(0.0f, 5u), w, h, in);
    ASSERT_EQ(out.size(), in.size());
    EXPECT_EQ(std::memcmp(out.data(), in.data(), in.size() * sizeof(Half4)), 0);
    const std::vector<Half4> rh = GpuPostHarness::Get().RunPreviewDisplay({.exposureEV = 0.5f, .ditherSeed = 9u}, w, h, in);
    const std::vector<Half4> rh2 = GpuPostHarness::Get().RunPreviewDisplay({.exposureEV = 0.5f, .ditherSeed = 1u}, w, h, in);
    EXPECT_EQ(std::memcmp(rh.data(), rh2.data(), rh.size() * sizeof(Half4)), 0) << "the seed matters with the dither off";
}

// TPDF dither of 1 LSB: every sample lands on a code within 1.5 LSB of its exact position
// (noise below 1 plus the half-LSB rounding); the error is unbiased with standard deviation
// 0.5 LSB (1/6 from the noise plus 1/12 from the rounding, independent of the signal), so a
// mean over N samples is within 4 x 0.5 / sqrt(N) of 0, on the gradient and on each flat
// band (where plain rounding is off by the band's fraction, up to 0.4 LSB). The gradient's
// steps break up (RunsOf).
TEST(GpuPost, DitherIsUnbiasedAndBreaksBanding)
{
    REQUIRE_GPU_POST();
    const DitherScene d = MakeDitherScene();
    const int w = DitherScene::kW, h = DitherScene::kH;
    const double tolOn = OnCodeTolerance();
    const std::vector<Half4> out = GpuPostHarness::Get().RunPreviewDisplay(Copy(1.0f, 7u), w, h, d.img);
    ASSERT_EQ(out.size(), d.img.size());
    const std::vector<int> q = CodesOf(out, tolOn, true);
    const std::vector<int> plain = CodesOf(d.img, tolOn, false);   // what the hardware blit rounds to

    double worst = 0.0;
    double sum[5] = {}, plainSum[5] = {};
    size_t n[5] = {};
    for (size_t s = 0; s < q.size(); ++s)
    {
        const int y = static_cast<int>(s / 3 / w);
        const int g = y < 32 ? 0 : 1 + (y - 32) / 8;
        const double err = q[s] - d.target[s];
        worst = std::max(worst, std::fabs(err));
        sum[g] += err;
        plainSum[g] += plain[s] - d.target[s];
        ++n[g];
    }
    EXPECT_LE(worst, 1.5 + 1e-3);
    for (int g = 0; g < 5; ++g)
    {
        const double mean = sum[g] / n[g], tol = 4.0 * 0.5 / std::sqrt(static_cast<double>(n[g]));
        fmt::print("  [dither] {} mean error {:+.4f} LSB (bound {:.4f}), without dither {:+.4f}\n",
                    g == 0 ? "gradient  " : "flat band ", mean, tol, plainSum[g] / n[g]);
        EXPECT_LE(std::fabs(mean), tol);
    }
    const Runs rd = RunsOf(q), rp = RunsOf(plain);
    fmt::print("  [dither] runs of one code along the gradient: mean {:.2f} px, longest {} px dithered; mean {:.1f} px, "
                "longest {} px plain; max error {:.3f} LSB\n", rd.mean, rd.longest, rp.mean, rp.longest, worst);
    EXPECT_GE(rp.mean, 80.0);
    EXPECT_LE(rd.mean, kDitherMaxMeanRun);
}

// The noise is a function of (pixel, channel, seed) only: the same seed gives the same bits
// (a held picture does not crawl), another seed another pattern. Also through the Reinhard
// transform, whose input is linear HDR.
TEST(GpuPost, DitherIsDeterministicPerSeed)
{
    REQUIRE_GPU_POST();
    const DitherScene d = MakeDitherScene();
    const int w = DitherScene::kW, h = DitherScene::kH;
    auto& gpu = GpuPostHarness::Get();
    const std::vector<Half4> a = gpu.RunPreviewDisplay(Copy(1.0f, 11u), w, h, d.img);
    const std::vector<Half4> b = gpu.RunPreviewDisplay(Copy(1.0f, 11u), w, h, d.img);
    const std::vector<Half4> c = gpu.RunPreviewDisplay(Copy(1.0f, 12u), w, h, d.img);
    ASSERT_EQ(a.size(), d.img.size());
    EXPECT_EQ(std::memcmp(a.data(), b.data(), a.size() * sizeof(Half4)), 0);
    size_t differ = 0;
    for (size_t i = 0; i < a.size(); ++i)
        differ += std::memcmp(&a[i], &c[i], sizeof(Half4)) != 0;
    EXPECT_GT(differ, a.size() / 4) << "a new seed must give a new pattern";

    const std::vector<Half4> scene = Scene(320, 180);
    const DisplayParams rh{.exposureEV = -1.0f, .ditherStrength = 1.0f, .ditherSeed = 3u};
    const std::vector<Half4> r1 = gpu.RunPreviewDisplay(rh, 320, 180, scene);
    const std::vector<Half4> r2 = gpu.RunPreviewDisplay(rh, 320, 180, scene);
    EXPECT_EQ(std::memcmp(r1.data(), r2.data(), r1.size() * sizeof(Half4)), 0);
    CodesOf(r1, OnCodeTolerance(), true);
}

// The CPU twin (PostProcessCore/OutputDither.h, the same Post/PostDither.hlsli source; the
// PNG writer) chooses the same codes. The noise is exact integer arithmetic on both sides;
// only the sRGB encode (pow) differs in the last float bits, which can flip a rounding only
// where the value before rounding lies within a hair of a half-code boundary. Every
// mismatch must be such a case (1e-3 LSB from the boundary, far above float pow error).
TEST(GpuPost, DitherMatchesTheCpuTwin)
{
    REQUIRE_GPU_POST();
    const DitherScene d = MakeDitherScene();
    const int w = DitherScene::kW, h = DitherScene::kH;
    constexpr uint32_t kSeed = 21u;
    const std::vector<Half4> out = GpuPostHarness::Get().RunPreviewDisplay(Copy(1.0f, kSeed), w, h, d.img);
    ASSERT_EQ(out.size(), d.img.size());
    const std::vector<int> gpu = CodesOf(out, OnCodeTolerance(), true);
    size_t mismatches = 0;
    for (size_t i = 0; i < d.img.size(); ++i)
        for (uint32_t c = 0; c < 3; ++c)
        {
            const auto x = static_cast<uint32_t>(i % w), y = static_cast<uint32_t>(i / w);
            const float v     = geo::HalfBitsToFloat((&d.img[i].x)[c]);
            const float noise = post::DitherTpdf(x, y, c, kSeed);
            const int   cpu   = static_cast<int>(std::lround(255.0f * post::DitherQuantize(post::DitherSrgbEncode(v), 255.0f, 1.0f, noise)));
            if (cpu == gpu[i * 3 + c])
                continue;
            ++mismatches;
            const double pre = 255.0 * post::DitherSrgbEncode(v) + noise + 0.5;
            EXPECT_LT(std::fabs(pre - std::round(pre)), 1e-3) << "pixel " << x << "," << y << " channel " << c;
            EXPECT_EQ(std::abs(cpu - gpu[i * 3 + c]), 1);
        }
    fmt::print("  [dither] CPU twin vs GPU: {} of {} codes differ (all at a rounding boundary)\n",
                mismatches, gpu.size());
}

TEST(GpuPost, PerfAt720p)
{
    REQUIRE_GPU_POST();
    const int w = 1280, h = 720;
    const std::vector<Half4> in = Scene(w, h);
    struct Case { const char* name; PostProcessSettings s; };
    std::vector<Case> cases;
    { PostProcessSettings s = Base(); s.bloomMode = PostProcessSettings::BloomMode::Pyramid; cases.push_back({"pyramid bloom", s}); }
    { PostProcessSettings s = Base(); cases.push_back({"lens bloom (default)", s}); }
    { PostProcessSettings s = Base(); s.flareEnable = true; s.ghostSource = PostProcessSettings::GhostSource::Points;
      s.flareLightCount = 2; s.flareLightUV[0] = Vec2(0.2f, 0.25f); s.flareLightColor[0] = Vec3(400.0f);
      s.flareLightUV[1] = Vec2(0.7f, 0.75f); s.flareLightColor[1] = Vec3(300.0f);
      cases.push_back({"lens bloom + flare", s}); }
    { PostProcessSettings s = Base(); s.glitchStyle = PostProcessSettings::GlitchStyle::Camera;
      s.stressRadiation = 0.6f; s.stressTidalCA = 0.5f; s.stressThermal = 0.5f; cases.push_back({"camera style", s}); }
    { PostProcessSettings s = Base(); s.vhsEnable = true; s.vhsWear = 0.3f; cases.push_back({"vhs (1 generation)", s}); }
    for (const Case& c : cases)
    {
        double ms = 0.0, best = 1e9;
        GpuPostHarness::Get().Run(c.s, w, h, in, &ms);   // warm-up (kernel spectrum, PSF)
        for (int i = 0; i < 5; ++i)
        {
            GpuPostHarness::Get().Run(c.s, w, h, in, &ms);
            best = std::min(best, ms);
        }
        // CPU: the second frame of one backend (the kernel spectra and the lens model are
        // built on the first and cached, as in a sequence).
        CpuPostProcessBackend b;
        b.Init(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
        std::memcpy(b.InputBuffer(), in.data(), in.size() * sizeof(Half4));
        b.Grade(c.s);
        const auto t0 = std::chrono::steady_clock::now();
        b.Grade(c.s);
        const double cpuMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        fmt::print("  [perf 1280x720] {:<22} GPU {:.2f} ms   CPU {:.1f} ms\n", c.name, best, cpuMs);
        EXPECT_LT(best, 1000.0);
    }
}
