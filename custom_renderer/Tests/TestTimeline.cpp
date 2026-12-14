// Timeline (App/Timeline.h): keyframe interpolation, invariants and JSON persistence.

#include <gtest/gtest.h>

#include "App/Timeline.h"
#include "PostProcessCore/PostSettingsJson.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace bhr {

namespace {

constexpr double kDeg = PI / 180.0;

TimelineKey MakeKey(double t, const DVec3& pos, double yawDeg, double pitchDeg, double fovDeg)
{
    TimelineKey k;
    k.t     = t;
    k.pos   = pos;
    k.yaw   = yawDeg * kDeg;
    k.pitch = pitchDeg * kDeg;
    k.fovY  = fovDeg * kDeg;
    return k;
}

std::string TempPath(const char* name)
{
    return (std::filesystem::temp_directory_path() / name).string();
}

// Signed angle difference a - b wrapped to [-pi, pi].
double AngleDiff(double a, double b)
{
    return std::remainder(a - b, TWO_PI);
}

} // namespace

TEST(Timeline, EmptyReturnsCurrent)
{
    Timeline tl;
    BlackHoleParams cur;
    cur.diskEmission = 7.5f;
    EXPECT_TRUE(tl.Empty());
    EXPECT_EQ(tl.FrameCount(), 0);
    EXPECT_EQ(tl.Duration(), 0.0);
    TimelineSample s = tl.Evaluate(1.0, cur);
    EXPECT_FLOAT_EQ(s.params.diskEmission, 7.5f);
}

TEST(Timeline, AddKeyKeepsSortedAndReplaces)
{
    Timeline tl;
    tl.AddKey(MakeKey(2.0, DVec3(2, 0, 0), 0, 0, 60));
    tl.AddKey(MakeKey(0.0, DVec3(0, 0, 0), 0, 0, 60));
    tl.AddKey(MakeKey(1.0, DVec3(1, 0, 0), 0, 0, 60));
    ASSERT_EQ(tl.keys.size(), 3u);
    EXPECT_EQ(tl.keys[0].t, 0.0);
    EXPECT_EQ(tl.keys[1].t, 1.0);
    EXPECT_EQ(tl.keys[2].t, 2.0);

    tl.AddKey(MakeKey(1.0 + 1e-8, DVec3(5, 0, 0), 0, 0, 60));   // within 1e-6 s: replaces
    ASSERT_EQ(tl.keys.size(), 3u);
    EXPECT_EQ(tl.keys[1].pos.x, 5.0);

    tl.RemoveKey(0);
    ASSERT_EQ(tl.keys.size(), 2u);
    EXPECT_EQ(tl.keys[0].pos.x, 5.0);
    tl.RemoveKey(10);   // out of range: no-op
    EXPECT_EQ(tl.keys.size(), 2u);

    tl.keys[0].t = 3.0;
    tl.SortKeys();
    EXPECT_EQ(tl.keys[0].t, 2.0);
    EXPECT_EQ(tl.keys[1].t, 3.0);
}

TEST(Timeline, KeysAreHitExactly)
{
    for (bool smooth : {true, false}) {
        Timeline tl;
        tl.smooth = smooth;
        TimelineKey a = MakeKey(0.0, DVec3(10, 0, 2), 10, -5, 60);
        TimelineKey b = MakeKey(1.5, DVec3(3, 8, -1), 100, 20, 45);
        TimelineKey c = MakeKey(4.0, DVec3(-6, 2, 5), -120, -30, 70);
        a.params.diskEmission = 1.0f;  a.params.maxSteps = 512;  a.params.sunEnabled = false;
        b.params.diskEmission = 5.0f;  b.params.maxSteps = 2048; b.params.sunEnabled = true;
        c.params.diskEmission = 2.5f;  c.params.maxSteps = 4096; c.params.sunEnabled = false;
        tl.AddKey(a);
        tl.AddKey(b);
        tl.AddKey(c);

        BlackHoleParams cur;
        for (const TimelineKey& k : tl.keys) {
            TimelineSample s = tl.Evaluate(k.t, cur);
            EXPECT_NEAR(s.pos.x, k.pos.x, 1e-12);
            EXPECT_NEAR(s.pos.y, k.pos.y, 1e-12);
            EXPECT_NEAR(s.pos.z, k.pos.z, 1e-12);
            EXPECT_NEAR(AngleDiff(s.yaw, k.yaw), 0.0, 1e-12);
            EXPECT_NEAR(s.pitch, k.pitch, 1e-12);
            EXPECT_NEAR(s.fovY, k.fovY, 1e-12);
            EXPECT_FLOAT_EQ(s.params.diskEmission, k.params.diskEmission);
            EXPECT_EQ(s.params.maxSteps, k.params.maxSteps);
            EXPECT_EQ(s.params.sunEnabled, k.params.sunEnabled);
        }

        // Out of range clamps to the end keys.
        TimelineSample before = tl.Evaluate(-3.0, cur);
        TimelineSample after  = tl.Evaluate(99.0, cur);
        EXPECT_NEAR(before.pos.x, a.pos.x, 1e-12);
        EXPECT_NEAR(after.pos.x,  c.pos.x, 1e-12);
        EXPECT_EQ(after.params.maxSteps, 4096);

        // Stepped field: segment start key's value inside the segment.
        EXPECT_EQ(tl.Evaluate(1.0, cur).params.maxSteps, 512);
        EXPECT_EQ(tl.Evaluate(2.0, cur).params.maxSteps, 2048);
    }
}

