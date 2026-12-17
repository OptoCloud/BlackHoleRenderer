// The golden-image compare library (Assets/GoldenCompare.h) on synthetic images: exact
// metric values against independent formulas, injected run-to-run noise at the allowed level
// (also against tolerances derived from bit-identical runs: the noise floor), injected local
// defects, non-finite pixels, the statistical step-count compare, structural mismatches, the
// device check, the derived tolerances and their JSON.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "Assets/GoldenCompare.h"

using namespace bhr::golden;

namespace {

constexpr int kW = 128, kH = 72;
constexpr double kUnitFraction = 0.3;  // share of 64x8 trace units that differ in a run

// A scene-like HDR channel: a sky gradient, a bright annulus (the "disk") and a black disc
// (the "shadow"), so the error floor, large values and exact zeros are all present.
std::vector<float> SceneColour()
{
    std::vector<float> v(static_cast<std::size_t>(kW) * kH);
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x)
        {
            const float dx = static_cast<float>(x - 64), dy = static_cast<float>(y - 36);
            const float r = std::sqrt(dx * dx + dy * dy);
            float c = 0.02f + 0.001f * static_cast<float>(x);
            if (r > 12.f && r < 28.f) c = 3.0f + 40.0f / (r - 10.f);
            if (r < 12.f) c = 0.0f;
            v[static_cast<std::size_t>(y) * kW + x] = c;
        }
    return v;
}

Image MakeImage(const std::vector<float>& colour)
{
    Image im;
    im.width = kW;
    im.height = kH;
    im.channels.push_back({"R", ChannelKind::Hdr, colour});
    // A float data layer (distance of closest approach) and a count layer (hit codes).
    // and a step count (whole steps, so a 1e-4 change moves some pixels by one step).
    std::vector<float> closest(colour.size()), hit(colour.size()), steps(colour.size());
    for (std::size_t i = 0; i < colour.size(); ++i)
    {
        closest[i] = 3.0f + 0.5f * colour[i];
        hit[i] = colour[i] == 0.0f ? 1.0f : (colour[i] > 1.0f ? 2.0f : 0.0f);
        steps[i] = std::round(20.0f + 10.0f * colour[i]);
    }
    im.channels.push_back({"closestR.Z", ChannelKind::Float, closest});
    im.channels.push_back({"steps.count", ChannelKind::Statistic, steps});
    im.channels.push_back({"hit.id", ChannelKind::Count, hit});
    return im;
}

// Deterministic uniform [0,1) from the raw mt19937 stream (distributions are not portable).
double Uniform(std::mt19937& g) { return static_cast<double>(g()) / 4294967296.0; }

// One noisy "render": a third of the 64x8 trace units are scaled by 1 +- level (the measured
// noise shape), and three single pixels jump by 40 % (a ray that fell either side of an
// edge). Applied to the colour channel; the data layers see the same pixels perturbed.
Image NoisyRun(std::uint32_t seed, double level)
{
    std::mt19937 g(seed);
    std::vector<float> c = SceneColour();
    for (int uy = 0; uy < kH / 8; ++uy)
        for (int ux = 0; ux < kW / 64; ++ux)
        {
            if (Uniform(g) >= kUnitFraction) continue;
            const float s = static_cast<float>(1.0 + (Uniform(g) < 0.5 ? -level : level));
            for (int y = uy * 8; y < uy * 8 + 8; ++y)
                for (int x = ux * 64; x < ux * 64 + 64; ++x)
                    c[static_cast<std::size_t>(y) * kW + x] *= s;
        }
    for (int k = 0; k < 3; ++k)
    {
        const std::size_t i = g() % c.size();
        c[i] = c[i] * 1.4f + 0.01f;
    }
    return MakeImage(c);
}

// Compile-time unit-ish noise at 1e-4 relative: the level measured on the renderer.
constexpr double kMeasuredNoise = 1e-4;

std::vector<Image> NoiseRuns(int n, double level)
{
    std::vector<Image> runs;
    for (int i = 0; i < n; ++i)
        runs.push_back(NoisyRun(100u + static_cast<std::uint32_t>(i), level));
    return runs;
}

