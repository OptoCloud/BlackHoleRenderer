// Effect system: drivers, responses, one-time events and ResolvePostFrame.
#include "PostProcessBackend/CpuPostProcessBackend.h"
#include "PostProcessCore/LensCrack.h"
#include "PostProcessCore/LensFlareModel.h"
#include "PostProcessCore/PostEffects.h"
#include "PostProcessCore/PostFrameBuilders.h"
#include "PostProcessCore/PostKernels.h"
#include "PostProcessCore/PostSettingsJson.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

using namespace bhr;
using namespace bhr::post;

namespace {

PostDriverSample Sample(double rad, double tidal, double thermal)
{
    PostDriverSample s;
    s.v[static_cast<int>(PostDriverBase::Radiation)] = rad;
    s.v[static_cast<int>(PostDriverBase::Tidal)]     = tidal;
    s.v[static_cast<int>(PostDriverBase::Thermal)]   = thermal;
    return s;
}

// A small HDR test card: gradient, a few bright spots (so bloom, cracks and hits show).
std::vector<Half4> TestCard(int w, int h)
{
    std::vector<Half4> px(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            Vec3 c(0.05f + 0.5f * x / w, 0.1f + 0.3f * y / h, 0.2f);
            if ((x - w / 3) * (x - w / 3) + (y - h / 2) * (y - h / 2) < 9) c = Vec3(40.0f, 30.0f, 20.0f);
            if (x > 2 * w / 3 && x < 2 * w / 3 + 4 && y > h / 4 && y < 3 * h / 4) c = Vec3(6.0f);
            px[static_cast<size_t>(y) * w + x] = geo::ToHalf4(c, 1.0f);
        }
    return px;
}

std::vector<Half4> Grade(const PostProcessSettings& s, int w, int h)
{
    CpuPostProcessBackend be;
    EXPECT_TRUE(be.Init(static_cast<uint32_t>(w), static_cast<uint32_t>(h)));
    const std::vector<Half4> in = TestCard(w, h);
    std::memcpy(be.InputBuffer(), in.data(), in.size() * sizeof(Half4));
    be.Grade(s);
    return std::vector<Half4>(be.OutputBuffer(), be.OutputBuffer() + in.size());
}

bool SameBits(const std::vector<Half4>& a, const std::vector<Half4>& b)
{
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(Half4)) == 0;
}

} // namespace

// ---------------------------------------------------------------------------
// Responses
// ---------------------------------------------------------------------------
TEST(PostEffects, ResponseCurves)
{
    PostDriverFrame d;
    d.v[kDriverRadiation] = 0.8f;
    d.v[kDriverThermal]   = 0.3f;
    d.v[kDriverOne]       = 1.0f;

    PostResponse r = PostResponseOf(kDriverRadiation);
    EXPECT_EQ(EvalPostResponse(r, d), 0.8f);                       // identity: exact

    r.term[0].threshold = 0.5f;
    EXPECT_FLOAT_EQ(EvalPostResponse(r, d), 0.3f);                 // max(x - threshold, 0)
    r.term[0].threshold = 0.9f;
    EXPECT_EQ(EvalPostResponse(r, d), 0.0f);                       // below threshold
    r.term[0].threshold = 0.0f;
    r.term[0].exponent  = 2.0f;
    EXPECT_FLOAT_EQ(EvalPostResponse(r, d), 0.64f);                // curve
    r.term[0].exponent  = 1.0f;
    r.term[0].weight    = -0.5f;
    EXPECT_FLOAT_EQ(EvalPostResponse(r, d), -0.4f);                // negative weight (resolve clamps at 0)

    PostResponse two;
    two.count = 2;
    two.term[0].driver = kDriverRadiation;
    two.term[1].driver = kDriverThermal; two.term[1].weight = 2.0f;
    EXPECT_FLOAT_EQ(EvalPostResponse(two, d), 0.8f + 0.6f);        // sum
    two.combine = PostCombine::Max;
    EXPECT_FLOAT_EQ(EvalPostResponse(two, d), 0.8f);
    two.combine = PostCombine::Product;
    EXPECT_FLOAT_EQ(EvalPostResponse(two, d), 0.8f * 0.6f);        // gate: both needed
    two.count = 0;
    EXPECT_EQ(EvalPostResponse(two, d), 0.0f);                     // no terms: off
}