TEST(Timeline, SingleKeyReturnsThatKey)
{
    Timeline tl;
    TimelineKey k = MakeKey(2.0, DVec3(1, 2, 3), 30, 10, 50);
    k.params.diskContrast = 0.3f;
    tl.AddKey(k);
    BlackHoleParams cur;
    for (double t : {0.0, 2.0, 5.0}) {
        TimelineSample s = tl.Evaluate(t, cur);
        EXPECT_EQ(s.pos.x, 1.0);
        EXPECT_EQ(s.pos.y, 2.0);
        EXPECT_EQ(s.pos.z, 3.0);
        EXPECT_NEAR(s.yaw, k.yaw, 1e-15);
        EXPECT_NEAR(s.pitch, k.pitch, 1e-15);
        EXPECT_FLOAT_EQ(s.params.diskContrast, 0.3f);
    }
    EXPECT_EQ(tl.Duration(), 2.0);
}

TEST(Timeline, YawTakesTheShortWayAcross180)
{
    for (bool smooth : {true, false}) {
        Timeline tl;
        tl.smooth = smooth;
        tl.AddKey(MakeKey(0.0, DVec3(0), 170, 0, 60));
        tl.AddKey(MakeKey(1.0, DVec3(0), -170, 0, 60));
        BlackHoleParams cur;

        // Halfway is +-180, not 0.
        TimelineSample mid = tl.Evaluate(0.5, cur);
        EXPECT_NEAR(AngleDiff(mid.yaw, PI), 0.0, 1e-9);

        // Every sample stays on the short 20 deg arc from 170 through 180 to 190 (= -170).
        for (int i = 0; i <= 20; ++i) {
            const double t = i / 20.0;
            const double d = AngleDiff(tl.Evaluate(t, cur).yaw, 170.0 * kDeg);
            EXPECT_GE(d, -1e-9) << "t=" << t;
            EXPECT_LE(d, 20.0 * kDeg + 1e-9) << "t=" << t;
        }
        // Output yaw is wrapped to [-pi, pi].
        EXPECT_LE(std::abs(tl.Evaluate(0.7, cur).yaw), PI + 1e-12);
    }
}

TEST(Timeline, RollInterpolatesShortWayAndRoundTrips)
{
    Timeline tl;
    TimelineKey a = MakeKey(0.0, DVec3(0), 0, 0, 60), b = MakeKey(1.0, DVec3(0), 0, 0, 60);
    a.roll = 170.0 * kDeg;
    b.roll = -170.0 * kDeg;
    tl.AddKey(a);
    tl.AddKey(b);
    BlackHoleParams cur;
    EXPECT_NEAR(AngleDiff(tl.Evaluate(0.5, cur).roll, PI), 0.0, 1e-9);   // through 180, not 0

    const std::string path = (std::filesystem::temp_directory_path() / "bhr_timeline_roll.json").string();
    std::string err;
    ASSERT_TRUE(tl.Save(path, err)) << err;
    Timeline back;
    ASSERT_TRUE(back.Load(path, cur, err)) << err;
    ASSERT_EQ(back.keys.size(), 2u);
    EXPECT_DOUBLE_EQ(back.keys[0].roll, a.roll);
    EXPECT_DOUBLE_EQ(back.keys[1].roll, b.roll);
    std::filesystem::remove(path);
}