Channel& Ch(Image& im, std::string_view name)
{
    for (Channel& c : im.channels)
        if (c.name == name) return c;
    throw std::runtime_error("no channel");
}

void AddPatch(Image& im, int x0, int y0, int w, int h, float scale)
{
    Channel& c = Ch(im, "R");
    for (int y = y0; y < y0 + h; ++y)
        for (int x = x0; x < x0 + w; ++x)
            c.data[static_cast<std::size_t>(y) * kW + x] *= scale;
}

} // namespace

TEST(Golden, IdenticalImagesHaveZeroError)
{
    const Image a = MakeImage(SceneColour());
    for (const Channel& c : a.channels)
    {
        const Metrics m = CompareChannel(c.data, c.data, kW, kH, c.kind);
        EXPECT_EQ(m.l1, 0.0);
        EXPECT_EQ(m.maxErr, 0.0);
        EXPECT_EQ(m.tileMean, 0.0);
        EXPECT_EQ(m.nonFinite, 0u);
    }
}

TEST(Golden, UniformScaleMatchesTheClosedForm)
{
    // a = 1, b = 1.1 everywhere: floor = 1e-3 * mean(|a|,|b|) = 1.05e-3,
    // e = 0.1 / (1.1 + floor) for every pixel, so every metric equals e and every pixel is gross.
    const std::vector<float> a(kW * kH, 1.0f), b(kW * kH, 1.1f);
    const double floorV = kFloorFraction * 1.05;
    const double e = 0.1 / (1.1 + floorV);
    const Metrics m = CompareChannel(a, b, kW, kH, ChannelKind::Hdr);
    EXPECT_NEAR(m.l1, e, 1e-6);
    EXPECT_NEAR(m.l2, e, 1e-6);
    EXPECT_NEAR(m.p999, e, 1e-6);
    EXPECT_NEAR(m.maxErr, e, 1e-6);
    EXPECT_EQ(m.tileMean, 0.0);  // every pixel is gross: tileGross counts them, tileMean leaves them out
    EXPECT_DOUBLE_EQ(m.grossFrac, 1.0);
    EXPECT_DOUBLE_EQ(m.tileGross, 1.0);
}

TEST(Golden, ErrorIsSymmetricInItsArguments)
{
    const std::vector<float> a = SceneColour();
    Image n = NoisyRun(7, 1e-2);
    const std::vector<float>& b = Ch(n, "R").data;
    const Metrics ab = CompareChannel(a, b, kW, kH, ChannelKind::Hdr);
    const Metrics ba = CompareChannel(b, a, kW, kH, ChannelKind::Hdr);
    EXPECT_DOUBLE_EQ(ab.l1, ba.l1);
    EXPECT_DOUBLE_EQ(ab.maxErr, ba.maxErr);
    EXPECT_DOUBLE_EQ(ab.tileMean, ba.tileMean);
}

TEST(Golden, CountChannelsCompareExactlyAndLocate)
{
    std::vector<float> a(kW * kH, 1.0f), b = a;
    // 5 mismatches in the tile at (32, 16): tile (2, 1).
    for (int k = 0; k < 5; ++k) b[static_cast<std::size_t>(20 + k) * kW + 35] = 2.0f;
    const Metrics m = CompareChannel(a, b, kW, kH, ChannelKind::Count);
    EXPECT_DOUBLE_EQ(m.l1, 5.0 / (kW * kH));
    EXPECT_DOUBLE_EQ(m.tileMean, 5.0 / 256.0);
    EXPECT_EQ(m.worstTileX, 2);
    EXPECT_EQ(m.worstTileY, 1);
}

