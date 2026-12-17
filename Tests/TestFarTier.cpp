// Distance tiers (App/FarTier.h): where the hole stops being traced.

#include <gtest/gtest.h>

#include "App/FarTier.h"

using namespace bhr;

namespace {

FarTierInput At(double d, double featureRadius = 60.0)
{
    FarTierInput in;
    in.rel = DVec3(d, 0.0, 0.0);
    in.forward = DVec3(-1.0, 0.0, 0.0);         // looking at the hole
    in.fovY = 1.0;
    in.heightPx = 1000;                          // p = 1e-3 rad per pixel
    in.aspect = 1.0;
    in.featureRadius = featureRadius;
    return in;
}

} // namespace

// Thresholds: sky only from 2 S / (N p), unloaded from 16 M / (N p)^2.
TEST(FarTier, ThresholdsFollowTheFormulas)
{
    const FarTierState s = EvalFarTier(At(100.0), {});
    EXPECT_NEAR(s.skyDist, 2.0 * 60.0 / 1e-3, 1e-6);          // disk of 60 M dominates S
    EXPECT_NEAR(s.unloadDist, 16.0 / 1e-6, 1e-3);
    EXPECT_EQ(s.tier, 0);
    EXPECT_EQ(EvalFarTier(At(1.3e5), {}).tier, 1);
    EXPECT_EQ(EvalFarTier(At(2.0e7), {}).tier, 2);
    // Without a disk the strong-lensing zone sets S: M (680 / p)^(1/4), about 28.7 M here.
    const FarTierState bare = EvalFarTier(At(100.0, 0.0), {});
    EXPECT_NEAR(bare.skyDist, 2.0 * std::pow(680.0 / 1e-3, 0.25) / 1e-3, 1e-6);
    // A coarser tolerance brings both thresholds in.
    FarTierInput loose = At(100.0);
    loose.tolerancePx = 4.0;
    EXPECT_NEAR(EvalFarTier(loose, {}).skyDist, s.skyDist / 4.0, 1e-6);
    EXPECT_NEAR(EvalFarTier(loose, {}).unloadDist, s.unloadDist / 16.0, 1e-3);
}

// Scale: everything is in units of the mass.
TEST(FarTier, ScalesWithMass)
{
    FarTierInput in = At(100.0);
    const FarTierState a = EvalFarTier(in, {});
    in.mass = 5.0; in.rel *= 5.0; in.featureRadius *= 5.0;
    const FarTierState b = EvalFarTier(in, {});
    EXPECT_NEAR(a.dist, b.dist, 1e-9);
    EXPECT_NEAR(a.skyDist, b.skyDist, 1e-6);
    EXPECT_NEAR(a.unloadDist, b.unloadDist, 1e-3);
}

// 5 % hysteresis: once in a tier, the camera has to come back inside 95 % of the threshold.
TEST(FarTier, HysteresisAtTheBoundary)
{
    const double t = 2.0 * 60.0 / 1e-3;
    FarTierState s = EvalFarTier(At(t * 1.01), {});
    EXPECT_EQ(s.tier, 1);
    s = EvalFarTier(At(t * 0.97), s);
    EXPECT_EQ(s.tier, 1);                       // still inside the hysteresis band
    s = EvalFarTier(At(t * 0.94), s);
    EXPECT_EQ(s.tier, 0);
    EXPECT_EQ(EvalFarTier(At(t * 0.97), {}).tier, 0);   // approaching from inside: not yet
}

// Out of view: looking away from a distant hole unloads it; near the hole it never does,
// because the sky is displaced over a huge angle there.
TEST(FarTier, CullsOnlyWhenNothingVisibleIsDisplaced)
{
    FarTierInput away = At(5.0e4);
    away.forward = DVec3(1.0, 0.0, 0.0);        // hole directly behind
    const FarTierState far = EvalFarTier(away, {});
    EXPECT_EQ(far.tier, 2);
    EXPECT_TRUE(far.culled);

    FarTierInput nearAway = At(30.0);
    nearAway.forward = DVec3(1.0, 0.0, 0.0);
    const FarTierState nearState = EvalFarTier(nearAway, {});
    EXPECT_EQ(nearState.tier, 0);
    EXPECT_FALSE(nearState.culled);

    EXPECT_FALSE(EvalFarTier(At(5.0e4), {}).culled);    // looking at it: not culled
}