TEST(Timeline, ParamsDoNotOvershoot)
{
    Timeline tl;
    tl.smooth = true;
    const double times[] = {0.0, 0.4, 3.0, 3.2, 6.0};
    const float  vals[]  = {1.0f, 10.0f, 10.5f, 0.5f, 8.0f};
    for (int i = 0; i < 5; ++i) {
        TimelineKey k = MakeKey(times[i], DVec3(0), 0, 0, 60);
        k.params.diskEmission = vals[i];
        k.params.sunAzimuthDeg = 170.0f + 10.0f * static_cast<float>(i);   // crosses 180
        if (k.params.sunAzimuthDeg > 180.0f) k.params.sunAzimuthDeg -= 360.0f;
        tl.AddKey(k);
    }
    BlackHoleParams cur;
    for (int s = 0; s <= 600; ++s) {
        const double t = s * 0.01;
        size_t i = 0;
        while (i + 2 < tl.keys.size() && t >= tl.keys[i + 1].t) ++i;
        const float lo = std::min(tl.keys[i].params.diskEmission, tl.keys[i + 1].params.diskEmission);
        const float hi = std::max(tl.keys[i].params.diskEmission, tl.keys[i + 1].params.diskEmission);
        TimelineSample smp = tl.Evaluate(t, cur);
        EXPECT_GE(smp.params.diskEmission, lo) << "t=" << t;
        EXPECT_LE(smp.params.diskEmission, hi) << "t=" << t;
        EXPECT_GE(smp.params.sunAzimuthDeg, -180.0f) << "t=" << t;
        EXPECT_LE(smp.params.sunAzimuthDeg,  180.0f) << "t=" << t;
    }
    // Azimuth goes the short way: between keys at 170 and 180 the value never sweeps through 0.
    const float az = tl.Evaluate(0.2, cur).params.sunAzimuthDeg;
    EXPECT_TRUE(az >= 170.0f - 1e-3f || az <= -170.0f) << az;
}

TEST(Timeline, PitchIsClamped)
{
    const double lim = 89.0 * kDeg;
    {
        Timeline tl;
        tl.AddKey(MakeKey(0.0, DVec3(0), 0, 95, 60));   // a key beyond the limit
        EXPECT_NEAR(tl.Evaluate(0.0, BlackHoleParams{}).pitch, lim, 1e-12);
    }
    {
        // Rising into 89 deg then flat: the Hermite overshoots past 89 between keys 1 and 2.
        Timeline tl;
        tl.AddKey(MakeKey(0.0, DVec3(0), 0, 0, 60));
        tl.AddKey(MakeKey(1.0, DVec3(0), 0, 89, 60));
        tl.AddKey(MakeKey(2.0, DVec3(0), 0, 89, 60));
        for (int s = 0; s <= 200; ++s) {
            const double p = tl.Evaluate(s * 0.01, BlackHoleParams{}).pitch;
            EXPECT_LE(p,  lim + 1e-12);
            EXPECT_GE(p, -lim - 1e-12);
        }
    }
}

TEST(Timeline, InvariantsApplied)
{
    Timeline tl;
    TimelineKey k = MakeKey(0.0, DVec3(0), 0, 0, 60);
    k.params.mass = 1.0;
    k.params.spin = 1.0;               // above the 0.998 Thorne limit
    k.params.diskInnerRadius = 0.5;    // inside the ISCO
    k.params.diskOuterRadius = 1.0;    // below inner + 2
    k.params.objDistanceM = 0.1f;
    k.params.starDistanceM = 0.1f;
    tl.AddKey(k);
    TimelineSample s = tl.Evaluate(0.0, BlackHoleParams{});
    EXPECT_NEAR(s.params.spin, 0.998, 1e-12);
    EXPECT_NEAR(s.params.diskInnerRadius, s.params.IscoRadius(), 1e-12);
    EXPECT_NEAR(s.params.diskOuterRadius, s.params.diskInnerRadius + 2.0, 1e-12);
    const double objMin = 1.5 * s.params.OuterHorizon() / s.params.mass + 1.8 * s.params.objHalfSizeM;
    EXPECT_GE(s.params.objDistanceM, static_cast<float>(objMin));
    EXPECT_GE(s.params.starDistanceM, static_cast<float>(s.params.StarMinDistanceM()));
}

