// Tests for the shared PostProcessCore math + the CPU post-process backend.
// The GPU post chain runs the identical per-pixel functions (Shaders/Post/PostShared.hlsli);
// its precision drift against this CPU path is tested in TestGpuPost.cpp.

#include "PostProcessBackend/CpuPostProcessBackend.h"
#include "PostProcessCore/LensFlareModel.h"
#include "PostProcessCore/LensCrack.h"
#include "PostProcessCore/PostKernels.h"
#include "PostProcessCore/PostSettingsJson.h"

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

using namespace bhr;
using namespace bhr::post;

TEST(PostProcessCore, HalfRoundTrip)
{
    const float vals[] = {0.0f, 1.0f, 0.5f, 2.5f, 100.0f, 0.001f, -3.25f, 65504.0f};
    for (float v : vals)
    {
        float back = HalfBitsToFloat(geo::FloatToHalfBits(v));
        EXPECT_NEAR(back, v, std::fabs(v) * 0.001f + 1e-4f) << "v=" << v;
    }
}

TEST(PostProcessCore, TonemapOperatorsInRangeAndIncreasing)
{
    for (int op = 0; op <= 3; ++op)
    {
        Vec3 lo = ApplyTonemap(Vec3(0.1f), (TonemapOperator)op);
        Vec3 hi = ApplyTonemap(Vec3(4.0f), (TonemapOperator)op);
        EXPECT_GE(hi.x + 1e-3f, lo.x) << "op=" << op;
        // ACES/AgX/Reinhard are bounded to [0,1]; None is unbounded (skip range).
        if (op != (int)TonemapOperator::None)
        {
            EXPECT_LE(hi.x, 1.001f);
            EXPECT_GE(lo.x, -1e-3f);
        }
    }
}

TEST(PostProcessCore, BloomMipDims)
{
    EXPECT_EQ(BloomMipDim(1920, 0), 960u);
    EXPECT_EQ(BloomMipDim(1920, 1), 480u);
    EXPECT_EQ(BloomMipDim(1, 0), 1u);     // never collapses below 1
    EXPECT_EQ(BloomMipDim(1080, 4), 34u); // ceil-halving five times (levels 0..4)
}

TEST(PostProcessCore, FilmGrainDeterministicAndBounded)
{
    PostProcessSettings s;
    s.grainStrength = 0.2f;
    Vec3 a = FilmGrainPixel(Vec3(0.5f), 7, 11, MakePostParams(s));
    Vec3 b = FilmGrainPixel(Vec3(0.5f), 7, 11, MakePostParams(s));
    EXPECT_EQ(a, b);
    EXPECT_GE(a.x, 0.0f);
    EXPECT_LE(a.x, 1.0f);
}

class CpuPostProcessTest : public ::testing::Test
{
protected:
    static constexpr uint32_t W = 64, H = 48;
    CpuPostProcessBackend be;

    void SetUp() override
    {
        ASSERT_TRUE(be.Init(W, H));
        Half4* in = be.InputBuffer();
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x)
            {
                float dx = (float)x - W * 0.5f, dy = (float)y - H * 0.5f;
                float v = (dx * dx + dy * dy) < 9.0f ? 8.0f : 0.05f;
                StoreHalf4(in, x, y, W, Vec3(v, v * 0.9f, v * 0.7f), 1.0f);
            }
    }
};

TEST_F(CpuPostProcessTest, CompositeIsDisplayReferred)
{
    PostProcessSettings s;
    s.bloomEnable = true;
    s.bloomIntensity = 0.2f;
    be.Grade(s);

    Half4* out = be.OutputBuffer();
    float maxv = 0.0f;
    for (uint32_t i = 0; i < W * H; ++i)
    {
        Vec4 c = LoadHalf4(out, i % W, i / W, W);
        EXPECT_GE(c.x, -1e-3f);
        EXPECT_LE(c.x, 1.001f);
        maxv = std::fmax(maxv, c.x);
    }
    EXPECT_GT(maxv, 0.5f) << "bright core should survive the tone map";
}

TEST_F(CpuPostProcessTest, BloomBleedsEnergyOutward)
{
    PostProcessSettings s;
    s.bloomEnable = true;
    s.bloomIntensity = 0.3f;
    be.Grade(s);

    Half4* out = be.OutputBuffer();
    Vec4 nearCore  = LoadHalf4(out, W / 2 + 5, H / 2, W);
    Vec4 farCorner = LoadHalf4(out, 1, 1, W);
    EXPECT_GT(nearCore.x, farCorner.x);
}

// Lens-PSF bloom: one bright texel in a black frame. Checks the energy the glare
// halo moves (bloomIntensity of the source) and that the FFT convolution is linear,
// not circular: a source in one corner must not light the opposite corner.
namespace {
struct LensBloomRun
{
    static constexpr uint32_t W = 256, H = 192;
    CpuPostProcessBackend be;
    double glow(uint32_t sx, uint32_t sy, const PostProcessSettings& s, std::vector<float>& out)
    {
        be.Init(W, H);
        Half4* in = be.InputBuffer();
        for (uint32_t i = 0; i < W * H; ++i) StoreHalf4(in, i % W, i / W, W, Vec3(0.0f), 1.0f);
        for (uint32_t j = 0; j < 2; ++j)            // a 2x2 block = one half-res texel
            for (uint32_t i = 0; i < 2; ++i) StoreHalf4(in, sx + i, sy + j, W, Vec3(100.0f), 1.0f);
        be.Grade(s);
        out.assign(W * H, 0.0f);
        double sum = 0.0;
        for (uint32_t i = 0; i < W * H; ++i)
        {
            const uint32_t x = i % W, y = i / W;
            const bool src = x >= sx && x < sx + 2 && y >= sy && y < sy + 2;
            out[i] = LoadHalf4(be.OutputBuffer(), x, y, W).y;
            if (!src) sum += out[i];
        }
        return sum;
    }
};

PostProcessSettings LinearLensBloom()
{
    PostProcessSettings s;
    s.tonemap = TonemapOperator::None;
    s.gamma = 0.0f;
    s.bloomEnable = true;
    s.bloomMode = PostProcessSettings::BloomMode::Lens;
    return s;
}
} // namespace

TEST(LensBloom, HaloMovesBloomIntensityOfTheSource)
{
    PostProcessSettings s = LinearLensBloom();
    s.diffractionEnable = false;
    s.bloomIntensity = 0.1f;
    s.bloomHaloRadius = 0.01f;
    LensBloomRun run;
    std::vector<float> img;
    const double glow = run.glow(128, 96, s, img);
    const double source = 4.0 * 100.0;
    // Some of the halo falls outside the frame and the 2x2 source keeps its own
    // share, so a little under 10% of the source.
    EXPECT_GT(glow, 0.80 * 0.1 * source);
    EXPECT_LT(glow, 1.02 * 0.1 * source);
}

TEST(LensBloom, ConvolutionDoesNotWrapAround)
{
    PostProcessSettings s = LinearLensBloom();          // halo + diffraction
    LensBloomRun run;
    std::vector<float> img;
    run.glow(2, 2, s, img);
    const float nearSrc  = img[6 * LensBloomRun::W + 6];
    const float farCorner = img[(LensBloomRun::H - 3) * LensBloomRun::W + (LensBloomRun::W - 3)];
    EXPECT_GT(nearSrc, 0.0f);
    EXPECT_LT(farCorner, nearSrc * 1e-4f);
}