TEST(Golden, DerivedLimitIsMarginTimesObservedAboveTheFloor)
{
    // Two runs with a 1 % uniform difference: observed l1 = e, limit = margin * e (above the half floor).
    Image a, b;
    a.width = b.width = kW;
    a.height = b.height = kH;
    a.channels.push_back({"R", ChannelKind::Hdr, std::vector<float>(kW * kH, 1.0f)});
    b.channels.push_back({"R", ChannelKind::Hdr, std::vector<float>(kW * kH, 1.01f)});
    const std::vector<Image> runs = {a, b};
    const ToleranceSet t = DeriveTolerances(runs, 3.0);
    const double e = 0.01 / (1.01 + kFloorFraction * 1.005);
    ASSERT_EQ(t.channels.size(), 1u);
    EXPECT_NEAR(t.channels[0].observedWorst.l1, e, 1e-6);
    EXPECT_NEAR(t.channels[0].limit.l1, 3.0 * e, 3e-6);
    EXPECT_EQ(t.runs, 2);
}

TEST(Golden, IdenticalRunsStillGetTheNoiseFloor)
{
    const std::vector<Image> runs = {MakeImage(SceneColour()), MakeImage(SceneColour())};
    const ToleranceSet t = DeriveTolerances(runs);
    const ChannelTolerance* r = t.Find("R");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(r->observedWorst.l1, 0.0);
    const double n = static_cast<double>(kW) * kH;
    // Half step plus kEdgePixels pixels at the largest error; the tile mean is the half step.
    EXPECT_DOUBLE_EQ(r->limit.l1, 1.0 / 1024.0 + kMaxPixelError * kEdgePixels / n);
    EXPECT_DOUBLE_EQ(r->limit.tileMean, 1.0 / 1024.0);
    EXPECT_DOUBLE_EQ(r->limit.grossFrac, kEdgePixels / n);
    EXPECT_DOUBLE_EQ(r->limit.tileGross, kEdgePixels / 256.0);
    // Float layers: the unit noise times the margin (4e-4), above the float rounding, below half.
    EXPECT_DOUBLE_EQ(t.Find("closestR.Z")->limit.tileMean, kNoiseMargin * kUnitNoise);
    EXPECT_LT(t.Find("closestR.Z")->limit.l1, r->limit.l1);
    // Counts: kEdgePixels flips per image and per tile.
    EXPECT_DOUBLE_EQ(t.Find("hit.id")->limit.l1, kEdgePixels / n);
    EXPECT_DOUBLE_EQ(t.Find("hit.id")->limit.tileMean, kEdgePixels / 256.0);
    // The step count's metric is in units of its noise bound.
    EXPECT_DOUBLE_EQ(t.Find("steps.count")->limit.maxErr, 1.0);
}

TEST(Golden, DocumentedNoisePassesAgainstTolerancesFromBitIdenticalRuns)
{
    // The committed situation: the bless runs were bit-identical (observed noise 0). The
    // documented noise (a third of the units scaled 1 +- 1e-4, three edge pixels 40 % off)
    // must still pass, through the noise floor.
    const Image clean = MakeImage(SceneColour());
    const std::vector<Image> runs(kMinNoiseRuns, clean);
    const ToleranceSet tol = DeriveTolerances(runs);
    for (const ChannelTolerance& c : tol.channels)
        EXPECT_EQ(c.observedWorst.maxErr, 0.0) << c.name;
    for (std::uint32_t seed = 900; seed < 930; ++seed)
    {
        const Report r = CompareImages(clean, NoisyRun(seed, kMeasuredNoise), tol);
        EXPECT_TRUE(r.pass) << "seed " << seed << "\n" << r.Summary();
    }
    // A committed tolerance file holds only the precision floors: CompareImages applies the
    // noise floor itself, so a file written before it existed passes the same noise.
    ToleranceSet old = tol;
    for (ChannelTolerance& c : old.channels)
        c.limit = Metrics{};
    EXPECT_TRUE(CompareImages(clean, NoisyRun(901, kMeasuredNoise), old).pass);
    // ... and a real change still fails against it.
    Image bad = clean;
    for (float& v : Ch(bad, "closestR.Z").data) v *= 1.002f;
    EXPECT_FALSE(CompareImages(clean, bad, old).pass);
}

