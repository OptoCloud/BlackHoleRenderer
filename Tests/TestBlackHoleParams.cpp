#include <gtest/gtest.h>
#include "BlackHole/BlackHoleParams.h"

#include <cmath>
#include <cstring>

namespace bhr {

// ---------------------------------------------------------------------------
// OuterHorizon: r_+ = M + sqrt(M^2 - a^2)
// ---------------------------------------------------------------------------

TEST(OuterHorizon, Schwarzschild)
{
    BlackHoleParams p;
    p.mass = 1.0;
    p.spin = 0.0;
    EXPECT_NEAR(p.OuterHorizon(), 2.0, 1e-12);
}

TEST(OuterHorizon, ScaledMass)
{
    BlackHoleParams p;
    p.mass = 3.0;
    p.spin = 0.0;
    // r_+ = 3 + sqrt(9) = 6
    EXPECT_NEAR(p.OuterHorizon(), 6.0, 1e-12);
}

TEST(OuterHorizon, TypicalSpin)
{
    BlackHoleParams p;
    p.mass = 1.0;
    p.spin = 0.9;
    // r_+ = 1 + sqrt(1 - 0.81) = 1 + sqrt(0.19)
    double expected = 1.0 + std::sqrt(0.19);
    EXPECT_NEAR(p.OuterHorizon(), expected, 1e-12);
}

TEST(OuterHorizon, ExtremeKerr)
{
    BlackHoleParams p;
    p.mass = 1.0;
    p.spin = 1.0;
    // r_+ = 1 + sqrt(0) = 1
    EXPECT_NEAR(p.OuterHorizon(), 1.0, 1e-12);
}

TEST(OuterHorizon, NegativeSpin)
{
    // spin enters as spin^2 in the discriminant, so sign doesn't matter
    BlackHoleParams p;
    p.mass = 1.0;
    p.spin = -0.9;
    double expected = 1.0 + std::sqrt(1.0 - 0.81);
    EXPECT_NEAR(p.OuterHorizon(), expected, 1e-12);
}

TEST(OuterHorizon, SuperExtremalClamp)
{
    // |a| > M would give disc < 0 -> clamped to 0 -> r_+ = M + 0 = M
    BlackHoleParams p;
    p.mass = 1.0;
    p.spin = 2.0;
    EXPECT_NEAR(p.OuterHorizon(), 1.0, 1e-12);
}

TEST(OuterHorizon, AlwaysAtLeastHorizonEqualsM)
{
    // For any |a| <= M, r_+ is in [M, 2M]
    BlackHoleParams p;
    p.mass = 2.0;
    for (double a : {0.0, 0.5, 1.0, 1.5, 2.0}) {
        p.spin = a;
        double r = p.OuterHorizon();
        EXPECT_GE(r, p.mass)       << "a=" << a;
        EXPECT_LE(r, 2.0 * p.mass) << "a=" << a;
    }
}

// ---------------------------------------------------------------------------
// InfluenceRadius: M * influenceMul
// ---------------------------------------------------------------------------

TEST(InfluenceRadius, Default)
{
    BlackHoleParams p;
    p.mass = 1.0;
    p.influenceMul = 50.0;
    EXPECT_NEAR(p.InfluenceRadius(), 50.0, 1e-12);
}

TEST(InfluenceRadius, ScaledMass)
{
    BlackHoleParams p;
    p.mass = 4.0;
    p.influenceMul = 100.0;
    EXPECT_NEAR(p.InfluenceRadius(), 400.0, 1e-12);
}

// ---------------------------------------------------------------------------
// IscoRadius: Bardeen-Press-Teukolsky prograde ISCO
// ---------------------------------------------------------------------------

TEST(IscoRadius, Schwarzschild)
{
    BlackHoleParams p;
    p.mass = 1.0;
    p.spin = 0.0;
    // Prograde ISCO = 6M for Schwarzschild
    EXPECT_NEAR(p.IscoRadius(), 6.0, 1e-10);
}

TEST(IscoRadius, SchwarzschildScaledMass)
{
    BlackHoleParams p;
    p.mass = 2.5;
    p.spin = 0.0;
    EXPECT_NEAR(p.IscoRadius(), 15.0, 1e-10);
}

TEST(IscoRadius, ExtremeKerr)
{
    BlackHoleParams p;
    p.mass = 1.0;
    p.spin = 1.0;
    // Prograde ISCO = M for extreme Kerr
    EXPECT_NEAR(p.IscoRadius(), 1.0, 1e-10);
}

TEST(IscoRadius, TypicalSpin)
{
    BlackHoleParams p;
    p.mass = 1.0;
    p.spin = 0.9;
    // Computed from Bardeen-Press-Teukolsky formula: ~2.321
    double r = p.IscoRadius();
    EXPECT_GT(r, 1.0);
    EXPECT_LT(r, 6.0);
    EXPECT_NEAR(r, 2.321, 0.001);
}

TEST(IscoRadius, MonotonicallyDecreasing)
{
    // Prograde ISCO decreases as spin increases from 0 to M
    BlackHoleParams p;
    p.mass = 1.0;
    double prev = 6.0;
    for (double a : {0.1, 0.2, 0.4, 0.6, 0.8, 0.9, 0.99}) {
        p.spin = a;
        double r = p.IscoRadius();
        EXPECT_LT(r, prev) << "ISCO not decreasing at a=" << a;
        prev = r;
    }
}

TEST(IscoRadius, SuperExtremalClamp)
{
    // |a| > M: oneMinusA2 is clamped to 0 (no NaN), but aStar=a/M is still used
    // in Z2 and arg, so the result is NOT necessarily M. We only verify the result
    // is a finite, positive number.
    BlackHoleParams p;
    p.mass = 1.0;
    p.spin = 1.5;
    double r = p.IscoRadius();
    EXPECT_TRUE(std::isfinite(r)) << "ISCO is not finite for superextremal spin";
    EXPECT_GT(r, 0.0)             << "ISCO is not positive for superextremal spin";
}

TEST(IscoRadius, AlwaysPositive)
{
    BlackHoleParams p;
    p.mass = 1.0;
    for (double a : {0.0, 0.3, 0.7, 0.9, 1.0}) {
        p.spin = a;
        EXPECT_GT(p.IscoRadius(), 0.0);
    }
}

// ---------------------------------------------------------------------------
// ToGpu: CPU -> float32 GPU layout
// ---------------------------------------------------------------------------

TEST(ToGpu, CenterAndMass)
{
    BlackHoleParams p;
    p.center = DVec3(1.0, 2.0, 3.0);
    p.mass   = 4.5;
    p.spin   = 0.0;

    GpuBlackHole g = ToGpu(p);
    EXPECT_FLOAT_EQ(g.centerMass.x, 1.0f);
    EXPECT_FLOAT_EQ(g.centerMass.y, 2.0f);
    EXPECT_FLOAT_EQ(g.centerMass.z, 3.0f);
    EXPECT_FLOAT_EQ(g.centerMass.w, 4.5f);
}

TEST(ToGpu, SpinAndRadii)
{
    BlackHoleParams p;
    p.mass = 1.0;
    p.spin = 0.9;
    p.influenceMul = 50.0;

    GpuBlackHole g = ToGpu(p);
    EXPECT_FLOAT_EQ(g.spinAndRadii.x, 0.9f);
    EXPECT_NEAR(g.spinAndRadii.y, static_cast<float>(p.OuterHorizon()),    1e-5f);
    EXPECT_NEAR(g.spinAndRadii.z, static_cast<float>(p.InfluenceRadius()), 1e-5f);
    EXPECT_NEAR(g.spinAndRadii.w, static_cast<float>(p.IscoRadius()),      1e-5f);
}

TEST(ToGpu, DiskParams)
{
    BlackHoleParams p;
    p.diskEnabled    = true;
    p.diskInnerRadius = 6.0;
    p.diskOuterRadius = 40.0;

    GpuBlackHole g = ToGpu(p);
    EXPECT_FLOAT_EQ(g.diskParams.x, 1.0f);
    EXPECT_FLOAT_EQ(g.diskParams.y, 6.0f);
    EXPECT_FLOAT_EQ(g.diskParams.z, 40.0f);
    EXPECT_FLOAT_EQ(g.diskParams.w, 0.0f);
}

TEST(ToGpu, IntegratorParams)
{
    BlackHoleParams p;
    p.stepSize = 0.25;
    p.maxSteps = 512;
    p.ssaaSamples = 8;

    GpuBlackHole g = ToGpu(p);
    EXPECT_FLOAT_EQ(g.integratorParams.x, 0.25f);
    EXPECT_FLOAT_EQ(g.integratorParams.y, 512.0f);
    EXPECT_FLOAT_EQ(g.integratorParams.z, 8.0f);   // ssaaSamples packed into .z
    EXPECT_FLOAT_EQ(g.integratorParams.w, 1.0f);   // skyProcedural (default on) packed into .w

    p.skyProcedural = false;                        // texture sky
    EXPECT_FLOAT_EQ(ToGpu(p).integratorParams.w, 0.0f);
}

TEST(ToGpu, SizeIs256Bytes)
{
    EXPECT_EQ(sizeof(GpuBlackHole), 320u);   // 20 vec4; mirror of Shaders/BlackHole/BlackHoleCommon.hlsl
}

TEST(ToGpu, VolumetricDiskIsTheDefaultAndPacksClamped)
{
    BlackHoleParams p;
    EXPECT_FLOAT_EQ(ToGpu(p).diskLook2.w, 0.05f);   // default: a volumetric disk, H/r = 0.05
    EXPECT_FLOAT_EQ(ToGpu(p).diskLook3.x, 0.0f);    // no plasma scattering
    p.diskThickness  = 0.0f;
    EXPECT_FLOAT_EQ(ToGpu(p).diskLook2.w, 0.0f);    // H/r = 0 -> thin sheet
    p.diskThickness  = 0.05f;
    p.diskScattering = 0.5f;
    EXPECT_FLOAT_EQ(ToGpu(p).diskLook2.w, 0.05f);
    EXPECT_FLOAT_EQ(ToGpu(p).diskLook3.x, 0.5f);
    p.diskThickness  = -1.0f;
    p.diskScattering = 3.0f;
    EXPECT_FLOAT_EQ(ToGpu(p).diskLook2.w, 0.0f);
    EXPECT_FLOAT_EQ(ToGpu(p).diskLook3.x, 1.0f);
}

TEST(ToGpu, SunOffByDefaultAndUnitDirectionWhenOn)
{
    BlackHoleParams p;
    EXPECT_FLOAT_EQ(ToGpu(p).sunDirSize.w, 0.0f) << "no sun unless enabled";

    p.sunEnabled = true;
    p.sunDiameterDeg = 0.53f;
    GpuBlackHole g = ToGpu(p);
    const float len = std::sqrt(g.sunDirSize.x * g.sunDirSize.x + g.sunDirSize.y * g.sunDirSize.y
                              + g.sunDirSize.z * g.sunDirSize.z);
    EXPECT_NEAR(len, 1.0f, 1e-5f);
    EXPECT_NEAR(g.sunDirSize.w, 0.5f * 0.53f * 3.14159265f / 180.0f, 1e-6f);   // RADIUS in radians
    // Unit-luminance normalization: luminance of the colour == the radiance setting.
    const float lum = g.sunColor.x * 0.2126f + g.sunColor.y * 0.7152f + g.sunColor.z * 0.0722f;
    EXPECT_NEAR(lum, p.sunRadiance, p.sunRadiance * 1e-3f);
}

// Companion star scale: the numbers every astrophysics text quotes.
TEST(CompanionStar, SunLikeStarAtSgrAStar)
{
    BlackHoleParams p;
    p.bhLog10SolarMass = std::log10(4.0e6f);
    p.starRadiusSolar  = 1.0f;
    EXPECT_NEAR(p.StarRadiusM(), 0.118, 0.003);            // R_sun in units of M for 4e6 M_sun
    EXPECT_NEAR(p.StarTidalRadiusM(), 18.7, 0.6);          // r_t = R (M_bh/M_star)^(1/3)
}

TEST(CompanionStar, SwallowedWholeAboveHillsMass)
{
    // Above ~1e8 M_sun a Sun-like star's tidal radius is inside the horizon: no
    // disruption flare, it is swallowed whole (the Hills mass).
    BlackHoleParams p;
    p.spin = 0.0;
    p.starRadiusSolar  = 1.0f;        // the statement is about a SUN-LIKE star
    p.bhLog10SolarMass = 8.5f;
    EXPECT_LT(p.StarTidalRadiusM(), p.OuterHorizon());
}

TEST(CompanionStar, PlacementNeverInsideTidalRadius)
{
    BlackHoleParams p;
    p.starEnabled = true;
    p.starDistanceM = 1.0f;                                  // absurdly close request
    GpuBlackHole g = ToGpu(p);
    const double d = std::sqrt(double(g.starPosRadius.x) * g.starPosRadius.x
                             + double(g.starPosRadius.y) * g.starPosRadius.y
                             + double(g.starPosRadius.z) * g.starPosRadius.z);
    EXPECT_GE(d, p.StarTidalRadiusM() * p.mass);
    EXPECT_GT(g.starPosRadius.w, 0.0f);
}

TEST(SceneObject, OffByDefaultAndKeptOutsideTheHorizon)
{
    BlackHoleParams p;
    EXPECT_FLOAT_EQ(ToGpu(p).objPosSize.w, 0.0f) << "no object unless enabled";

    p.objEnabled   = true;
    p.objDistanceM = 0.1f;                                   // request: inside the hole
    GpuBlackHole g = ToGpu(p);
    const double d = std::sqrt(double(g.objPosSize.x) * g.objPosSize.x + double(g.objPosSize.y) * g.objPosSize.y
                             + double(g.objPosSize.z) * g.objPosSize.z);
    EXPECT_GT(d - 1.8 * g.objPosSize.w, p.OuterHorizon());   // even its far corner clears the horizon
    EXPECT_FLOAT_EQ(g.objParams.x, static_cast<float>(p.objShape));
}

TEST(ToGpu, NightSkyExposureDefaultsToRealistic)
{
    BlackHoleParams p;
    EXPECT_FLOAT_EQ(p.skyExposureEV, BlackHoleParams::kRealisticSkyEV);
    GpuBlackHole g = ToGpu(p);
    EXPECT_NEAR(g.skyLook.x, std::exp2(-22.0f), 1e-12f);     // stars, glow, nebulae scaled...
    EXPECT_NEAR(g.skyLook.y, std::exp2(-22.0f), 1e-12f);
    EXPECT_NEAR(g.skyLook.w, std::exp2(-22.0f), 1e-12f);
    EXPECT_FLOAT_EQ(g.skyLook.z, 1.0f);                       // ...dust is an opacity, not a brightness

    p.skyExposureEV = 0.0f;                                   // cinematic = the sky model as designed
    EXPECT_FLOAT_EQ(ToGpu(p).skyLook.x, 1.0f);
}

// The ISCO follows the disk's own orbit direction: prograde when it turns with the spin,
// retrograde (9 M at extremal spin) when against it, and continuous through a = 0.
TEST(IscoRadius, FollowsTheDiskOrbitDirection)
{
    BlackHoleParams p;
    p.mass = 1.0;
    p.diskDirection = 1;
    p.spin = -1.0;
    EXPECT_NEAR(p.IscoRadius(), 9.0, 1e-9);
    p.spin = 1.0;
    EXPECT_NEAR(p.IscoRadius(), 1.0, 1e-9);
    p.diskDirection = -1;
    EXPECT_NEAR(p.IscoRadius(), 9.0, 1e-9);
    p.spin = -1.0;
    EXPECT_NEAR(p.IscoRadius(), 1.0, 1e-9);
    p.diskDirection = 1;
    double prev = 0.0;
    for (int i = -100; i <= 100; ++i)
    {
        p.spin = 0.998 * i / 100.0;
        const double r = p.IscoRadius();
        if (i > -100)
        {
            EXPECT_LT(r, prev + 1e-12) << "spin " << p.spin;   // shrinks as the spin turns prograde
            // No jump through a = 0 (dr/da = -4 sqrt(2/3) there, so 0.033 per step; the steep
            // fall near extremal prograde spin is real and left out).
            if (std::abs(p.spin) < 0.5) EXPECT_LT(prev - r, 0.05) << "spin " << p.spin;
        }
        prev = r;
    }
}

} // namespace bhr