// Whole-image ghosts: a bright block top-left of centre must throw ghosts on the
// far side of the centre (the flipped ones), and nothing comes from the point list.
TEST(ImageGhosts, BrightBlockThrowsMirroredGhosts)
{
    PostProcessSettings s = LinearLensBloom();
    s.bloomEnable = false;
    s.flareEnable = true;
    s.flareIntensity = 1.0f;
    s.ghostSource = PostProcessSettings::GhostSource::Image;
    LensBloomRun run;
    std::vector<float> img;
    const uint32_t sx = 72, sy = 56;                    // 56 px left, 40 px above centre (128, 96)
    run.be.Init(LensBloomRun::W, LensBloomRun::H);
    Half4* in = run.be.InputBuffer();
    for (uint32_t i = 0; i < LensBloomRun::W * LensBloomRun::H; ++i)
        StoreHalf4(in, i % LensBloomRun::W, i / LensBloomRun::W, LensBloomRun::W, Vec3(0.0f), 1.0f);
    for (uint32_t j = 0; j < 8; ++j)
        for (uint32_t i = 0; i < 8; ++i) StoreHalf4(in, sx + i, sy + j, LensBloomRun::W, Vec3(1000.0f), 1.0f);
    run.be.Grade(s);

    double farSide = 0.0, total = 0.0;
    bool finite = true;
    for (uint32_t y = 0; y < LensBloomRun::H; ++y)
        for (uint32_t x = 0; x < LensBloomRun::W; ++x)
        {
            if (x >= sx && x < sx + 8 && y >= sy && y < sy + 8) continue;
            const Vec4 c = LoadHalf4(run.be.OutputBuffer(), x, y, LensBloomRun::W);
            finite = finite && std::isfinite(c.x + c.y + c.z);
            total += c.y;
            if (x > 140 && y > 104) farSide += c.y;     // past the centre, opposite the source
        }
    EXPECT_TRUE(finite);
    EXPECT_GT(total, 0.0);
    EXPECT_GT(farSide, 0.05 * total) << "the flipped ghosts land opposite the source";

    // The point-light ghosts are off in this mode: no source pixels, no ghosts.
    for (uint32_t i = 0; i < LensBloomRun::W * LensBloomRun::H; ++i)
        StoreHalf4(in, i % LensBloomRun::W, i / LensBloomRun::W, LensBloomRun::W, Vec3(0.0f), 1.0f);
    s.flareLightCount = 1;
    s.flareLightUV[0] = Vec2(0.3f, 0.3f);
    s.flareLightColor[0] = Vec3(1000.0f);
    s.diffractionEnable = false;
    run.be.Grade(s);
    float maxv = 0.0f;
    for (uint32_t i = 0; i < LensBloomRun::W * LensBloomRun::H; ++i)
        maxv = std::max(maxv, LoadHalf4(run.be.OutputBuffer(), i % LensBloomRun::W, i / LensBloomRun::W, LensBloomRun::W).y);
    EXPECT_LT(maxv, 1e-4f);
}

// Lens dirt is opt-in: amounts alone change nothing; enabling dust moves energy out
// of the pattern's near field into a wide haze (more light far from the centre).
TEST(LensDirt, OptInAndScattersOutward)
{
    PostProcessSettings off;
    off.lensDust = 2.0f;                 // amount set, toggle off
    off.lensSmudge = 2.0f;
    PostProcessSettings plain;
    EXPECT_EQ(LensFlareModelHash(off), LensFlareModelHash(plain));

    auto farEnergy = [](const LensFlareModel& m) {
        double e = 0.0;
        const int n = m.psfDim;
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
            {
                const float dx = x + 0.5f - n * 0.5f, dy = y + 0.5f - n * 0.5f;
                if (dx * dx + dy * dy > 0.25f * n * n * 0.25f)        // beyond half the radius
                    e += HalfBitsToFloat(m.psf[static_cast<size_t>(y) * n + x].y);
            }
        return e;
    };
    LensFlareModel a, b;
    BuildLensFlareModel(plain, a);
    PostProcessSettings dusty = plain;
    dusty.lensDustEnable = true;
    dusty.lensDust = 2.0f;
    BuildLensFlareModel(dusty, b);
    EXPECT_NE(a.hash, b.hash);
    EXPECT_GT(farEnergy(b), farEnergy(a) * 1.2);
    for (const Half4& h : b.psf) ASSERT_TRUE(std::isfinite(HalfBitsToFloat(h.y)));
}

TEST_F(CpuPostProcessTest, FlarePathProducesNoNaN)
{
    PostProcessSettings s;
    s.flareEnable = true;
    s.flareIntensity = 0.4f;
    be.Grade(s);

    Half4* out = be.OutputBuffer();
    for (uint32_t i = 0; i < W * H; ++i)
    {
        Vec4 c = LoadHalf4(out, i % W, i / W, W);
        EXPECT_FALSE(std::isnan(c.x) || std::isnan(c.y) || std::isnan(c.z));
    }
}

TEST(LensFlareModel, PsfNormalizedAndGhostsBuilt)
{
    PostProcessSettings s;
    s.flareEnable        = true;
    s.diffractionEnable  = true;
    s.ghostsEnable       = true;
    s.apertureBlades     = 6;

    LensFlareModel m;
    BuildLensFlareModel(s, m);

    EXPECT_EQ(m.psfDim, kFlarePsfDim);
    ASSERT_EQ(m.psf.size(), (size_t)kFlarePsfDim * kFlarePsfDim);

    // PSF is finite and ENERGY-normalized (not peak-normalized): it stores the
    // fraction of source flux scattered into each texel, times kFlarePsfStoreScale.
    // The wings must hold a real but minor share of the light (the in-focus core is
    // removed - the frame already contains the source), so 0 < sum < 1.
    double sumG = 0.0;
    float  peakG = 0.0f;
    for (const Half4& h : m.psf)
    {
        Vec4 c = LoadHalf4(&h, 0, 0, 1);
        ASSERT_FALSE(std::isnan(c.x) || std::isnan(c.y) || std::isnan(c.z));
        ASSERT_GE(c.y, 0.0f);
        sumG += c.y;
        peakG = std::max(peakG, c.y);
    }
    const double wingFraction = sumG / kFlarePsfStoreScale;
    EXPECT_GT(wingFraction, 1e-4);
    EXPECT_LT(wingFraction, 1.0);

    // Core removed, and windowed to zero before the square boundary (no box edge).
    const int n = kFlarePsfDim;
    EXPECT_LT(LoadHalf4(m.psf.data(), n / 2, n / 2, n).y, 0.25f * peakG);   // peak is the ring outside the core
    EXPECT_EQ(LoadHalf4(m.psf.data(), 0, n / 2, n).y, 0.0f);
    EXPECT_EQ(LoadHalf4(m.psf.data(), 0, 0, n).y, 0.0f);

    // Ghosts exist, each with a sane radius and a normalized intensity/tint.
    EXPECT_FALSE(m.ghosts.empty());
    EXPECT_LE((int)m.ghosts.size(), kMaxFlareGhosts);
    for (const FlareGhost& g : m.ghosts)
    {
        EXPECT_GT(g.radius, 0.0f);
        EXPECT_LE(g.radius, 0.5f);
        EXPECT_GE(g.intensity, 0.0f);
        EXPECT_LE(g.intensity, 1.0f);
    }

    // The hash is stable and changes with the aperture.
    EXPECT_EQ(LensFlareModelHash(s), m.hash);
    PostProcessSettings s2 = s; s2.apertureBlades = 8;
    EXPECT_NE(LensFlareModelHash(s2), m.hash);
}

TEST_F(CpuPostProcessTest, EmittersComeOnlyFromExplicitLightsByDefault)
{
    // The fixture's bright central disk is an EXTENDED source: by default it
    // must not spawn an emitter; only the explicit point light does.
    PostProcessSettings s;
    s.sourceThreshold    = 1.0f;
    s.flareLightCount    = 1;
    s.flareLightUV[0]    = Vec2(0.1f, 0.1f);
    s.flareLightColor[0] = Vec3(5.0f);

    FlareEmitter em[kMaxFlareEmitters];
    int n = ExtractFlareEmitters(be.InputBuffer(), (int)W, (int)H, s, em, kMaxFlareEmitters);
    ASSERT_EQ(n, 1);
    EXPECT_NEAR(em[0].uv.x, 0.1f, 1e-6f);
    EXPECT_NEAR(em[0].uv.y, 0.1f, 1e-6f);

    // Even with auto sources ON, the extended disk is rejected (not unresolved).
    s.autoSourcesEnable = true;
    n = ExtractFlareEmitters(be.InputBuffer(), (int)W, (int)H, s, em, kMaxFlareEmitters);
    EXPECT_EQ(n, 1);
}