TEST(Golden, StepCountIsComparedStatistically)
{
    Image clean = MakeImage(SceneColour());
    const std::vector<Image> runs(kMinNoiseRuns, clean);
    const ToleranceSet tol = DeriveTolerances(runs);
    std::mt19937 g(17);
    // Every pixel one step up or down at random: inside the noise bound (an exact compare fails it).
    Image jitter = clean;
    for (float& v : Ch(jitter, "steps.count").data) v += Uniform(g) < 0.5 ? -1.0f : 1.0f;
    EXPECT_TRUE(CompareImages(clean, jitter, tol).pass) << CompareImages(clean, jitter, tol).Summary();
    EXPECT_GT(CompareChannel(Ch(jitter, "steps.count").data, Ch(clean, "steps.count").data,
                             kW, kH, ChannelKind::Count).l1, 0.9);
    // Ten per cent more steps everywhere (a changed step control) fails.
    Image more = clean;
    for (float& v : Ch(more, "steps.count").data) v = std::round(v * 1.1f);
    const Report r = CompareImages(clean, more, tol);
    EXPECT_FALSE(r.pass);
    EXPECT_NE(r.Summary().find("steps.count"), std::string::npos);
    // Twice the steps in one 16x16 tile only fails too, and the report names the tile.
    Image local = clean;
    for (int y = 48; y < 64; ++y)
        for (int x = 32; x < 48; ++x) Ch(local, "steps.count").data[static_cast<std::size_t>(y) * kW + x] *= 2.0f;
    const Metrics m = CompareChannel(Ch(clean, "steps.count").data, Ch(local, "steps.count").data,
                                     kW, kH, ChannelKind::Statistic);
    EXPECT_GT(m.maxErr, 1.0);
    EXPECT_EQ(m.worstTileX, 2);
    EXPECT_EQ(m.worstTileY, 3);
    EXPECT_FALSE(CompareImages(clean, local, tol).pass);
}

TEST(Golden, NoiseAtTheMeasuredLevelPasses)
{
    const std::vector<Image> runs = NoiseRuns(kMinNoiseRuns, kMeasuredNoise);
    const ToleranceSet tol = DeriveTolerances(runs);
    // Fresh runs from the same process, none of them used to derive the tolerances.
    for (std::uint32_t seed = 900; seed < 920; ++seed)
    {
        const Image fresh = NoisyRun(seed, kMeasuredNoise);
        const Report r = CompareImages(runs[0], fresh, tol);
        EXPECT_TRUE(r.pass) << "seed " << seed << "\n" << r.Summary();
    }
}

TEST(Golden, GlobalScaleErrorFails)
{
    const std::vector<Image> runs = NoiseRuns(kMinNoiseRuns, kMeasuredNoise);
    const ToleranceSet tol = DeriveTolerances(runs);
    Image bad = runs[0];
    for (float& v : Ch(bad, "R").data) v *= 1.02f;
    const Report r = CompareImages(runs[0], bad, tol);
    EXPECT_FALSE(r.pass);
    EXPECT_FALSE(r.channels.empty());
}

TEST(Golden, NoiseThirtyTimesTheMeasuredFailsAndTwoTimesPasses)
{
    // The tolerance floor is one half step (1e-3); noise 30x the measured level is 3e-3.
    const std::vector<Image> runs = NoiseRuns(kMinNoiseRuns, kMeasuredNoise);
    const ToleranceSet tol = DeriveTolerances(runs);
    EXPECT_TRUE(CompareImages(runs[0], NoisyRun(5, 2 * kMeasuredNoise), tol).pass);
    EXPECT_FALSE(CompareImages(runs[0], NoisyRun(5, 30 * kMeasuredNoise), tol).pass);
}