namespace bhr {

// The near-star buffer address moves between slots; it must not look like a scene edit
// (it made the preview restart every frame), while a real change still must.
TEST(SceneChangeKey, NearStarAddressIsNotASceneEdit)
{
    BlackHoleParams p;
    p.skyProcedural          = true;
    p.starfieldNearRadiusPc  = 30.0f;
    p.starfieldNearBins      = 8;
    p.starfieldNearAddress   = 0x0000000100001000ull;
    const GpuBlackHole a     = SceneChangeKey(ToGpu(p));
    p.starfieldNearAddress   = 0x0000000200002000ull;
    const GpuBlackHole b     = SceneChangeKey(ToGpu(p));
    EXPECT_EQ(std::memcmp(&a, &b, sizeof(GpuBlackHole)), 0);

    p.starfieldNearRadiusPc  = 21.0f;           // a different radius is a different sky
    const GpuBlackHole c     = SceneChangeKey(ToGpu(p));
    EXPECT_NE(std::memcmp(&a, &c, sizeof(GpuBlackHole)), 0);
    p.starfieldNearRadiusPc  = 30.0f;
    p.starfieldObserverPc.x += 1.0;             // the camera moved
    const GpuBlackHole d     = SceneChangeKey(ToGpu(p));
    EXPECT_NE(std::memcmp(&a, &d, sizeof(GpuBlackHole)), 0);
}

} // namespace bhr