TEST(LensFlareEmitters, AutoAcceptsPointsRejectsLines)
{
    constexpr int W = 96, H = 64;
    std::vector<Half4> img(W * H);
    for (int i = 0; i < W * H; ++i) img[i] = geo::ToHalf4(Vec3(0.05f), 1.0f);
    // A single-pixel star with a faint 1-px spill (unresolved).
    StoreHalf4(img.data(), 20, 20, W, Vec3(30.0f), 1.0f);
    StoreHalf4(img.data(), 21, 20, W, Vec3(3.0f), 1.0f);
    StoreHalf4(img.data(), 20, 21, W, Vec3(3.0f), 1.0f);
    // A thin bright line (like a disk fold line), with a brighter knot on it.
    for (int x = 40; x < 90; ++x) StoreHalf4(img.data(), x, 40, W, Vec3(20.0f), 1.0f);
    StoreHalf4(img.data(), 65, 40, W, Vec3(40.0f), 1.0f);
    // A diagonal line.
    for (int k = 0; k < 20; ++k) StoreHalf4(img.data(), 10 + k, 35 + k, W, Vec3(25.0f), 1.0f);

    PostProcessSettings s;
    s.sourceThreshold   = 2.0f;
    s.autoSourcesEnable = true;
    FlareEmitter em[kMaxFlareEmitters];
    int n = ExtractFlareEmitters(img.data(), W, H, s, em, kMaxFlareEmitters);
    ASSERT_EQ(n, 1) << "only the unresolved star may become an emitter";
    EXPECT_NEAR(em[0].uv.x, 20.5f / W, 1e-4f);
    EXPECT_NEAR(em[0].uv.y, 20.5f / H, 1e-4f);
    EXPECT_GT(em[0].lum, 0.0f);
    EXPECT_EQ(em[0].radius, 0.0f);

    // Off by default.
    s.autoSourcesEnable = false;
    EXPECT_EQ(ExtractFlareEmitters(img.data(), W, H, s, em, kMaxFlareEmitters), 0);
}

TEST_F(CpuPostProcessTest, ExplicitLightAddsOffCenterFlareEnergy)
{
    // Baseline: flare on, but only the central texture source.
    PostProcessSettings base;
    base.tonemap      = TonemapOperator::None;   // keep energy comparison linear
    base.flareEnable  = true;
    base.flareIntensity = 1.0f;
    base.maxAutoSources = 0;                      // isolate the explicit-light effect
    base.ghostStrength  = 1.0f;
    // The point-light path: starburst and ghosts from the emitter list. (With the
    // lens bloom and image ghosts, the defaults, both come from the image instead.)
    base.bloomMode   = PostProcessSettings::BloomMode::Pyramid;
    base.ghostSource = PostProcessSettings::GhostSource::Points;
    be.Grade(base);
    Vec4 before = LoadHalf4(be.OutputBuffer(), 6, 6, W);

    // Add a bright explicit point light near the (6,6) corner region.
    PostProcessSettings lit = base;
    lit.flareLightCount    = 1;
    lit.flareLightUV[0]    = Vec2(6.5f / W, 6.5f / H);
    lit.flareLightColor[0] = Vec3(40.0f);
    be.Grade(lit);
    Vec4 after = LoadHalf4(be.OutputBuffer(), 6, 6, W);

    float lumB = before.x + before.y + before.z;
    float lumA = after.x  + after.y  + after.z;
    EXPECT_GT(lumA, lumB + 1e-3f) << "explicit point light should inject flare energy";
}

// --------------------------------------------------------------------------
// Camera stress & failure.
// --------------------------------------------------------------------------
class CameraStressTest : public ::testing::Test
{
protected:
    static constexpr uint32_t W = 160, H = 96;
    CpuPostProcessBackend be;
    std::vector<Half4> original;

    void SetUp() override
    {
        ASSERT_TRUE(be.Init(W, H));
        Half4* in = be.InputBuffer();
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x)
            {
                // Smooth gradient + a bright off-centre spot (gives CA something to split).
                float g  = 0.05f + 0.4f * x / W;
                float dx = (float)x - 120.0f, dy = (float)y - 30.0f;
                float v  = (dx * dx + dy * dy) < 16.0f ? 6.0f : g;
                StoreHalf4(in, x, y, W, Vec3(v, v * 0.95f, v * 0.9f), 1.0f);
            }
        original.assign(in, in + W * H);
    }

    std::vector<Half4> Run(PostProcessSettings s, bool stress)   // false: every stress input at its default
    {
        if (const PostProcessSettings d; !stress)
        {
            s.stressRadiation = d.stressRadiation; s.stressTidalCA = d.stressTidalCA; s.stressThermal = d.stressThermal;
            s.stressLink = d.stressLink; s.stressSeed = d.stressSeed; s.stressDose = d.stressDose;
            s.stressTidalPeak = d.stressTidalPeak; s.tidalAxisEnable = d.tidalAxisEnable; s.glitchStyle = d.glitchStyle;
        }
        std::copy(original.begin(), original.end(), be.InputBuffer());
        be.Grade(s);
        return std::vector<Half4>(be.OutputBuffer(), be.OutputBuffer() + W * H);
    }

    static bool Same(const std::vector<Half4>& a, const std::vector<Half4>& b)
    { return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(Half4)) == 0; }

    static int CountDiff(const std::vector<Half4>& a, const std::vector<Half4>& b)
    {
        int n = 0;
        for (size_t i = 0; i < a.size(); ++i)
            if (std::memcmp(&a[i], &b[i], sizeof(Half4)) != 0) ++n;
        return n;
    }
};

TEST_F(CameraStressTest, ZeroStrengthIsBitIdentical)
{
    PostProcessSettings s;
    s.grainEnable = true;
    s.flareEnable = true;
    s.flareLightCount = 1;  s.flareLightUV[0] = Vec2(0.75f, 0.3f);  s.flareLightColor[0] = Vec3(50.0f);
    s.stressSeed = 1234u;            // a seed alone must not change anything
    s.tidalAxisEnable = true;
    EXPECT_TRUE(Same(Run(s, false), Run(s, true)));
}

TEST_F(CameraStressTest, InputBufferNeverModified)
{
    PostProcessSettings s;
    s.stressRadiation = 1.0f;
    s.stressTidalCA   = 1.0f;
    s.stressThermal   = 1.0f;
    Run(s, true);
    EXPECT_EQ(std::memcmp(be.InputBuffer(), original.data(), W * H * sizeof(Half4)), 0);
}

TEST_F(CameraStressTest, DeterministicFromSeedAndFrame)
{
    PostProcessSettings s;
    s.stressRadiation = 0.8f;
    s.stressTidalCA   = 0.5f;
    s.stressThermal   = 0.8f;
    s.stressSeed      = 7u;
    std::vector<Half4> a = Run(s, true);
    std::vector<Half4> b = Run(s, true);
    EXPECT_TRUE(Same(a, b));

    PostProcessSettings s2 = s; s2.stressSeed = 8u;
    EXPECT_FALSE(Same(a, Run(s2, true)));
    PostProcessSettings s3 = s; s3.frameIndex = 1u;
    EXPECT_FALSE(Same(a, Run(s3, true)));
}