TEST(Timeline, AnimateParamsOffUsesCurrent)
{
    Timeline tl;
    tl.animateParams = false;
    TimelineKey a = MakeKey(0.0, DVec3(0), 0, 0, 60);
    TimelineKey b = MakeKey(1.0, DVec3(1, 0, 0), 0, 0, 60);
    a.params.diskEmission = 1.0f;
    b.params.diskEmission = 9.0f;
    tl.AddKey(a);
    tl.AddKey(b);
    BlackHoleParams cur;
    cur.diskEmission = 4.25f;
    TimelineSample s = tl.Evaluate(0.5, cur);
    EXPECT_FLOAT_EQ(s.params.diskEmission, 4.25f);
    EXPECT_GT(s.pos.x, 0.0);
    EXPECT_LT(s.pos.x, 1.0);
}

TEST(Timeline, FrameCount)
{
    Timeline tl;
    tl.fps = 30.0;
    EXPECT_EQ(tl.FrameCount(), 0);
    tl.AddKey(MakeKey(0.0, DVec3(0), 0, 0, 60));
    EXPECT_EQ(tl.FrameCount(), 1);
    tl.AddKey(MakeKey(2.0, DVec3(0), 0, 0, 60));
    EXPECT_EQ(tl.FrameCount(), 61);
    tl.keys[1].t = 1.0 / 3.0;          // 10 frames of 1/30 s, plus the first
    EXPECT_EQ(tl.FrameCount(), 11);
    tl.fps = 24.0;
    tl.keys[1].t = 0.1;                // 2.4 frames -> floor 2, plus the first
    EXPECT_EQ(tl.FrameCount(), 3);
}

TEST(Timeline, JsonRoundTrip)
{
    Timeline tl;
    tl.fps = 24.0;
    tl.smooth = false;
    tl.animateParams = false;
    TimelineKey a = MakeKey(0.0, DVec3(10.25, -3.5, 2.0), 12.5, -7.25, 55);
    TimelineKey b = MakeKey(3.75, DVec3(-1.0 / 3.0, 0.1, 1e-7), -170, 33, 70);
    b.params.mass = 1.7;
    b.params.spin = -0.4;
    b.params.center = DVec3(1.0, 2.0, 3.0);
    b.params.diskEnabled = false;
    b.params.diskEmission = 0.123456f;
    b.params.skyExposureEV = -3.3f;
    b.params.objColor[0] = 0.1f;
    b.params.objColor[1] = 0.2f;
    b.params.objColor[2] = 0.3f;
    b.params.objShape = 3;
    b.params.maxSteps = 777;
    b.params.stepSize = 0.123;
    b.params.skyProcedural = false;
    b.params.starEnabled = true;
    tl.AddKey(a);
    tl.AddKey(b);

    const std::string path = TempPath("bhr_test_timeline_roundtrip.json");
    std::string err;
    ASSERT_TRUE(tl.Save(path, err)) << err;

    Timeline loaded;
    BlackHoleParams cur;
    cur.diskEmission = 99.0f;   // must be overwritten by the saved values
    ASSERT_TRUE(loaded.Load(path, cur, err)) << err;
    std::remove(path.c_str());

    EXPECT_EQ(loaded.fps, 24.0);
    EXPECT_FALSE(loaded.smooth);
    EXPECT_FALSE(loaded.animateParams);
    ASSERT_EQ(loaded.keys.size(), 2u);
    for (size_t i = 0; i < 2; ++i) {
        const TimelineKey& x = tl.keys[i];
        const TimelineKey& y = loaded.keys[i];
        EXPECT_EQ(x.t, y.t);
        EXPECT_EQ(x.pos.x, y.pos.x);
        EXPECT_EQ(x.pos.y, y.pos.y);
        EXPECT_EQ(x.pos.z, y.pos.z);
        EXPECT_EQ(x.yaw, y.yaw);
        EXPECT_EQ(x.pitch, y.pitch);
        EXPECT_EQ(x.fovY, y.fovY);
        const BlackHoleParams& p = x.params;
        const BlackHoleParams& q = y.params;
        EXPECT_EQ(p.mass, q.mass);
        EXPECT_EQ(p.spin, q.spin);
        EXPECT_EQ(p.center.x, q.center.x);
        EXPECT_EQ(p.center.y, q.center.y);
        EXPECT_EQ(p.center.z, q.center.z);
        EXPECT_EQ(p.diskEnabled, q.diskEnabled);
        EXPECT_EQ(p.diskEmission, q.diskEmission);
        EXPECT_EQ(p.skyExposureEV, q.skyExposureEV);
        EXPECT_EQ(p.objColor[0], q.objColor[0]);
        EXPECT_EQ(p.objColor[1], q.objColor[1]);
        EXPECT_EQ(p.objColor[2], q.objColor[2]);
        EXPECT_EQ(p.objShape, q.objShape);
        EXPECT_EQ(p.maxSteps, q.maxSteps);
        EXPECT_EQ(p.stepSize, q.stepSize);
        EXPECT_EQ(p.skyProcedural, q.skyProcedural);
        EXPECT_EQ(p.starEnabled, q.starEnabled);
        EXPECT_EQ(p.diskScattering, q.diskScattering);
        EXPECT_EQ(p.sunAzimuthDeg, q.sunAzimuthDeg);
        EXPECT_EQ(p.objTiltDeg, q.objTiltDeg);
    }
}