TEST(PostEffects, StrengthIsMaxTimesResponse)
{
    PostProcessSettings a;
    a.grainEnable = true; a.grainStrength = 0.2f;
    a.fxResponse[static_cast<int>(PostEffect::Grain)] = PostResponseOf(kDriverThermal);
    a.radiationMax = 0.5f;
    a.thermalEnable = false;
    const PostFrameInput in = PostFrameAlone(Sample(0.6, 0.0, 0.25), a);
    const PostProcessSettings s = ResolvePostFrame(a, in);
    EXPECT_FLOAT_EQ(s.grainStrength, 0.2f * 0.25f);
    EXPECT_FLOAT_EQ(s.stressRadiation, 0.5f * 0.6f);
    EXPECT_EQ(s.stressThermal, 0.0f);                              // disabled
    // Static effects follow "one": the authored strength, bit for bit.
    EXPECT_EQ(s.bloomIntensity, a.bloomIntensity);
    EXPECT_EQ(s.diffractionStrength, a.diffractionStrength);
}

// ---------------------------------------------------------------------------
// Defaults reproduce the grade from before the effect system: the old flags set the strengths directly, the new
// path sets the drivers and resolves. Same settings bit for bit where it matters, and the
// same pixels.
// ---------------------------------------------------------------------------
TEST(PostEffects, DefaultsReproduceTheOldFlagsBitForBit)
{
    const int w = 128, h = 72;
    struct Case { float rad, tidal, thermal, dose, peak; PostProcessSettings::GlitchStyle style; };
    const Case cases[] = {
        {0.0f,  0.0f,  0.0f,  -1.0f, -1.0f, PostProcessSettings::GlitchStyle::Physical},
        {0.35f, 0.2f,  0.4f,  -1.0f, -1.0f, PostProcessSettings::GlitchStyle::Physical},
        {0.3074f, 0.9612f, 0.21f, 2.75f, 1.1f, PostProcessSettings::GlitchStyle::Camera},
        {0.5f,  0.95f, 0.6f,  -1.0f, -1.0f, PostProcessSettings::GlitchStyle::Camera},
        {0.7f,  0.4f,  0.9f,  -1.0f, -1.0f, PostProcessSettings::GlitchStyle::Classic},
    };
    for (const Case& c : cases)
    {
        PostProcessSettings base;
        base.tonemap = TonemapOperator::ACES; base.exposureEV = -1.5f;
        base.grainEnable = true; base.grainStrength = 0.02f; base.stressSeed = 5u; base.frameIndex = 17u;
        base.glitchStyle = c.style; base.lateralCA = 0.6f; base.vignette = 0.35f;
        base.tidalAxisEnable = true; base.tidalAxisAngle = 0.7f;

        PostProcessSettings old = base;              // what the old CLI flags set
        old.stressRadiation = c.rad; old.stressTidalCA = c.tidal; old.stressThermal = c.thermal;
        old.stressDose = c.dose; old.stressTidalPeak = c.peak;

        float pin[kPostDriverCount];
        for (float& p : pin) p = NAN;
        if (c.dose >= 0.0f) pin[kDriverDose] = c.dose;
        if (c.peak >= 0.0f) pin[kDriverTidalPeak] = c.peak;
        const PostProcessSettings now =
            ResolvePostFrame(base, PostFrameAlone(Sample(c.rad, c.tidal, c.thermal), base, 17u, 0.0, pin));

        EXPECT_EQ(now.stressRadiation, old.stressRadiation);
        EXPECT_EQ(now.stressTidalCA, old.stressTidalCA);
        EXPECT_EQ(now.stressThermal, old.stressThermal);
        EXPECT_EQ(LinkStrength(now), LinkStrength(old));
        EXPECT_EQ(CamDose(now), CamDose(old));
        EXPECT_EQ(LensCracksOpen(now), LensCracksOpen(old));
        EXPECT_EQ(LensCrackKey(now, w, h), LensCrackKey(old, w, h));
        EXPECT_TRUE(SameBits(Grade(now, w, h), Grade(old, w, h))) << "rad " << c.rad << " tidal " << c.tidal;
    }
}