// The reach of what a body draws: the largest of its disk, star and object.
TEST(FarTier, FeatureRadiusOfABody)
{
    BlackHoleParams b;
    b.mass = 2.0;
    b.diskEnabled = false;
    EXPECT_EQ(FarFeatureRadius(b), 0.0);
    b.diskEnabled = true;
    b.diskOuterRadius = 30.0;
    EXPECT_DOUBLE_EQ(FarFeatureRadius(b), 30.0);
    b.starEnabled = true;
    b.starDistanceM = 60.0f;                    // (60 + 4) M = 128
    EXPECT_DOUBLE_EQ(FarFeatureRadius(b), 128.0);
    b.objEnabled = true;
    b.objDistanceM = 100.0f;
    b.objHalfSizeM = 2.0f;                      // (100 + 8) M = 216
    EXPECT_DOUBLE_EQ(FarFeatureRadius(b), 216.0);
}

// UpdateFarTier works on the body it is given, wherever it is, and keeps the hysteresis.
TEST(FarTier, UpdateUsesTheGivenBody)
{
    BlackHoleParams body;
    body.center = DVec3(1e6, -3e5, 0.0);        // not at the origin
    body.diskOuterRadius = 60.0;
    const double t = 2.0 * 60.0 / 1e-3;         // the sky-only threshold for this view
    auto view = [&](double d) {
        return FarView{.camPos = body.center + DVec3(d, 0.0, 0.0), .forward = DVec3(-1.0, 0.0, 0.0),
                       .fovY = 1.0, .heightPx = 1000, .aspect = 1.0, .tolerancePx = 1.0};
    };
    FarTierState s = UpdateFarTier({}, body, view(t * 1.01));
    EXPECT_EQ(s.tier, 1);
    EXPECT_NEAR(s.skyDist, t, 1e-6);
    s = UpdateFarTier(s, body, view(t * 0.97));
    EXPECT_EQ(s.tier, 1);                       // hysteresis band
    s = UpdateFarTier(s, body, view(t * 0.94));
    EXPECT_EQ(s.tier, 0);
    // The same camera judged against a body at the origin: about 1.04e6 M away, sky only.
    const FarTierState o = UpdateFarTier({}, BlackHoleParams{}, view(10.0));
    EXPECT_NEAR(o.dist, glm::length(body.center + DVec3(10.0, 0.0, 0.0)), 1e-6);
    EXPECT_EQ(o.tier, 1);
}

// A fast camera sees things crowded toward its travel direction: theta' = 2 atan(e^-eta tan(theta/2))
// from the axis, with angles around it squeezed by d = gamma (1 + beta cos theta).
TEST(FarTier, AFastCameraLooksForTheHoleWhereItAppears)
{
    const double gamma = 3.0, gb = std::sqrt(gamma * gamma - 1.0), eta = std::asinh(gb);
    const DVec4  u(gamma, gb, 0.0, 0.0);                       // flying along +x
    const double theta = 100.0 * 3.14159265358979 / 180.0;
    const DVec3  rest(std::cos(theta), std::sin(theta), 0.0);
    const Apparent seen = ApparentDirection(rest, u, 1.0);
    EXPECT_NEAR(std::atan2(seen.dir.y, seen.dir.x), 2.0 * std::atan(std::exp(-eta) * std::tan(0.5 * theta)), 1e-12);
    EXPECT_NEAR(seen.d, gamma * (1.0 + gb / gamma * std::cos(theta)), 1e-12);
    EXPECT_EQ(ApparentDirection(rest, DVec4(0.0), 1.0).dir, rest);
    EXPECT_EQ(ApparentDirection(rest, u, 0.0).dir, rest);
    // Straight behind stays behind, d = 1 / (gamma (1 + beta)), also near light speed.
    const Apparent back = ApparentDirection(DVec3(-1.0, 0.0, 0.0), DVec4(1e9, 1e9, 0.0, 0.0), 1.0);
    EXPECT_NEAR(back.dir.x, -1.0, 1e-12);
    EXPECT_NEAR(back.d * 2e9, 1.0, 1e-6);

    // Looking along +x (the travel direction): a hole 100 deg off in its own frame is in view.
    FarTierInput in = At(1.0e5, 0.0);
    in.forward = DVec3(1.0, 0.0, 0.0);
    in.rel     = -1.0e5 * rest;
    EXPECT_TRUE(EvalFarTier(in, {}).culled);                   // at rest it is far off screen
    in.camVel = u;
    EXPECT_FALSE(EvalFarTier(in, {}).culled);
}