TEST(Timeline, JsonMissingFieldsKeepCurrent)
{
    const std::string path = TempPath("bhr_test_timeline_partial.json");
    {
        std::ofstream out(path);
        out << R"({"version":1,"keys":[{"t":1.5,"params":{"mass":2.0,"objColor":[0.5,0.25,0.125]}}]})";
    }
    BlackHoleParams cur;
    cur.diskEmission = 7.0f;
    cur.maxSteps = 333;
    Timeline tl;
    std::string err;
    ASSERT_TRUE(tl.Load(path, cur, err)) << err;
    std::remove(path.c_str());

    ASSERT_EQ(tl.keys.size(), 1u);
    EXPECT_EQ(tl.keys[0].t, 1.5);
    EXPECT_EQ(tl.keys[0].params.mass, 2.0);
    EXPECT_EQ(tl.keys[0].params.objColor[1], 0.25f);
    EXPECT_EQ(tl.keys[0].params.diskEmission, 7.0f);
    EXPECT_EQ(tl.keys[0].params.maxSteps, 333);
    EXPECT_EQ(tl.fps, 30.0);   // not in the file: unchanged
}

TEST(Timeline, LoadFailureLeavesTimelineUnchanged)
{
    const std::string path = TempPath("bhr_test_timeline_bad.json");
    {
        std::ofstream out(path);
        out << "{ this is not json";
    }
    Timeline tl;
    tl.AddKey(MakeKey(0.0, DVec3(0), 0, 0, 60));
    std::string err;
    EXPECT_FALSE(tl.Load(path, BlackHoleParams{}, err));
    EXPECT_FALSE(err.empty());
    EXPECT_EQ(tl.keys.size(), 1u);
    std::remove(path.c_str());

    err.clear();
    EXPECT_FALSE(tl.Load(TempPath("bhr_test_timeline_does_not_exist.json"), BlackHoleParams{}, err));
    EXPECT_FALSE(err.empty());
}

// ---- Telemetry (optional per-key physics data from a trajectory sim) ----

namespace {

// g(u,u) with the Kerr-Schild metric, written out independently of Timeline.cpp:
// g = eta + f l l, f = 2 M r^3 / (r^4 + a^2 z^2), l = (1, (r x + a y)/(r^2+a^2), (r y - a x)/(r^2+a^2), z/r).
double TestKSNorm(const DVec3& p, double M, double a, const DVec4& u)
{
    const double rho2 = glm::dot(p, p), A = rho2 - a * a;
    const double r = std::sqrt(0.5 * (A + std::sqrt(A * A + 4.0 * a * a * p.z * p.z)));
    const double f = 2.0 * M * r * r * r / (r * r * r * r + a * a * p.z * p.z);
    const double W = r * r + a * a;
    const double l0 = 1.0, l1 = (r * p.x + a * p.y) / W, l2 = (r * p.y - a * p.x) / W, l3 = p.z / r;
    const double lu = l0 * u.x + l1 * u.y + l2 * u.z + l3 * u.w;
    return -u.x * u.x + u.y * u.y + u.z * u.z + u.w * u.w + f * lu * lu;
}

// A normalized, future-directed 4-velocity at p: coordinate velocity v, u^t from g(u,u) = -1.
DVec4 TestU(const DVec3& p, double M, double a, const DVec3& v)
{
    // g(u,u) is quadratic in s for u = s (1, v); solve for s.
    const double n = TestKSNorm(p, M, a, DVec4(1.0, v.x, v.y, v.z));
    EXPECT_LT(n, 0.0);
    const double s = 1.0 / std::sqrt(-n);
    return DVec4(s, s * v.x, s * v.y, s * v.z);
}

TimelineKey TelemetryKey(double t, const DVec3& pos, const DVec3& v, double scalarBase, const DVec3& axis)
{
    TimelineKey k = MakeKey(t, pos, 0.0, 0.0, 60.0);
    k.params.spin = 0.9;
    k.hasTelemetry = true;
    TimelineTelemetry& m = k.telemetry;
    m.hasU              = true;
    m.u                 = TestU(pos, 1.0, 0.9, v);
    m.speedLocal        = 0.1 * scalarBase;
    m.gamma             = 1.0 + 0.01 * scalarBase;
    m.properAccel_g     = 2.0 * scalarBase;
    m.tidal_g           = 3.0 * scalarBase;
    m.tidalAxis         = axis;
    m.radiationFlux_Wm2 = 1e6 * scalarBase;
    m.temperatureK      = 300.0 * scalarBase;
    m.thrust            = 0.25 * scalarBase;
    return k;
}

} // namespace