TEST(Golden, LocalDefectBelowTheGlobalMetricsIsCaughtByTheTileDetector)
{
    const std::vector<Image> runs = NoiseRuns(kMinNoiseRuns, kMeasuredNoise);
    const ToleranceSet tol = DeriveTolerances(runs);
    // A 4 x 2 patch (8 pixels, 0.09 % of the image, under the 0.1 % the p999 tail looks at) 4 % too
    // bright (under the 5 % gross threshold). The edge flips allowed by the noise model loosen
    // maxErr and grossFrac, so only the tile mean is left to see it.
    Image bad = runs[0];
    AddPatch(bad, 66, 20, 4, 2, 1.04f);
    const Report r = CompareImages(runs[0], bad, tol);
    ASSERT_FALSE(r.channels.empty());
    const ChannelReport& red = r.channels[0];
    ASSERT_EQ(red.name, "R");
    // The whole-image metrics stay inside their limits ...
    const ChannelTolerance& lim = *tol.Find("R");
    EXPECT_LT(red.metrics.l1, lim.limit.l1);
    EXPECT_LT(red.metrics.l2, lim.limit.l2);
    EXPECT_LT(red.metrics.p999, lim.limit.p999);
    EXPECT_LT(red.metrics.grossFrac, lim.limit.grossFrac);
    EXPECT_LT(red.metrics.maxErr, lim.limit.maxErr);
    // ... and the tile detector fails it, pointing at the right tile.
    EXPECT_FALSE(r.pass);
    ASSERT_FALSE(red.failures.empty());
    EXPECT_EQ(red.failures[0].rfind("tileMean", 0), 0u) << red.failures[0];
    EXPECT_EQ(red.metrics.worstTileX, 4);   // x 66..69 lies in tile column 4 (64..79)
    EXPECT_EQ(red.metrics.worstTileY, 1);   // y 20..21 lies in tile row 1 (16..31)
}

TEST(Golden, GrossRegionFails)
{
    const std::vector<Image> runs = NoiseRuns(kMinNoiseRuns, kMeasuredNoise);
    const ToleranceSet tol = DeriveTolerances(runs);
    Image bad = runs[0];
    AddPatch(bad, 8, 8, 6, 6, 1.5f);
    const Report r = CompareImages(runs[0], bad, tol);
    EXPECT_FALSE(r.pass);
}

TEST(Golden, CountChannelDefectFailsAndTwoPixelsPass)
{
    const std::vector<Image> runs = NoiseRuns(kMinNoiseRuns, kMeasuredNoise);
    const ToleranceSet tol = DeriveTolerances(runs);
    Image two = runs[0];
    Channel& h = Ch(two, "hit.id");
    h.data[10] += 1.0f;
    h.data[500] += 1.0f;
    EXPECT_TRUE(CompareImages(runs[0], two, tol).pass);

    Image block = runs[0];
    Channel& hb = Ch(block, "hit.id");
    for (int y = 30; y < 40; ++y)
        for (int x = 90; x < 100; ++x) hb.data[static_cast<std::size_t>(y) * kW + x] += 1.0f;
    const Report r = CompareImages(runs[0], block, tol);
    EXPECT_FALSE(r.pass);
    EXPECT_NE(r.Summary().find("hit.id"), std::string::npos);
}

TEST(Golden, NonFinitePixelsFail)
{
    const std::vector<Image> runs = NoiseRuns(kMinNoiseRuns, kMeasuredNoise);
    const ToleranceSet tol = DeriveTolerances(runs);
    Image nan = runs[0];
    Ch(nan, "R").data[1000] = std::nanf("");
    const Report r = CompareImages(runs[0], nan, tol);
    EXPECT_FALSE(r.pass);
    EXPECT_EQ(r.channels[0].metrics.nonFinite, 1u);

    // The same pixel non-finite in both is not a difference.
    Image base = runs[0];
    Ch(base, "R").data[1000] = std::nanf("");
    EXPECT_TRUE(CompareImages(base, nan, tol).pass);
}

TEST(Golden, StructuralMismatchesAreReported)
{
    const std::vector<Image> runs = NoiseRuns(kMinNoiseRuns, kMeasuredNoise);
    const ToleranceSet tol = DeriveTolerances(runs);
    Image small = runs[0];
    small.width = 64;
    EXPECT_FALSE(CompareImages(runs[0], small, tol).pass);

    // A channel shorter than width x height is a failure, not an all-zero match.
    Image truncated = runs[0];
    Ch(truncated, "closestR.Z").data.resize(100);
    const Report t = CompareImages(runs[0], truncated, tol);
    EXPECT_FALSE(t.pass);
    ASSERT_FALSE(t.problems.empty());
    EXPECT_NE(t.problems[0].find("closestR.Z"), std::string::npos);

    Image missing = runs[0];
    missing.channels.pop_back();
    const Report r = CompareImages(runs[0], missing, tol);
    EXPECT_FALSE(r.pass);
    ASSERT_FALSE(r.problems.empty());
    EXPECT_NE(r.problems[0].find("hit.id"), std::string::npos);
}