TEST_F(CameraStressTest, RadiationAddsBrightHits)
{
    PostProcessSettings s;
    s.tonemap     = TonemapOperator::None;
    s.gamma       = 0.0f;
    s.bloomEnable = false;   // count the hits themselves, not their glow
    s.glitchStyle = PostProcessSettings::GlitchStyle::Classic;   // hits only, no register upsets
    std::vector<Half4> ref = Run(s, false);
    s.stressRadiation = 1.0f;
    s.stressSeed      = 3u;
    std::vector<Half4> hit = Run(s, true);

    int brighter = 0, darker = 0;
    for (size_t i = 0; i < ref.size(); ++i)
    {
        float r = HalfBitsToFloat(ref[i].y), h = HalfBitsToFloat(hit[i].y);
        if (h > r + 0.5f) ++brighter;
        if (h < r - 1e-3f) ++darker;
    }
    EXPECT_GT(brighter, 3) << "strength 1 should leave visible hits";
    EXPECT_LT(brighter, (int)(W * H) / 5) << "hits are sparse, not a wash";
    EXPECT_EQ(darker, 0) << "hits only add energy";

    // Hit count scales with strength.
    s.stressRadiation = 0.2f;
    int lowCount = CountDiff(ref, Run(s, true));
    s.stressRadiation = 1.0f;
    int highCount = CountDiff(ref, hit);
    EXPECT_LT(lowCount, highCount);

    // Pure function sanity: zero strength yields exactly zero energy.
    PostProcessSettings z;
    EXPECT_EQ(RadiationHitsPixel(10, 10, (int)W, (int)H, MakePostParams(z)), Vec3(0.0f));
}

TEST_F(CameraStressTest, TidalCASplitsChannelsAroundCentre)
{
    PostProcessSettings s;
    s.stressTidalCA = 1.0f;
    // G is the reference channel: exactly unshifted.
    Vec2 g = TidalSamplePos(150, 10, (int)W, (int)H, 1, MakePostParams(s));
    EXPECT_EQ(g, Vec2(150.0f, 10.0f));
    // R samples closer to the centre (magnified image), B further out.
    Vec2 c(0.5f * (W - 1), 0.5f * (H - 1));
    Vec2 r = TidalSamplePos(150, 10, (int)W, (int)H, 0, MakePostParams(s));
    Vec2 b = TidalSamplePos(150, 10, (int)W, (int)H, 2, MakePostParams(s));
    float d0 = glm::length(Vec2(150.0f, 10.0f) - c);
    EXPECT_LT(glm::length(r - c), d0);
    EXPECT_GT(glm::length(b - c), d0);
    // Anisotropic axis along x: R is magnified along x, untouched on the axis line.
    s.tidalAxisEnable = true;
    s.tidalAxisAngle  = 0.0f;   // stretch along x
    Vec2 ra = TidalSamplePos(150, (int)c.y, (int)W, (int)H, 0, MakePostParams(s));
    EXPECT_LT(std::fabs(ra.x - c.x), 150.0f - c.x);   // along-axis: magnified
    EXPECT_NEAR(ra.y, c.y, 0.51f);

    // Through the backend: the frame changes, G channel matches the reference
    // (no bloom, so G samples exactly the same texels).
    PostProcessSettings base;
    base.bloomEnable = false;
    std::vector<Half4> ref = Run(base, false);
    PostProcessSettings ca = base; ca.stressTidalCA = 1.0f;
    std::vector<Half4> out = Run(ca, true);
    int gDiff = 0, rbDiff = 0;
    for (size_t i = 0; i < ref.size(); ++i)
    {
        if (ref[i].y != out[i].y) ++gDiff;
        if (ref[i].x != out[i].x || ref[i].z != out[i].z) ++rbDiff;
    }
    EXPECT_EQ(gDiff, 0);
    EXPECT_GT(rbDiff, 0);
}

TEST_F(CameraStressTest, ThermalKillsAndClampsPixels)
{
    PostProcessSettings s;
    std::vector<Half4> ref = Run(s, false);
    s.stressThermal = 1.5f;
    // Search a few seeds for a frame with a dropout: some pixel must go black
    // where it was not, and everything stays in [0,1].
    bool sawBlack = false;
    for (uint32_t seed = 0; seed < 16 && !sawBlack; ++seed)
    {
        s.stressSeed = seed;
        std::vector<Half4> out = Run(s, true);
        for (size_t i = 0; i < out.size(); ++i)
        {
            Vec4 c = LoadHalf4(out.data(), (int)i, 0, 0);
            ASSERT_GE(c.x, 0.0f); ASSERT_LE(c.x, 1.0f);
            Vec4 r = LoadHalf4(ref.data(), (int)i, 0, 0);
            if (c.x == 0.0f && c.y == 0.0f && c.z == 0.0f && r.y > 0.05f) sawBlack = true;
        }
    }
    EXPECT_TRUE(sawBlack);

    // Permanent defects use a fixed sensor seed: a dead pixel at strength t
    // stays dead at any higher strength (monotone), regardless of seed.
    PostProcessSettings lo; lo.stressThermal = 0.5f;
    PostProcessSettings hi; hi.stressThermal = 1.0f; hi.stressSeed = 99u;
    int checked = 0;
    for (int y = 0; y < 400 && checked < 3; ++y)
        for (int x = 0; x < 400 && checked < 3; ++x)
        {
            uint32_t hp = StressHash((uint32_t)x, (uint32_t)y, kStressSensorSeed, 1u);
            if (StressU01(hp) < 2.0e-4f * lo.stressThermal)
            {
                ++checked;
                EXPECT_EQ(SensorPixel(Vec3(0.5f), x, y, 400, 400, SensorUpset{}, MakePostParams(lo)), Vec3(0.0f));
                EXPECT_EQ(SensorPixel(Vec3(0.5f), x, y, 400, 400, SensorUpset{}, MakePostParams(hi)), Vec3(0.0f));
                PostProcessSettings loC = lo; loC.glitchStyle = PostProcessSettings::GlitchStyle::Classic;
                EXPECT_EQ(ClassicSensorFailurePixel(Vec3(0.5f), x, y, 400, 400, MakePostParams(loC)), Vec3(0.0f));
            }
        }
    EXPECT_GT(checked, 0);

    // Zero strength is the identity.
    PostProcessSettings z;
    EXPECT_EQ(ClassicSensorFailurePixel(Vec3(0.3f, 0.6f, 0.9f), 5, 5, (int)W, (int)H, MakePostParams(z)), Vec3(0.3f, 0.6f, 0.9f));
    EXPECT_EQ(SensorPixel(Vec3(0.3f, 0.6f, 0.9f), 5, 5, (int)W, (int)H, SensorUpset{}, MakePostParams(z)), Vec3(0.3f, 0.6f, 0.9f));
    EXPECT_FALSE(BuildLinkFrame(z, (int)W, (int)H).active);
}

TEST_F(CameraStressTest, ClassicStyleStillKillsPixels)
{
    PostProcessSettings s;
    s.glitchStyle   = PostProcessSettings::GlitchStyle::Classic;
    s.stressThermal = 1.5f;
    std::vector<Half4> ref = Run(PostProcessSettings{}, false);
    bool sawBlack = false;
    for (uint32_t seed = 0; seed < 16 && !sawBlack; ++seed)
    {
        s.stressSeed = seed;
        std::vector<Half4> out = Run(s, true);
        for (size_t i = 0; i < out.size(); ++i)
        {
            Vec4 c = LoadHalf4(out.data(), (int)i, 0, 0);
            Vec4 r = LoadHalf4(ref.data(), (int)i, 0, 0);
            if (c.x == 0.0f && c.y == 0.0f && c.z == 0.0f && r.y > 0.05f) sawBlack = true;
        }
    }
    EXPECT_TRUE(sawBlack);
}