TEST(Timeline, TelemetryRoundTripsAndKeysWithoutItStayEmpty)
{
    Timeline tl;
    tl.smooth = false;
    tl.subject.valid = true;
    tl.subject.sizeM = 1.8;
    tl.subject.name  = "astronaut";
    tl.AddKey(TelemetryKey(0.0, DVec3(12.0, 0.0, 3.0), DVec3(0.0, 0.3, 0.0), 1.0, DVec3(1.0, 0.0, 0.0)));
    TimelineKey plain = MakeKey(1.0, DVec3(10.0, 2.0, 3.0), 0.0, 0.0, 60.0);
    plain.params.spin = 0.9;
    tl.AddKey(plain);
    // A key with only some fields (the rest must load as missing).
    TimelineKey partial = MakeKey(2.0, DVec3(9.0, 4.0, 3.0), 0.0, 0.0, 60.0);
    partial.params.spin = 0.9;
    partial.hasTelemetry = true;
    partial.telemetry.temperatureK = 1234.5;
    tl.AddKey(partial);

    const std::string path = TempPath("bhr_test_timeline_telemetry.json");
    std::string err;
    ASSERT_TRUE(tl.Save(path, err)) << err;
    Timeline back;
    ASSERT_TRUE(back.Load(path, BlackHoleParams{}, err)) << err;
    std::remove(path.c_str());

    ASSERT_EQ(back.keys.size(), 3u);
    EXPECT_TRUE(back.subject.valid);
    EXPECT_DOUBLE_EQ(back.subject.sizeM, 1.8);
    EXPECT_EQ(back.subject.name, "astronaut");

    const TimelineTelemetry& a = tl.keys[0].telemetry;
    const TimelineTelemetry& b = back.keys[0].telemetry;
    ASSERT_TRUE(back.keys[0].hasTelemetry);
    ASSERT_TRUE(b.hasU);
    for (int c = 0; c < 4; ++c)
        EXPECT_DOUBLE_EQ(b.u[c], a.u[c]);
    EXPECT_DOUBLE_EQ(b.speedLocal, a.speedLocal);
    EXPECT_DOUBLE_EQ(b.gamma, a.gamma);
    EXPECT_DOUBLE_EQ(b.properAccel_g, a.properAccel_g);
    EXPECT_DOUBLE_EQ(b.tidal_g, a.tidal_g);
    EXPECT_DOUBLE_EQ(b.radiationFlux_Wm2, a.radiationFlux_Wm2);
    EXPECT_DOUBLE_EQ(b.temperatureK, a.temperatureK);
    EXPECT_DOUBLE_EQ(b.thrust, a.thrust);
    for (int c = 0; c < 3; ++c)
        EXPECT_DOUBLE_EQ(b.tidalAxis[c], a.tidalAxis[c]);

    EXPECT_FALSE(back.keys[1].hasTelemetry);
    ASSERT_TRUE(back.keys[2].hasTelemetry);
    EXPECT_FALSE(back.keys[2].telemetry.hasU);
    EXPECT_TRUE(std::isnan(back.keys[2].telemetry.speedLocal));
    EXPECT_DOUBLE_EQ(back.keys[2].telemetry.temperatureK, 1234.5);
    EXPECT_EQ(glm::length(back.keys[2].telemetry.tidalAxis), 0.0);

    // Without telemetry the sample has none and no camera velocity (UI-captured keys).
    Timeline ui;
    ui.AddKey(plain);
    const TimelineSample s = ui.Evaluate(1.0, BlackHoleParams{});
    EXPECT_FALSE(s.hasTelemetry);
    EXPECT_EQ(s.params.cameraVel.x, 0.0);

    // Between a telemetry key and a plain key: none (it would be extrapolated).
    const TimelineSample mid = back.Evaluate(0.5, BlackHoleParams{});
    EXPECT_FALSE(mid.hasTelemetry);
    EXPECT_EQ(mid.params.cameraVel.x, 0.0);
    // At the telemetry key itself: present.
    EXPECT_TRUE(back.Evaluate(0.0, BlackHoleParams{}).hasTelemetry);
}