TEST(Golden, ChannelKindFromName)
{
    EXPECT_EQ(KindForChannel("R", false, false), ChannelKind::Hdr);           // half colour
    EXPECT_EQ(KindForChannel("escapeDir.Y", false, true), ChannelKind::Float);
    EXPECT_EQ(KindForChannel("closestR.Z", false, true), ChannelKind::Float);
    // Ids and counts are float32 in the data part and still compare as equal or not.
    EXPECT_EQ(KindForChannel("hit.id", false, true), ChannelKind::Count);
    EXPECT_EQ(KindForChannel("hit.maxed", false, true), ChannelKind::Count);
    EXPECT_EQ(KindForChannel("samples.count", false, true), ChannelKind::Count);
    EXPECT_EQ(KindForChannel("steps.count", false, true), ChannelKind::Statistic);
    EXPECT_EQ(KindForChannel("stepCount.Y", true, false), ChannelKind::Statistic);  // the old name
    EXPECT_EQ(KindForChannel("anything", true, false), ChannelKind::Count);   // stored uint
}

TEST(Golden, ToleranceJsonRoundTrips)
{
    const std::vector<Image> runs = NoiseRuns(kMinNoiseRuns, kMeasuredNoise);
    ToleranceSet t = DeriveTolerances(runs, 5.0);
    t.device = "test device";
    ToleranceSet back;
    std::string err;
    ASSERT_TRUE(ToleranceFromJson(ToleranceToJson(t), back, &err)) << err;
    EXPECT_EQ(back.margin, 5.0);
    EXPECT_EQ(back.runs, t.runs);
    EXPECT_EQ(back.device, "test device");
    ASSERT_EQ(back.channels.size(), t.channels.size());
    for (std::size_t i = 0; i < t.channels.size(); ++i)
    {
        EXPECT_EQ(back.channels[i].name, t.channels[i].name);
        EXPECT_EQ(back.channels[i].kind, t.channels[i].kind);
        EXPECT_EQ(back.channels[i].limit.l1, t.channels[i].limit.l1);
        EXPECT_EQ(back.channels[i].limit.tileGross, t.channels[i].limit.tileGross);
    }
    EXPECT_FALSE(ToleranceFromJson("{\"margin\": 1}", back, &err));
}

TEST(Golden, AnotherDeviceIsASkipNotAFailure)
{
    ToleranceSet t;
    t.device = "GPU A";
    EXPECT_TRUE(DeviceMismatch(t, "GPU A").empty());
    EXPECT_TRUE(DeviceMismatch(t, "").empty());  // unknown: compare
    const std::string why = DeviceMismatch(t, "GPU B");
    EXPECT_NE(why.find("GPU A"), std::string::npos);
    EXPECT_NE(why.find("GPU B"), std::string::npos);
    EXPECT_NE(why.find("bless"), std::string::npos);
    t.device.clear();
    EXPECT_TRUE(DeviceMismatch(t, "GPU B").empty());
}

TEST(Golden, NonFiniteColourIsRefusedAsABaseline)
{
    Image im = MakeImage(SceneColour());
    EXPECT_TRUE(NonFiniteColour(im).empty());
    Ch(im, "closestR.Z").data[3] = std::numeric_limits<float>::infinity();  // data layers are not colour
    EXPECT_TRUE(NonFiniteColour(im).empty());
    Ch(im, "R").data[static_cast<std::size_t>(2) * kW + 5] = std::nanf("");
    const std::string why = NonFiniteColour(im);
    EXPECT_NE(why.find("R"), std::string::npos);
    EXPECT_NE(why.find("(5, 2)"), std::string::npos);
}