// A synthetic display image whose rows are distinguishable: R = row / h, G = column / w.
static std::vector<Half4> RampImage(int w, int h)
{
    std::vector<Half4> img(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            img[static_cast<size_t>(y) * w + x] = geo::ToHalf4(Vec3((y + 0.5f) / h, (x + 0.5f) / w, 0.25f), 1.0f);
    return img;
}

TEST(PhysicalGlitch, LostLinesShiftRepeatOrZero)
{
    const int w = 64, h = 64;
    std::vector<Half4> img = RampImage(w, h);
    auto at = [&](int x, int y) { return Vec3(LoadHalf4(img.data(), x, y, w)); };

    LinkFrame f;
    f.active = true;
    f.nDrops = 1; f.dropY[0] = 10; f.dropN[0] = 3;
    f.dropMode[0] = 0;   // contiguous DMA: rows below move up by 3
    EXPECT_EQ(TransportPixel(img.data(), 5, 5, w, h, f), at(5, 5));
    EXPECT_EQ(TransportPixel(img.data(), 5, 20, w, h, f), at(5, 23));
    EXPECT_EQ(TransportPixel(img.data(), 5, 62, w, h, f), at(5, 62)) << "the bottom keeps the previous frame";
    f.dropMode[0] = 1;   // repeat the last good line
    EXPECT_EQ(TransportPixel(img.data(), 5, 11, w, h, f), at(5, 9));
    EXPECT_EQ(TransportPixel(img.data(), 5, 20, w, h, f), at(5, 20));
    f.dropMode[0] = 2;   // zero-filled
    EXPECT_EQ(TransportPixel(img.data(), 5, 12, w, h, f), Vec3(0.0f));
}

TEST(PhysicalGlitch, OddShearSwapsBayerPhase)
{
    const int w = 64, h = 64;
    std::vector<Half4> img(static_cast<size_t>(w) * h, geo::ToHalf4(Vec3(0.8f, 0.2f, 0.4f), 1.0f));
    LinkFrame f;
    f.active = true;
    f.shearY = 20; f.shearX = 0; f.shearK = 1;
    // Row 20 is offset by 1 (odd): R/G swapped.  Row 21 by 2 (even): untouched.
    Vec3 a = TransportPixel(img.data(), 30, 20, w, h, f);
    Vec3 b = TransportPixel(img.data(), 30, 21, w, h, f);
    EXPECT_NEAR(a.x, 0.2f, 1e-3f);
    EXPECT_NEAR(a.y, 0.6f, 1e-3f);
    EXPECT_NEAR(b.x, 0.8f, 1e-3f);
    // A neutral grey is unchanged by the swap (no colour to swap).
    std::vector<Half4> grey(static_cast<size_t>(w) * h, geo::ToHalf4(Vec3(0.5f), 1.0f));
    EXPECT_NEAR(TransportPixel(grey.data(), 30, 20, w, h, f).y, 0.5f, 1e-3f);
}

TEST(PhysicalGlitch, LostSliceIsMacroblockAligned)
{
    const int w = 128, h = 64;
    std::vector<Half4> img = RampImage(w, h);
    LinkFrame f;
    f.active  = true;
    f.nSlices = 1;
    f.slice[0].m0 = 3; f.slice[0].n = 5; f.slice[0].mode = 0;   // grey, row 0 MBs 3..7
    EXPECT_EQ(LinkFailurePixel(img.data(), 3 * 16, 0, w, h, f), Vec3(0.5f));
    EXPECT_EQ(LinkFailurePixel(img.data(), 8 * 16 - 1, 15, w, h, f), Vec3(0.5f));
    EXPECT_NE(LinkFailurePixel(img.data(), 3 * 16 - 1, 0, w, h, f), Vec3(0.5f));
    EXPECT_NE(LinkFailurePixel(img.data(), 8 * 16, 0, w, h, f), Vec3(0.5f));
    f.slice[0].mode = 1;   // zeroed buffer decodes dark green
    Vec3 g = LinkFailurePixel(img.data(), 3 * 16, 0, w, h, f);
    EXPECT_GT(g.y, 0.4f);
    EXPECT_EQ(g.x, 0.0f);
}

TEST(PhysicalGlitch, LostSlicesPersistUntilKeyframe)
{
    PostProcessSettings s;
    s.stressLink = 1.0f;
    // Find a frame inside a GOP with a fresh lost slice; it must still be listed
    // (older) on the next frame of the same GOP and gone after the keyframe.
    bool checked = false;
    for (uint32_t fr = 0; fr < 200 && !checked; ++fr)
    {
        if (fr % kCodecGop == kCodecGop - 1) continue;
        s.frameIndex = fr;
        LinkFrame a = BuildLinkFrame(s, 640, 360);
        if (a.nSlices == 0 || a.slice[0].age != 0) continue;
        s.frameIndex = fr + 1;
        LinkFrame b = BuildLinkFrame(s, 640, 360);
        bool found = false;
        for (int k = 0; k < b.nSlices; ++k)
            if (b.slice[k].m0 == a.slice[0].m0 && b.slice[k].age == 1) found = true;
        EXPECT_TRUE(found);
        s.frameIndex = (fr / kCodecGop + 1) * kCodecGop;   // the next keyframe
        LinkFrame c = BuildLinkFrame(s, 640, 360);
        for (int k = 0; k < c.nSlices; ++k)
            EXPECT_EQ(c.slice[k].age, 0) << "a keyframe clears older errors";
        checked = true;
    }
    EXPECT_TRUE(checked);
}

TEST(PhysicalGlitch, RegisterUpsetHoldsThenResets)
{
    PostProcessSettings s;
    s.stressRadiation = 1.5f;
    int sawHold = 0;
    bool sawReset = false;
    for (uint32_t fr = 1; fr < 2000 && !(sawReset && sawHold > 0); ++fr)
    {
        s.frameIndex = fr;
        SensorUpset u = SensorUpsetAt(s);
        if (u.reset) { sawReset = true; continue; }
        const bool active = u.gain != 1.0f || u.offset != 0.0f || (u.adcClear | u.adcSet) != 0u;
        if (!active) continue;
        s.frameIndex = fr - 1;
        SensorUpset p = SensorUpsetAt(s);
        if (!p.reset && p.gain == u.gain && p.offset == u.offset && p.adcClear == u.adcClear && p.adcSet == u.adcSet)
            ++sawHold;   // the same step held from the frame before
    }
    EXPECT_GT(sawHold, 0);
    EXPECT_TRUE(sawReset);
    // Classic style has no upsets.
    s.glitchStyle = PostProcessSettings::GlitchStyle::Classic;
    for (uint32_t fr = 0; fr < 200; ++fr)
    {
        s.frameIndex = fr;
        SensorUpset u = SensorUpsetAt(s);
        EXPECT_FALSE(u.reset);
        EXPECT_EQ(u.gain, 1.0f);
    }
}

TEST(PhysicalGlitch, HeatRaisesDarkFloorAndHotPixelsStayPut)
{
    auto meanDark = [](float t) {
        PostProcessSettings s; s.stressThermal = t;
        double sum = 0.0;
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                sum += SensorPixel(Vec3(0.0f), x, y, 64, 64, SensorUpset{}, MakePostParams(s)).y;
        return sum / (64.0 * 64.0);
    };
    const double d1 = meanDark(0.25f), d2 = meanDark(0.5f), d3 = meanDark(1.0f);
    EXPECT_LT(d1, d2);
    EXPECT_LT(d2, d3);
    EXPECT_GT(d3, 0.0015);
    // The brightest pixel of a hot dark frame is the same pixel on another frame.
    auto hottest = [](uint32_t frame) {
        PostProcessSettings s; s.stressThermal = 1.0f; s.frameIndex = frame;
        int best = -1; float bv = -1.0f;
        for (int y = 0; y < 128; ++y)
            for (int x = 0; x < 128; ++x)
            {
                float v = SensorPixel(Vec3(0.0f), x, y, 128, 128, SensorUpset{}, MakePostParams(s)).y;
                if (v > bv) { bv = v; best = y * 128 + x; }
            }
        return best;
    };
    EXPECT_EQ(hottest(0), hottest(7));
}

TEST(CameraRealism, VignetteLateralCAAndSensorNoise)
{
    PostProcessSettings s;
    s.vignette = 1.0f;
    s.vignetteFovYDeg = 60.0f;
    EXPECT_NEAR(NaturalVignette(50, 50, 100, 100, MakePostParams(s)), 1.0f, 1e-3f);
    // Top edge centre: field angle 30 deg -> cos^4 = 0.5625.
    EXPECT_NEAR(NaturalVignette(50, 0, 100, 100, MakePostParams(s)), 0.5625f, 0.02f);
    EXPECT_LT(NaturalVignette(0, 0, 100, 100, MakePostParams(s)), NaturalVignette(50, 0, 100, 100, MakePostParams(s)));

    PostProcessSettings ca;
    ca.lateralCA = 2.0f;
    Vec2 c(0.5f * 1919, 0.5f * 1079);
    Vec2 r = TidalSamplePos(0, 0, 1920, 1080, 0, MakePostParams(ca));
    Vec2 b = TidalSamplePos(0, 0, 1920, 1080, 2, MakePostParams(ca));
    EXPECT_EQ(TidalSamplePos(0, 0, 1920, 1080, 1, MakePostParams(ca)), Vec2(0.0f));
    EXPECT_NEAR(glm::length(b - r), 2.0f, 0.05f) << "R-B split at the corner";

    // Shot noise: the spread grows like sqrt(signal).
    auto spread = [](float v) {
        PostProcessSettings n; n.sensorNoiseEnable = true; n.sensorGain = 8.0f; n.sensorReadNoise = 0.0f;
        double s1 = 0.0, s2 = 0.0;
        const int N = 4096;
        for (int i = 0; i < N; ++i)
        {
            float o = SensorPixel(Vec3(v), i % 64, i / 64, 64, 64, SensorUpset{}, MakePostParams(n)).y;
            s1 += o; s2 += o * o;
        }
        const double m = s1 / N;
        return std::sqrt(std::max(s2 / N - m * m, 0.0));
    };
    const double lo = spread(0.04f), hi = spread(0.64f);
    EXPECT_NEAR(hi / lo, 4.0, 0.6);
}

// --------------------------------------------------------------------------
// Camera style (GlitchStyle::Camera): physical camera failure, no link.
// --------------------------------------------------------------------------
TEST_F(CameraStressTest, CameraStyleZeroStrengthIsBitIdentical)
{
    PostProcessSettings s;
    s.grainEnable = true;
    s.glitchStyle = PostProcessSettings::GlitchStyle::Camera;
    s.stressSeed  = 99u;
    s.stressDose  = 5.0f;          // history alone, with no stress now, changes nothing
    s.stressTidalPeak = 1.2f;
    EXPECT_TRUE(Same(Run(s, false), Run(s, true)));
}

TEST_F(CameraStressTest, CameraStyleDeterministicAndInputUntouched)
{
    PostProcessSettings s;
    s.glitchStyle     = PostProcessSettings::GlitchStyle::Camera;
    s.stressRadiation = 1.0f;
    s.stressTidalCA   = 1.0f;
    s.stressThermal   = 1.0f;
    s.stressDose      = 4.0f;
    s.stressTidalPeak = 1.1f;
    s.stressSeed      = 5u;
    s.frameIndex      = 17u;
    s.tidalAxisEnable = true;
    s.tidalAxisAngle  = 0.6f;
    s.rsEnable        = true;
    s.rsTanHalfFov    = 0.6f;
    s.rsRot[2] = 0.01f; s.rsRot[6] = -0.01f;   // a small yaw since the last frame
    const std::vector<Half4> a = Run(s, true);
    EXPECT_EQ(std::memcmp(be.InputBuffer(), original.data(), W * H * sizeof(Half4)), 0);
    EXPECT_TRUE(Same(a, Run(s, true)));
    PostProcessSettings s2 = s; s2.frameIndex = 18u;
    EXPECT_FALSE(Same(a, Run(s2, true)));
    PostProcessSettings s3 = s; s3.stressSeed = 6u;
    EXPECT_FALSE(Same(a, Run(s3, true)));
    // The camera style never uses the link model, so --link changes nothing.
    PostProcessSettings s4 = s; s4.stressLink = 1.0f;
    EXPECT_TRUE(Same(a, Run(s4, true)));
}

TEST(CameraGlitch, DamageAccumulatesOnTheSameSites)
{
    PostProcessSettings lo;
    lo.glitchStyle = PostProcessSettings::GlitchStyle::Camera;
    lo.stressRadiation = 0.5f;
    lo.stressDose = 1.0f;
    PostProcessSettings hi = lo;
    hi.stressDose = 8.0f;
    hi.frameIndex = 300u;            // later in time: the same defects plus more
    const CamFrame fl = BuildCamFrame(lo, 640, 360), fh = BuildCamFrame(hi, 640, 360);
    EXPECT_GT(fh.hotFrac, fl.hotFrac);
    EXPECT_GT(fh.colFrac, fl.colFrac);
    int hotLo = 0, hotHi = 0;
    for (uint32_t y = 0; y < 360; ++y)
        for (uint32_t x = 0; x < 640; ++x)
        {
            const float u = StressU01(StressHash(x, y, kStressSensorSeed, 0xCA1u));
            const bool a = u < fl.hotFrac, b = u < fh.hotFrac;
            hotLo += a; hotHi += b;
            EXPECT_FALSE(a && !b) << "a hot pixel healed at " << x << "," << y;
        }
    EXPECT_GT(hotHi, hotLo);
}

TEST(CameraGlitch, CracksStayOpenAndFollowThePeak)
{
    PostProcessSettings s;
    s.glitchStyle = PostProcessSettings::GlitchStyle::Camera;
    s.stressSeed  = 5u;
    s.stressTidalCA = 0.3f;
    s.stressTidalPeak = 0.5f;
    EXPECT_TRUE(BuildLensCrackNet(s, 1280, 720).segs.empty());
    s.stressTidalPeak = 1.0f;
    const LensCrackNet one = BuildLensCrackNet(s, 1280, 720);
    s.stressTidalPeak = 1.3f;        // the lens was stressed hard earlier: still cracked now
    const LensCrackNet a = BuildLensCrackNet(s, 1280, 720);
    EXPECT_EQ(a.cracks, 4);
    EXPECT_LT(one.cracks, a.cracks);
    // Glass cracks run in microseconds: an open crack is whole, and later cracks only
    // add to the earlier ones (the earlier network is a prefix).
    ASSERT_LT(one.segs.size(), a.segs.size());
    for (size_t i = 0; i < one.segs.size(); ++i)
        EXPECT_EQ(one.segs[i].a, a.segs[i].a);
    s.frameIndex = 200u;             // geometry is per camera, not per frame
    const LensCrackNet b = BuildLensCrackNet(s, 1280, 720);
    ASSERT_EQ(a.segs.size(), b.segs.size());
    for (size_t i = 0; i < a.segs.size(); ++i)
        EXPECT_EQ(a.segs[i].b, b.segs[i].b);
    // Defocus and astigmatism grow with the current stress, longer along the axis.
    const CamOptics c0 = BuildCamOptics(s, 1280, 720);
    s.stressTidalCA = 1.0f;
    const CamOptics c = BuildCamOptics(s, 1280, 720);
    EXPECT_GT(c.ra, c0.ra);
    EXPECT_GT(c.ra, c.rb);
}

TEST(CameraGlitch, CracksRunAcrossTheTension)
{
    PostProcessSettings s;
    s.glitchStyle = PostProcessSettings::GlitchStyle::Camera;
    s.stressTidalCA = 1.0f;
    s.stressTidalPeak = 1.3f;
    s.tidalAxisEnable = true;
    for (float axis : {0.0f, 1.2f})
    {
        s.tidalAxisAngle = axis;
        const Vec2 u(std::cos(axis), -std::sin(axis));
        double along = 0.0, across = 0.0;
        for (uint32_t seed = 1; seed <= 6; ++seed)
        {
            s.stressSeed = seed;
            for (const CrackSeg& g : BuildLensCrackNet(s, 640, 360).segs)
            {
                const Vec2 d = g.b - g.a;
                along  += std::fabs(glm::dot(d, u));
                across += std::fabs(d.x * u.y - d.y * u.x);
            }
        }
        EXPECT_GT(across, 2.0 * along) << "axis " << axis;
    }
}

TEST(CameraGlitch, CrackFieldSharesSumToOneAndCrackFacesTakeLight)
{
    PostProcessSettings s;
    s.glitchStyle = PostProcessSettings::GlitchStyle::Camera;
    s.crackSite = PostProcessSettings::CrackSite::CoverGlass;
    s.stressSeed = 3u;
    s.stressTidalCA = 1.0f;
    s.stressTidalPeak = 1.3f;
    const LensCrackNet net = BuildLensCrackNet(s, 640, 360);
    LensCrackField f;
    BuildLensCrackField(net, s, 640, 360, f);
    ASSERT_TRUE(f.Active());
    EXPECT_GE(f.nFrag, 2);
    float minDirect = 1.0f;
    int split = 0;
    for (int y = 0; y < 360; y += 3)
        for (int x = 0; x < 640; x += 3)
        {
            const CamCrackSample c = SampleLensCrack(f, x, y);
            float sum = 0.0f, mx = 0.0f;
            for (int k = 0; k < c.n; ++k) { sum += c.w[k]; mx = std::max(mx, c.w[k]); }
            EXPECT_NEAR(sum, 1.0f, 1e-4f);
            split += mx < 0.95f;
            minDirect = std::min(minDirect, c.direct);
        }
    EXPECT_GT(split, 0);                 // some pixels look through a crack
    // A crack through the footprint's middle takes 2 * width / (pi * rho) of the light
    // (~42% at tidal 1); junctions take more, capped at 70%.
    EXPECT_LT(minDirect, 0.70f);
    EXPECT_GE(minDirect, 0.30f - 1e-5f);
}

// Permanence (user, 2026-12-02): once a crack forms it never changes; later cracks only
// split the fragments that exist.
namespace {
PostProcessSettings CrackSettings(float peak)
{
    PostProcessSettings s;
    s.glitchStyle = PostProcessSettings::GlitchStyle::Camera;
    s.crackSite = PostProcessSettings::CrackSite::CoverGlass;   // pixel-space checks below
    s.stressSeed = 9u;
    s.stressTidalCA = 0.4f;
    s.stressTidalPeak = peak;
    s.tidalAxisEnable = true;
    s.fractureAxis[0] = 0.3f;
    s.fractureAxis[1] = kFractureAxisRadial;
    s.fractureAxis[2] = -1.1f;
    s.fractureAxis[3] = 2.0f;
    return s;
}
} // namespace

TEST(CameraGlitch, CracksAreFixedWhileTheAxisTurns)
{
    PostProcessSettings s = CrackSettings(1.3f);
    s.tidalAxisAngle = 0.0f;
    const LensCrackNet n0 = BuildLensCrackNet(s, 640, 360);
    LensCrackField f0;
    BuildLensCrackField(n0, s, 640, 360, f0);
    ASSERT_EQ(n0.cracks, 4);
    for (float axis : {0.7f, -2.0f, 3.0f})
    {
        s.tidalAxisAngle = axis;            // the current axis turns every frame
        s.stressTidalCA  = 0.2f + 0.3f * axis * axis;   // and the current stress varies
        EXPECT_EQ(LensCrackKey(s, 640, 360), LensCrackKey(CrackSettings(1.3f), 640, 360));
        const LensCrackNet n = BuildLensCrackNet(s, 640, 360);
        ASSERT_EQ(n.segs.size(), n0.segs.size());
        for (size_t i = 0; i < n.segs.size(); ++i)
        {
            EXPECT_EQ(n.segs[i].a, n0.segs[i].a);
            EXPECT_EQ(n.segs[i].b, n0.segs[i].b);
        }
        LensCrackField f;
        BuildLensCrackField(n, s, 640, 360, f);
        ASSERT_EQ(f.nFrag, f0.nFrag);
        for (int k = 0; k < f.nFrag; ++k) EXPECT_EQ(f.shift[k], f0.shift[k]);
        EXPECT_EQ(f.weight, f0.weight);
        EXPECT_EQ(f.scatter, f0.scatter);
    }
}

TEST(CameraGlitch, CrackThresholdsAreExact)
{
    for (int k = 0; k < kCrackCount; ++k)
    {
        EXPECT_EQ(BuildLensCrackNet(CrackSettings(kCrackThreshold[k] - 1e-4f), 640, 360).cracks, k);
        EXPECT_EQ(BuildLensCrackNet(CrackSettings(kCrackThreshold[k] + 1e-4f), 640, 360).cracks, k + 1);
    }
}

TEST(CameraGlitch, ANewCrackOnlySplitsExistingFragments)
{
    // Crack 3 opens (peak 1.0 -> 1.1). Old fragment shifts all survive; a pixel away from
    // the new crack (> 2 rho) that sits inside one fragment keeps its shift unless its
    // piece is a new one split off a parent (its shift is then not an old one).
    const PostProcessSettings sa = CrackSettings(1.0f), sb = CrackSettings(1.1f);
    const LensCrackNet na = BuildLensCrackNet(sa, 640, 360), nb = BuildLensCrackNet(sb, 640, 360);
    ASSERT_EQ(na.cracks, 2);
    ASSERT_EQ(nb.cracks, 3);
    LensCrackField fa, fb;
    BuildLensCrackField(na, sa, 640, 360, fa);
    BuildLensCrackField(nb, sb, 640, 360, fb);
    auto isOld = [&](Vec2 v) {
        for (int k = 0; k < fa.nFrag; ++k) if (glm::length(v - fa.shift[k]) < 1e-5f) return true;
        return false;
    };
    for (int k = 0; k < fa.nFrag; ++k)
    {
        bool found = false;
        for (int j = 0; j < fb.nFrag; ++j) found |= glm::length(fb.shift[j] - fa.shift[k]) < 1e-5f;
        // A fragment that fell past kCamMaxFrags rides with the closest kept one.
        if (fa.nFrag < kCamMaxFrags && fb.nFrag < kCamMaxFrags) EXPECT_TRUE(found) << "fragment " << k << " moved";
    }
    auto dist2New = [&](Vec2 p) {
        float d = 1e30f;
        for (size_t i = na.segs.size(); i < nb.segs.size(); ++i)
        {
            const Vec2 a = nb.segs[i].a, ab = nb.segs[i].b - a;
            const float t = std::clamp(glm::dot(p - a, ab) / std::max(glm::dot(ab, ab), 1e-12f), 0.0f, 1.0f);
            d = std::min(d, glm::length(p - (a + t * ab)));
        }
        return d;
    };
    int checked = 0, kept = 0;
    for (int y = 0; y < 360; y += 4)
        for (int x = 0; x < 640; x += 4)
        {
            if (dist2New(Vec2(x, y)) <= 2.0f * nb.rho) continue;
            const CamCrackSample a = SampleLensCrack(fa, x, y), b = SampleLensCrack(fb, x, y);
            int ia = 0, ib = 0;
            for (int k = 1; k < a.n; ++k) if (a.w[k] > a.w[ia]) ia = k;
            for (int k = 1; k < b.n; ++k) if (b.w[k] > b.w[ib]) ib = k;
            if (a.w[ia] < 0.999f || b.w[ib] < 0.999f) continue;   // near an old crack: a mix
            ++checked;
            if (!isOld(b.shift[ib])) continue;                     // a piece split off a parent
            ++kept;
            EXPECT_LT(glm::length(b.shift[ib] - a.shift[ia]), 1e-5f) << "pixel " << x << "," << y;
        }
    EXPECT_GT(checked, 1000);
    EXPECT_GT(kept, checked / 3);
}

// A cracked lens element sits at the stop (user, 2026-12-02: "lenses dont crack like flat
// glass"): no visible line; each piece forms a displaced copy of the whole frame,
// weighted by its share of the stop, drifting slowly across the field; the cracks start
// at the rim and meet it at right angles.
TEST(CameraGlitch, LensElementCrackSplitsTheWholeFrame)
{
    PostProcessSettings s = CrackSettings(1.3f);
    s.crackSite = PostProcessSettings::CrackSite::LensElement;
    const int W = 640, H = 360;
    const LensCrackNet net = BuildLensCrackNet(s, W, H);
    ASSERT_EQ(net.cracks, 4);
    LensCrackField f;
    BuildLensCrackField(net, s, W, H, f);
    ASSERT_TRUE(f.Active());
    float minDirect = 1.0f, maxStep = 0.0f;
    int multi = 0, total = 0;
    for (int y = 0; y < H; y += 8)
        for (int x = 0; x < W; x += 8)
        {
            const CamCrackSample c = SampleLensCrack(f, x, y);
            float sum = 0.0f;
            int seen = 0;
            // A copy carrying 5% of the light (-13 dB) is a clearly visible ghost. The crack
            // net is a seeded walk through sin/cos, so it differs between C runtimes (MSVC
            // vs glibc); the bound must hold for any net, and with glibc the second copy
            // falls to ~8% in one corner.
            for (int k = 0; k < c.n; ++k) { sum += c.w[k]; seen += c.w[k] > 0.05f; }
            EXPECT_NEAR(sum, 1.0f, 1e-4f);
            multi += seen >= 2;
            ++total;
            minDirect = std::min(minDirect, c.direct);
            if (x + 8 < W)
            {
                const CamCrackSample d = SampleLensCrack(f, x + 8, y);
                for (int k = 0; k < c.n; ++k) maxStep = std::max(maxStep, std::fabs(d.w[k] - c.w[k]));
            }
        }
    EXPECT_EQ(multi, total);          // every pixel sees two or more images
    EXPECT_LT(maxStep, 0.05f);        // no line: the mix changes slowly across the frame
    EXPECT_LT(minDirect, 0.995f);     // the faces take some light...
    EXPECT_GT(minDirect, 0.75f);      // ...but the image stays
    // Where a crack reaches the rim, it meets it within 30 degrees of the normal.
    const CrackGeom& g = net.geom;
    int rimEnds = 0;
    for (const CrackSeg& sg : net.segs)
    {
        if (std::fabs(glm::length(sg.b - g.C) - g.Re) > 1e-2f * g.Re) continue;
        const Vec2 d = sg.b - sg.a, r = sg.b - g.C;
        if (glm::length(d) < 1e-3f) continue;
        ++rimEnds;
        EXPECT_GT(glm::dot(glm::normalize(d), glm::normalize(r)), std::cos(0.5236f));
    }
    EXPECT_GT(rimEnds, 0);
}

TEST(CameraGlitch, LatchedUpsetsHoldUntilTheWatchdogReset)
{
    PostProcessSettings s;
    s.glitchStyle     = PostProcessSettings::GlitchStyle::Camera;
    s.stressRadiation = 1.5f;
    s.stressSeed      = 11u;
    // A latched window stays, unchanged, every frame until a reset frame clears it.
    auto latched = [](const CamFrame& f) {
        std::vector<std::array<int, 5>> v;
        for (int b = 0; b < f.nBlocks; ++b)
            if (f.blk[b].latched) v.push_back({f.blk[b].x0, f.blk[b].y0, f.blk[b].x1, f.blk[b].y1, f.blk[b].kind});
        return v;
    };
    int resets = 0, held = 0;
    std::vector<std::array<int, 5>> prev;
    for (uint32_t f = 0; f < 400; ++f)
    {
        s.frameIndex = f;
        const CamFrame cf = BuildCamFrame(s, 640, 360);
        if (cf.reset) { ++resets; prev.clear(); continue; }
        const auto cur = latched(cf);
        if (cf.nBlocks < kCamMaxBlocks)
            for (const auto& b : prev)
            {
                EXPECT_NE(std::find(cur.begin(), cur.end(), b), cur.end()) << "a latched window vanished at frame " << f;
                ++held;
            }
        prev = cur;
    }
    EXPECT_GT(resets, 2);
    EXPECT_LE(resets, 400 / kCamWatchdog + 1);
    EXPECT_GT(held, 10);
}

// ---------------------------------------------------------------------------
// One settings struct, one JSON: round trip, and the legacy realtime keys still load.
// ---------------------------------------------------------------------------
TEST(PostSettingsJson, RoundTripKeepsEveryStoredField)
{
    PostProcessSettings a;
    a.exposureEV = -1.25f; a.tonemap = TonemapOperator::AgX; a.gamma = 1.0f;
    a.bloomMode = PostProcessSettings::BloomMode::Pyramid; a.bloomIntensity = 0.3f;
    a.flareEnable = true; a.apertureBlades = 9; a.ghostSource = PostProcessSettings::GhostSource::Points;
    a.flareLightCount = 2; a.flareLightUV[1] = Vec2(0.25f, 0.75f); a.flareLightColor[1] = Vec3(3, 4, 5);
    a.grainEnable = true; a.grainSeed = 1234567u; a.glitchStyle = PostProcessSettings::GlitchStyle::Camera;
    a.crackShear = 4.5f; a.lateralCA = 1.5f; a.sensorNoiseEnable = true; a.linkMax = 0.4f;
    PostProcessSettings b;
    PostSettingsFromJson(PostSettingsToJson(a), b);
    EXPECT_TRUE(a == b);
}

TEST(PostSettingsJson, OldRealtimeKeysLoad)
{
    const nlohmann::json old = {{"on", true}, {"exposureEV", -2.0}, {"tonemap", 1}, {"bloom", true},
                                {"bloomThreshold", 1.5}, {"bloomKnee", 0.25}, {"bloomIntensity", 0.5},
                                {"bloomScatter", 0.7}, {"grain", true}, {"grainStrength", 0.04}, {"grainChroma", 0.15}};
    PostProcessSettings s;
    PostSettingsFromJson(old, s);
    EXPECT_FLOAT_EQ(s.exposureEV, -2.0f);
    EXPECT_EQ(s.tonemap, TonemapOperator::Reinhard);
    EXPECT_TRUE(s.bloomEnable);
    EXPECT_EQ(s.bloomMode, PostProcessSettings::BloomMode::Pyramid);   // what the old realtime chain ran
    EXPECT_FLOAT_EQ(s.bloomThreshold, 1.5f);
    EXPECT_FLOAT_EQ(s.bloomIntensity, 0.5f);
    EXPECT_FLOAT_EQ(s.bloomScatter, 0.7f);
    EXPECT_TRUE(s.grainEnable);
    EXPECT_FLOAT_EQ(s.grainChroma, 0.15f);
    // A wrongly typed or missing key keeps the current value.
    PostProcessSettings t;
    t.crackShear = 3.0f;
    PostSettingsFromJson(nlohmann::json{{"crackShear", "x"}, {"tonemap", "aces"}}, t);
    EXPECT_FLOAT_EQ(t.crackShear, 3.0f);
    EXPECT_EQ(t.tonemap, PostProcessSettings{}.tonemap);
}