TEST(Timeline, TelemetryInterpolatesAndRenormalizesU)
{
    Timeline tl;
    tl.smooth = false;   // linear positions so the midpoint is known exactly
    const DVec3 p0(12.0, 0.0, 3.0), p1(8.0, 5.0, 2.0);
    tl.AddKey(TelemetryKey(0.0, p0, DVec3(0.0, 0.35, 0.0), 1.0, DVec3(1.0, 0.0, 0.0)));
    // Opposite-signed axis: a stretch axis has no sign, so it must take the short way.
    tl.AddKey(TelemetryKey(1.0, p1, DVec3(-0.3, 0.2, -0.05), 3.0, DVec3(-0.6, -0.8, 0.0)));

    const BlackHoleParams cur{};
    // Keys are hit exactly.
    for (int i = 0; i < 2; ++i) {
        const TimelineSample s = tl.Evaluate(tl.keys[i].t, cur);
        ASSERT_TRUE(s.hasTelemetry);
        ASSERT_TRUE(s.telemetry.hasU);
        for (int c = 0; c < 4; ++c)
            EXPECT_NEAR(s.telemetry.u[c], tl.keys[i].telemetry.u[c], 1e-12);
        EXPECT_NEAR(s.telemetry.temperatureK, tl.keys[i].telemetry.temperatureK, 1e-9);
    }

    const TimelineSample s = tl.Evaluate(0.25, cur);
    ASSERT_TRUE(s.hasTelemetry);
    const TimelineTelemetry& m = s.telemetry;
    EXPECT_NEAR(m.speedLocal, 0.1 * 1.5, 1e-12);
    EXPECT_NEAR(m.gamma, 1.0 + 0.01 * 1.5, 1e-12);
    EXPECT_NEAR(m.properAccel_g, 2.0 * 1.5, 1e-12);
    EXPECT_NEAR(m.tidal_g, 3.0 * 1.5, 1e-12);
    EXPECT_NEAR(m.radiationFlux_Wm2, 1e6 * 1.5, 1e-6);
    EXPECT_NEAR(m.temperatureK, 300.0 * 1.5, 1e-9);
    EXPECT_NEAR(m.thrust, 0.25 * 1.5, 1e-12);
    // Axis: normalize(0.75 (1,0,0) + 0.25 (0.6,0.8,0)) after flipping the second key's sign.
    EXPECT_NEAR(glm::length(m.tidalAxis), 1.0, 1e-12);
    EXPECT_NEAR(m.tidalAxis.x, 0.9 / std::sqrt(0.85), 1e-12);
    EXPECT_NEAR(m.tidalAxis.y, 0.2 / std::sqrt(0.85), 1e-12);
    // u: unit timelike, future-directed with the metric AT THE INTERPOLATED POSITION, and
    // parallel to the linear blend of the key velocities.
    ASSERT_TRUE(m.hasU);
    const DVec3 pm = 0.75 * p0 + 0.25 * p1;
    EXPECT_NEAR((s.pos - pm).x, 0.0, 1e-12);
    EXPECT_NEAR(TestKSNorm(pm, 1.0, 0.9, m.u), -1.0, 1e-12);
    EXPECT_GT(m.u.x, 0.0);
    const DVec4 lin = 0.75 * tl.keys[0].telemetry.u + 0.25 * tl.keys[1].telemetry.u;
    for (int c = 1; c < 4; ++c)
        EXPECT_NEAR(m.u[c] / m.u.x, lin[c] / lin.x, 1e-12);
    // The sample hands u to the renderer.
    for (int c = 0; c < 4; ++c)
        EXPECT_DOUBLE_EQ(s.params.cameraVel[c], m.u[c]);

    // Camera-only timelines (animateParams off) still carry telemetry.
    tl.animateParams = false;
    BlackHoleParams cur2;
    cur2.spin = 0.9;
    const TimelineSample s2 = tl.Evaluate(0.25, cur2);
    ASSERT_TRUE(s2.hasTelemetry && s2.telemetry.hasU);
    EXPECT_NEAR(TestKSNorm(pm, 1.0, 0.9, s2.telemetry.u), -1.0, 1e-12);
}

