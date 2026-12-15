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