// ---------------------------------------------------------------------------
// History: any frame graded alone from the track equals the same frame of a sequence pass.
// ---------------------------------------------------------------------------
TEST(PostEffects, SingleFrameEqualsSequenceFrame)
{
    PostDriverTrack track;
    track.fps = 24.0;
    for (int i = 0; i < 120; ++i)
    {
        PostDriverSample s = Sample(0.5 + 0.5 * std::sin(i * 0.1), 1.3 * i / 119.0, 0.01 * i);
        s.axis = i % 7 == 0 ? PostAxis::Radial : PostAxis::Screen;
        s.axisRad = 0.02 * i - 1.0;
        track.frames.push_back(s);
    }
    PostProcessSettings a;
    a.glitchStyle = PostProcessSettings::GlitchStyle::Camera;
    PostSequence seq(track.fps);
    for (uint32_t i = 0; i < track.frames.size(); ++i)
    {
        const PostFrameInput inSeq = seq.Step(track.frames[i], a);
        if (i % 13 != 0 && i != 119) continue;
        const PostFrameInput alone = PostFrameInSequence(track, a, i);
        EXPECT_EQ(alone.drivers.v, inSeq.drivers.v) << "frame " << i;
        EXPECT_EQ(alone.events, inSeq.events) << "frame " << i;
        EXPECT_TRUE(ResolvePostFrame(a, alone) == ResolvePostFrame(a, inSeq)) << "frame " << i;
    }
    // History is right: dose = sum radiation / fps (as the old finish scripts integrated),
    // the peak never falls.
    const PostFrameInput last = PostFrameInSequence(track, a, 119);
    double dose = 0.0;
    for (const PostDriverSample& s : track.frames) dose += s.v[static_cast<int>(PostDriverBase::Radiation)] / 24.0;
    EXPECT_EQ(last.drivers[kDriverDose], static_cast<float>(dose));
    EXPECT_EQ(last.drivers[kDriverTidalPeak], static_cast<float>(1.3));
    EXPECT_FLOAT_EQ(static_cast<float>(last.drivers.time), 119.0f / 24.0f);
    // Past the end the last sample repeats (history keeps integrating).
    EXPECT_GT(PostFrameInSequence(track, a, 130).drivers[kDriverDose], last.drivers[kDriverDose]);
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------
TEST(PostEffects, FractureFiresByThresholdAndPersists)
{
    PostDriverTrack track;
    const double tidal[] = {0.2, 0.5, 0.85, 0.93, 0.5, 0.0, 0.97, 0.3, 1.25, 0.1};
    for (int i = 0; i < 10; ++i)
    {
        PostDriverSample s = Sample(0.2, tidal[i], 0.1);
        s.axis = PostAxis::Screen;
        s.axisRad = 0.1 * i;
        track.frames.push_back(s);
    }
    PostProcessSettings a;
    a.glitchStyle = PostProcessSettings::GlitchStyle::Camera;
    for (uint32_t i = 0; i < 10; ++i)
    {
        const PostFrameInput in = PostFrameInSequence(track, a, i);
        const PostEventState& f = in.events[0];
        const PostProcessSettings s = ResolvePostFrame(a, in);
        EXPECT_EQ(f.fired, i >= 3) << i;
        const int expect = i < 3 ? 0 : (i < 6 ? 1 : (i < 8 ? 2 : 4));   // 0.93 > .90; 0.97 > .96; 1.25 > 1.08, 1.20
        EXPECT_EQ(s.crackCount, expect) << i;
        if (i >= 3)
        {
            EXPECT_EQ(f.frame, 3u);
            EXPECT_NEAR(s.fractureAxis[0], 0.3f, 1e-4f);      // the axis of the firing frame, kept
        }
        if (i >= 6) EXPECT_NEAR(s.fractureAxis[1], 0.6f, 1e-4f);
        if (i >= 8) { EXPECT_NEAR(s.fractureAxis[2], 0.8f, 1e-4f); EXPECT_NEAR(s.fractureAxis[3], 0.8f, 1e-4f); }
    }
    // The crack stays open (and keeps its geometry) when the stress is gone.
    const PostProcessSettings s9 = ResolvePostFrame(a, PostFrameInSequence(track, a, 9));
    PostProcessSettings s9b = s9;
    s9b.tidalAxisAngle += 1.0f;                                 // the current axis no longer matters
    EXPECT_EQ(LensCrackKey(s9, 320, 180), LensCrackKey(s9b, 320, 180));
    EXPECT_NE(LensCrackKey(s9, 320, 180), 0u);
}

TEST(PostEffects, FractureFiresByTimeAndPersists)
{
    PostDriverTrack track;
    track.fps = 10.0;
    for (int i = 0; i < 40; ++i)
    {
        PostDriverSample s = Sample(0.1, 0.3, 0.1);       // never reaches a crack threshold
        s.axis = i < 25 ? PostAxis::Screen : PostAxis::Radial;
        s.axisRad = 1.0;
        track.frames.push_back(s);
    }
    PostProcessSettings a;
    a.glitchStyle = PostProcessSettings::GlitchStyle::Camera;
    PostEvent& ev = a.events[static_cast<int>(PostEventKind::LensFracture)];
    ev.trigger = PostTrigger::Time;
    ev.time    = 2.05f;                                  // first frame at or after: frame 21 (2.1 s)
    ev.initial = 2;
    for (uint32_t i = 0; i < 40; ++i)
    {
        const PostProcessSettings s = ResolvePostFrame(a, PostFrameInSequence(track, a, i));
        EXPECT_EQ(s.crackCount, i >= 21 ? 2 : 0) << i;
        if (i >= 21)
        {
            EXPECT_NEAR(s.fractureAxis[0], 1.0f, 1e-4f);  // recorded at frame 21, kept after the axis turned radial
            EXPECT_NEAR(s.fractureAxis[1], 1.0f, 1e-4f);
        }
    }
    // A disabled event, or a disabled crack effect: no cracks.
    PostProcessSettings off = a;
    off.events[0].enable = false;
    EXPECT_EQ(ResolvePostFrame(off, PostFrameInSequence(track, off, 30)).crackCount, 0);
    off = a;
    off.crackEnable = false;
    EXPECT_EQ(ResolvePostFrame(off, PostFrameInSequence(track, off, 30)).crackCount, 0);
}

TEST(PostEffects, FractureAxisKeepsTheOldScriptResolution)
{
    // The older grading script recorded '%.3f' degrees, parsed by strtof and converted in float.
    PostDriverTrack track;
    PostDriverSample s = Sample(0.0, 1.0, 0.0);
    s.axis = PostAxis::Screen;
    s.axisRad = 0.123456789;
    track.frames.push_back(s);
    PostProcessSettings a;
    const PostEventState f = PostFrameInSequence(track, a, 0).events[0];
    ASSERT_TRUE(f.fired);
    EXPECT_EQ(f.axisDeg[0], std::strtof("7.074", nullptr));
    EXPECT_EQ(f.axis[0], std::strtof("7.074", nullptr) * 3.14159265358979f / 180.0f);
}

// ---------------------------------------------------------------------------
// Telemetry and files
// ---------------------------------------------------------------------------
TEST(PostEffects, TelemetryMapping)
{
    PostTelemetry t;
    t.flux_Wm2 = 1e5; t.tidal_g = 1.0; t.temperatureK = 415.0; t.properAccel_g = 10.0; t.speedLocal = 0.3;
    t.hasAxis = true; t.tidalAxis[0] = 0.0; t.tidalAxis[1] = 1.0; t.tidalAxis[2] = 0.0;
    t.hasBasis = true;
    const PostDriverMapping m;
    const PostDriverSample s = PostSampleFromTelemetry(t, m);
    EXPECT_EQ(s.v[static_cast<int>(PostDriverBase::Radiation)], std::clamp(std::log10(1e5 / 1361.0) / std::log10(1e7 / 1361.0), 0.0, 1.5));
    EXPECT_DOUBLE_EQ(s.v[static_cast<int>(PostDriverBase::Tidal)], 2.0 / 3.0);
    EXPECT_DOUBLE_EQ(s.v[static_cast<int>(PostDriverBase::Thermal)], 0.5);
    EXPECT_DOUBLE_EQ(s.v[static_cast<int>(PostDriverBase::GLoad)], 0.5);
    EXPECT_DOUBLE_EQ(s.v[static_cast<int>(PostDriverBase::Speed)], 0.3);
    EXPECT_EQ(s.axis, PostAxis::Screen);
    EXPECT_DOUBLE_EQ(s.axisRad, std::atan2(1.0, 0.0));
    t.tidalAxis[1] = 0.0; t.tidalAxis[2] = 1.0;            // along the view
    EXPECT_EQ(PostSampleFromTelemetry(t, m).axis, PostAxis::Radial);

    const nlohmann::json hdr = {{"camera", {{"basisRight", {1, 0, 0}}, {"basisUp", {0, 1, 0}}}},
                                {"telemetry", {{"tidal_g", 1.0}, {"tidalAxis", {1, 0, 0}}}}};
    PostTelemetry h;
    ASSERT_TRUE(PostTelemetryFromHeader(hdr, h));
    EXPECT_TRUE(h.hasAxis && h.hasBasis);
    EXPECT_EQ(h.tidal_g, 1.0);
    EXPECT_TRUE(std::isnan(h.flux_Wm2));
}

TEST(PostEffects, DriversFileRoundTripAndArt)
{
    PostDriverTrack t;
    t.fps = 30.0;
    PostDriverSample a = Sample(0.25, 0.5, 0.125);
    a.axis = PostAxis::Screen; a.axisRad = -0.75;
    PostDriverSample b = Sample(1.0, 0.0, 0.0);
    b.axis = PostAxis::Radial;
    t.frames = {a, b, PostDriverSample{}};
    PostDriverTrack back;
    ASSERT_TRUE(PostDriverTrackFromJson(nlohmann::json::parse(PostDriverTrackToJson(t).dump()), back));
    EXPECT_EQ(back.fps, 30.0);
    EXPECT_EQ(back.frames, t.frames);

    // The flyby_stress.json form: a bare array, tidalCA = tidal, extra keys ignored.
    const nlohmann::json art = nlohmann::json::array({{{"t", 0.0}, {"radiation", 0.3074}, {"tidalCA", 0.5}, {"crazy", 0.0}},
                                                      {{"radiation", 0.4}}});
    PostDriverTrack bare;
    ASSERT_TRUE(PostDriverTrackFromJson(art, bare));
    ASSERT_EQ(bare.frames.size(), 2u);
    EXPECT_EQ(bare.frames[0].v[static_cast<int>(PostDriverBase::Tidal)], 0.5);
    ASSERT_TRUE(MergePostDriverArt(t, art));
    EXPECT_EQ(t.frames[0].v[static_cast<int>(PostDriverBase::Radiation)], 0.3074);
    EXPECT_EQ(t.frames[0].v[static_cast<int>(PostDriverBase::Thermal)], 0.125);   // not in the art: kept
    EXPECT_EQ(t.frames[0].axis, PostAxis::Screen);                                 // kept
    EXPECT_EQ(t.frames[2].v[static_cast<int>(PostDriverBase::Radiation)], 0.4);   // past the art's end: its last frame
    EXPECT_FALSE(PostDriverTrackFromJson(nlohmann::json{{"x", 1}}, back));
}

TEST(PostEffects, SettingsJsonRoundTripAndOldFiles)
{
    PostProcessSettings a;
    a.radiationMax = 0.7f; a.linkEnable = false; a.vignetteEnable = false; a.crackEnable = false;
    a.driverMapping.fluxHi = 5e6;
    PostResponse& r = a.fxResponse[static_cast<int>(PostEffect::Grain)];
    r.combine = PostCombine::Product; r.count = 2;
    r.term[0] = {kDriverThermal, 0.5f, 0.1f, 2.0f};
    r.term[1] = {kDriverDose, 2.0f, 0.0f, 0.5f};
    PostEvent& e = a.events[static_cast<int>(PostEventKind::LensFracture)];
    e.trigger = PostTrigger::Time; e.time = 12.5f; e.initial = 3; e.severity = kDriverTidal;
    PostProcessSettings b;
    PostSettingsFromJson(nlohmann::json::parse(PostSettingsToJson(a).dump()), b);
    EXPECT_TRUE(a == b);

    // A file from before the effect system: per-frame stress keys are ignored, everything new has its default.
    const nlohmann::json old = {{"stressRadiation", 0.4}, {"stressLink", -1.0}, {"grainEnable", true},
                                {"grainStrength", 0.03}, {"lateralCA", 0.6}};
    PostProcessSettings c;
    PostSettingsFromJson(old, c);
    EXPECT_EQ(c.stressRadiation, PostProcessSettings{}.stressRadiation);
    EXPECT_TRUE(c.lateralCAEnable);
    EXPECT_FLOAT_EQ(c.lateralCA, 0.6f);
    EXPECT_TRUE(c.fxResponse == DefaultPostResponses());
    EXPECT_TRUE(c.events == DefaultPostEvents());

    // Bad entries are skipped, not thrown.
    PostProcessSettings d;
    EXPECT_NO_THROW(PostSettingsFromJson(nlohmann::json{{"fxResponse", {{"grain", {{"terms", {{{"driver", "nope"}}, 3}}}},
                                                                         {"unknown", 1}}},
                                                         {"events", {{"lensFracture", {{"trigger", 4}}}}}}, d));
    EXPECT_EQ(d.fxResponse[static_cast<int>(PostEffect::Grain)].count, 1);
    EXPECT_EQ(d.fxResponse[static_cast<int>(PostEffect::Grain)].term[0].driver, kDriverOne);
}

TEST(PostEffects, DriverNames)
{
    for (uint8_t id = 0; id < kPostDriverCount; ++id)
    {
        uint8_t back = 255;
        ASSERT_TRUE(PostDriverFromName(PostDriverName(id), back)) << PostDriverName(id);
        EXPECT_EQ(back, id);
    }
    uint8_t id = 0;
    ASSERT_TRUE(PostDriverFromName("dose", id));
    EXPECT_EQ(PostDriverName(id), "radiation.int");
    for (int e = 0; e < kPostEffectCount; ++e)
    {
        PostEffect back;
        ASSERT_TRUE(PostEffectFromName(PostEffectInfoOf(static_cast<PostEffect>(e)).key, back));
        EXPECT_EQ(static_cast<int>(back), e);
    }
}

// ---------------------------------------------------------------------------
// Bloom pyramid geometry (Shaders/Post/PostBloom.hlsli, the CPU and GPU post chains).
// ---------------------------------------------------------------------------
namespace {

// The bloom pyramid of one frame, run with the shared kernels as CpuPostProcessBackend does,
// then BloomGlow back at full resolution. Threshold 0: every texel blooms.
std::vector<Vec3> BloomOf(const std::vector<Half4>& src, int w, int h)
{
    std::vector<std::vector<Half4>> lv(kBloomLevels);
    std::array<int, kBloomLevels> lw{}, lh{};
    for (int l = 0; l < kBloomLevels; ++l)
    {
        lw[l] = static_cast<int>(BloomMipDim(static_cast<uint32_t>(w), l));
        lh[l] = static_cast<int>(BloomMipDim(static_cast<uint32_t>(h), l));
        lv[l].resize(static_cast<size_t>(lw[l]) * lh[l]);
        for (int y = 0; y < lh[l]; ++y)
            for (int x = 0; x < lw[l]; ++x)
                lv[l][static_cast<size_t>(y) * lw[l] + x] = geo::ToHalf4(
                    l == 0 ? BloomBrightDownsamplePixel(src.data(), w, h, x, y, 1.0f, 0.0f, 0.0f)
                           : BloomDownsamplePixel(lv[l - 1].data(), lw[l - 1], lh[l - 1], x, y), 1.0f);
    }
    for (int c = kBloomLevels - 1; c >= 1; --c)
    {
        std::vector<Half4> next = lv[c - 1];
        for (int y = 0; y < lh[c - 1]; ++y)
            for (int x = 0; x < lw[c - 1]; ++x)
            {
                const size_t i = static_cast<size_t>(y) * lw[c - 1] + x;
                next[i] = geo::ToHalf4(BloomUpsamplePixel(lv[c].data(), lw[c], lh[c], Vec3(LoadHalf4(lv[c - 1].data(), x, y, lw[c - 1])),
                                                          lw[c - 1], lh[c - 1], x, y, 1.0f), 1.0f);
            }
        lv[c - 1].swap(next);
    }
    std::vector<Vec3> out(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            out[static_cast<size_t>(y) * w + x] = BloomGlow(lv[0].data(), lw[0], lh[0], x, y, w, h);
    return out;
}

std::vector<Half4> PointImage(int w, int h, int px, int py, float v)
{
    std::vector<Half4> img(static_cast<size_t>(w) * h, geo::ToHalf4(Vec3(0.0f), 1.0f));
    img[static_cast<size_t>(py) * w + px] = geo::ToHalf4(Vec3(v), 1.0f);
    return img;
}

} // namespace

// Exposure belongs to every tap before thresholding and Karis weighting.
// Scaling a half-exact impulse by a power of two commutes exactly with the
// bilinear reads. Compare the full footprint, including the centre group.
TEST(PostBloom, ExposureMatchesScalingTheSource)
{
    constexpr int size = 16;
    const auto source = PointImage(size, size, 8, 8, 8.0f);
    for (float exposure : {0.25f, 4.0f})
    {
        const auto scaled = PointImage(size, size, 8, 8, 8.0f * exposure);
        for (int y = 0; y < size / 2; ++y)
            for (int x = 0; x < size / 2; ++x)
            {
                const auto sample = [&](const auto& img, float gain) {
                    return BloomBrightDownsamplePixel(img.data(), size, size, x, y, gain, 0.25f, 0.1f);
                };
                EXPECT_FLOAT_EQ(sample(source, exposure).x, sample(scaled, 1.0f).x) << x << ", " << y;
            }
    }
}

// Each half-resolution texel covers a 2 x 2 block of the source, centred at 2 d + 0.5 in source
// texel coordinates (the bilinear helper reads integer positions as texel centres). The 13-tap box
// then gives every source texel the same total weight, 1/4, so one bright texel carries the same
// energy into the level whatever its parity: exact in float (weights are powers of two).
TEST(PostBloom, DownsampleEnergyDoesNotDependOnPixelParity)
{
    const int w = 32, h = 32;
    double first = 0.0;
    for (int py : {16, 17})
        for (int px : {16, 17})
        {
            const auto img = PointImage(w, h, px, py, 1.0f);
            double sum = 0.0, sumBright = 0.0;
            for (int y = 0; y < h / 2; ++y)
                for (int x = 0; x < w / 2; ++x)
                {
                    const Vec3 v = BloomDownsamplePixel(img.data(), w, h, x, y);
                    sum += v.x;
                    sumBright += BloomBrightDownsamplePixel(img.data(), w, h, x, y, 1.0f, 0.0f, 0.0f).x;
                }
            EXPECT_DOUBLE_EQ(4.0 * sum, 1.0) << "texel " << px << ", " << py;
            // The Karis weights make level 0 nonlinear, but the four parities are mirror images of
            // each other: the same energy to float rounding.
            if (px == 16 && py == 16) first = sumBright;
            EXPECT_NEAR(sumBright, first, 1e-6 * first) << "bright pass, texel " << px << ", " << py;
        }
}

// The full pyramid (five levels down, back up, glow at full resolution) keeps a point's halo on
// the point: its centroid within a quarter pixel (the half-texel offset moved it down-right by a
// growing amount per level).
TEST(PostBloom, PyramidHaloStaysCentredOnItsSource)
{
    const int w = 512, h = 512, px = 256, py = 256;
    const auto glow = BloomOf(PointImage(w, h, px, py, 1000.0f), w, h);
    double sw = 0.0, sx = 0.0, sy = 0.0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const double v = glow[static_cast<size_t>(y) * w + x].x;
            sw += v; sx += v * x; sy += v * y;
        }
    ASSERT_GT(sw, 0.0);
    EXPECT_NEAR(sx / sw, px, 0.25);
    EXPECT_NEAR(sy / sw, py, 0.25);
}

TEST(PostBloom, NonfiniteInputAndAccumulationStayInHalfRange)
{
    constexpr float inf = std::numeric_limits<float>::infinity();
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    for (float value : {inf, nan})
    {
        const auto glow = BloomOf(PointImage(64, 64, 32, 32, value), 64, 64);
        for (const auto& pixel : glow)
            for (int channel = 0; channel < 3; ++channel)
                ASSERT_TRUE(std::isfinite(pixel[channel]));
    }

    // A uniform field keeps its value on the way down but doubles on the first upsample.
    const std::vector<Half4> white(64 * 64, geo::ToHalf4(Vec3(40000.0f), 1.0f));
    for (const auto& pixel : BloomOf(white, 64, 64))
        ASSERT_EQ(pixel.x, 65504.0f);

    const Vec3 invalid(inf, nan, -inf);
    EXPECT_EQ(TonemapReinhard(Vec3(-1.0f)).x, 0.0f);
    for (float h : {1.0f, 4.0f})
    {
        const auto mapped = TonemapReinhardH(invalid, h);
        EXPECT_FLOAT_EQ(mapped.x, 65504.0f / (1.0f + 65504.0f / h));
        EXPECT_EQ(mapped.y, 0.0f);
        EXPECT_EQ(mapped.z, 0.0f);
    }
}

TEST(LensFlareEmitters, PrimaryFluxUsesExposedRec709Luminance)
{
    // At +1 EV the single-pixel source has radiance 16. The threshold
    // removes one luminance unit before the residual is integrated.
    constexpr int side = 16;
    constexpr std::array weights{0.2126f, 0.7152f, 0.0722f};
    PostProcessSettings s;
    s.autoSourcesEnable = true;
    s.maxAutoSources = 1;
    s.exposureEV = 1.0f;
    s.sourceThreshold = 1.0f;
    s.flareLightCount = 1;
    for (int channel = 0; channel < 3; ++channel)
    {
        Vec3 primary(0.0f);
        primary[channel] = 8.0f;
        s.flareLightColor[0] = primary;
        std::vector<Half4> img(side * side, geo::ToHalf4(Vec3(0.0f), 1.0f));
        StoreHalf4(img.data(), 8, 8, side, primary, 1.0f);
        std::array<FlareEmitter, 2> emitters{};
        ASSERT_EQ(ExtractFlareEmitters(img.data(), side, side, s, emitters.data(), 2), 2);
        const float lum = 16.0f * weights[channel];
        // Allow roundoff through the threshold ratio and RGB rescaling.
        EXPECT_NEAR(emitters[0].lum, (lum - 1.0f) / (side * side),
                    8.0f * std::numeric_limits<float>::epsilon() * lum / (side * side));
        EXPECT_FLOAT_EQ(emitters[1].lum, lum * kFlarePointLightArea);
        EXPECT_FLOAT_EQ(emitters[0].uv.x, 8.5f / side);
        EXPECT_FLOAT_EQ(emitters[0].radius, 0.0f);
        EXPECT_FLOAT_EQ(emitters[1].radius, 0.0f);
    }
}