// cameraVelocityBlend is an animated param and round-trips.
TEST(Timeline, CameraVelocityBlendIsAnimated)
{
    Timeline tl;
    tl.smooth = false;
    TimelineKey a = MakeKey(0.0, DVec3(20.0, 0.0, 2.0), 0.0, 0.0, 60.0);
    TimelineKey b = MakeKey(1.0, DVec3(20.0, 0.0, 2.0), 0.0, 0.0, 60.0);
    a.params.cameraVelocityBlend = 0.0f;
    b.params.cameraVelocityBlend = 1.0f;
    tl.AddKey(a);
    tl.AddKey(b);
    EXPECT_NEAR(tl.Evaluate(0.5, BlackHoleParams{}).params.cameraVelocityBlend, 0.5f, 1e-6f);
    const std::string path = TempPath("bhr_test_timeline_velblend.json");
    std::string err;
    ASSERT_TRUE(tl.Save(path, err)) << err;
    Timeline back;
    ASSERT_TRUE(back.Load(path, BlackHoleParams{}, err)) << err;
    std::remove(path.c_str());
    EXPECT_FLOAT_EQ(back.keys[1].params.cameraVelocityBlend, 1.0f);
}

// The blocks the saved-EXR metadata shares with the timeline file: only finite numbers.
TEST(Timeline, TelemetryAndSubjectJsonWriteOnlyWhatIsKnown)
{
    TimelineTelemetry t;
    EXPECT_TRUE(TelemetryToJson(t).empty());
    t.hasU      = true;
    t.u         = DVec4(1.5, 0.1, 0.2, 0.3);
    t.gamma     = 2.0;
    t.tidalAxis = DVec3(0.0, 0.0, 1.0);
    const nlohmann::json j = TelemetryToJson(t);
    ASSERT_TRUE(j.contains("u"));
    ASSERT_EQ(j["u"].size(), 4u);
    EXPECT_DOUBLE_EQ(j["u"][0].get<double>(), 1.5);
    EXPECT_DOUBLE_EQ(j["gamma"].get<double>(), 2.0);
    EXPECT_EQ(j["tidalAxis"].size(), 3u);
    EXPECT_FALSE(j.contains("speedLocal"));
    EXPECT_FALSE(j.contains("thrust"));

    TimelineSubject s;
    EXPECT_TRUE(SubjectToJson(s).empty());
    s.sizeM = 2.0;
    s.name  = "probe";
    const nlohmann::json js = SubjectToJson(s);
    EXPECT_DOUBLE_EQ(js["sizeM"].get<double>(), 2.0);
    EXPECT_EQ(js["name"].get<std::string>(), "probe");
}

} // namespace bhr

namespace bhr {

// P8: a timeline carries its post grade ("post"), effects and events included; a timeline
// without one loads with none, and PostProcessor --effects reads the same object.
TEST(Timeline, PostGradeRoundTrips)
{
    Timeline tl;
    tl.AddKey(MakeKey(0.0, DVec3(0), 0, 0, 60));
    post::PostProcessSettings ps;
    ps.radiationMax = 0.6f;
    ps.events[0].trigger = post::PostTrigger::Time;
    ps.events[0].time = 3.5f;
    tl.postJson = post::PostSettingsToJson(ps).dump();
    const std::string path = (std::filesystem::temp_directory_path() / "bhr_timeline_post.json").string();
    std::string err;
    ASSERT_TRUE(tl.Save(path, err)) << err;
    Timeline back;
    BlackHoleParams cur;
    ASSERT_TRUE(back.Load(path, cur, err)) << err;
    ASSERT_FALSE(back.postJson.empty());
    post::PostProcessSettings got;
    post::PostSettingsFromJson(nlohmann::json::parse(back.postJson), got);
    EXPECT_TRUE(got == ps);

    tl.postJson.clear();
    ASSERT_TRUE(tl.Save(path, err)) << err;
    ASSERT_TRUE(back.Load(path, cur, err)) << err;
    EXPECT_TRUE(back.postJson.empty());
    std::filesystem::remove(path);
}

} // namespace bhr
