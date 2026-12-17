// The bounds behind skipping work: rays redshifted out of sight (BlackHole/RedshiftCull.h) and
// the automatic far-field radius (Shaders/BlackHole/WeakFieldAuto.hlsli).

#include <gtest/gtest.h>

#include "BlackHole/RedshiftCull.h"
#include "BlackHole/WeakFieldAuto.hlsli"

#include <cmath>
#include <random>

using namespace bhr;

namespace {

// max over null momenta of |p_t| / |p . u| for the circular orbit at (r, equator), by sampling,
// from the Kerr-Schild inverse metric (nothing shared with GasBlueshiftBound's closed form).
double SampledBlueshift(double M, double a, double dir, double r)
{
    const double x  = std::sqrt(r * r + a * a);
    const double f  = 2.0 * M / r;
    const double lx = r * x / (r * r + a * a), ly = -a * x / (r * r + a * a);
    const double om = dir * std::sqrt(M) / (r * std::sqrt(r) + dir * a * std::sqrt(M));
    // u = u^t (1, 0, om x, 0), g_uv u^u u^v = -1.
    const double lv = 1.0 + ly * om * x;
    const double ut = 1.0 / std::sqrt(1.0 - om * om * x * x - f * lv * lv);
    std::mt19937 rng(7);
    std::normal_distribution<double> n;
    double best = 0.0;
    for (int i = 0; i < 400000; ++i)
    {
        const double px = n(rng), py = n(rng), pz = n(rng);
        // g^{mu nu} = eta - f l^mu l^nu, l^mu = (-1, l): -t^2 + |p|^2 - f (l . p - t)^2 = 0.
        const double lp = lx * px + ly * py;
        const double A = -(1.0 + f), B = 2.0 * f * lp, C = px * px + py * py + pz * pz - f * lp * lp;
        const double disc = std::sqrt(B * B - 4.0 * A * C);
        for (const double t : {(-B + disc) / (2.0 * A), (-B - disc) / (2.0 * A)})
        {
            const double pu = ut * (t + om * x * py);
            best = std::max(best, std::abs(t / pu));
        }
    }
    return best;
}

// The Planck ratio SkyDopplerKS applies to a channel of wavelength lambda (um) fitted at T.
double PlanckShift(double lambda, double T, double g)
{
    const double x = 14388.0 / (lambda * T);
    return std::expm1(x) / std::expm1(x / g);
}

GpuBlackHole DefaultHole() { return ToGpu(BlackHoleParams{}); }

} // namespace

TEST(RedshiftCull, TheGasBoundIsTheKnownValueAtTheSchwarzschildIsco)
{
    // Orbital speed 1/2: sqrt(3) of Doppler times sqrt(2/3) of gravity.
    EXPECT_NEAR(GasBlueshiftBound(1.0, 0.0, 1.0, 6.0, 0.0), std::sqrt(2.0), 1e-12);
}

TEST(RedshiftCull, TheGasBoundIsTheSupremumOverPhotonDirections)
{
    for (const double a : {0.0, 0.9, -0.6})
        for (const double r : {4.5, 8.0, 20.0})
        {
            if (a <= 0.0 && r < 6.0)
                continue;
            const double G = GasBlueshiftBound(1.0, a, 1.0, r, 0.0);
            const double s = SampledBlueshift(1.0, a, 1.0, r);
            EXPECT_LE(s, G * (1.0 + 1e-9)) << a << " " << r;
            EXPECT_GE(s, G * 0.999) << a << " " << r;
        }
    EXPECT_TRUE(std::isinf(GasBlueshiftBound(1.0, 0.0, 1.0, 2.5, 0.0)));   // inside the photon orbit
}

TEST(RedshiftCull, TheSkyUnderItsThresholdIsUnderEpsForEveryColourAndTemperature)
{
    const double eps = kRedshiftCullExactEps, L = kRedshiftCullSkyMax;
    const double g = SkyCullG(eps, L);
    EXPECT_NEAR(L * PlanckShift(0.610, 40000.0, g), eps, eps * 1e-9);   // tight for the worst case
    for (const double lambda : {0.610, 0.550, 0.465})
        for (double T = 1000.0; T <= 40000.0; T *= 1.3)
            EXPECT_LE(L * PlanckShift(lambda, T, 0.999 * g), eps) << lambda << " " << T;
}

TEST(RedshiftCull, TheDiskUnderTheThresholdIsUnderEps)
{
    const GpuBlackHole bh  = DefaultHole();
    const double       eps = RedshiftCullDisplayEps(0.0);
    const float        pT  = RedshiftCullPt(bh, eps);
    ASSERT_GT(pT, 1.0f);
    const double G = DiskBlueshiftBound(1.0, bh.spinAndRadii.x, 1.0, bh.diskParams.y, bh.diskParams.z, bh.diskLook2.w);
    ASSERT_TRUE(std::isfinite(G));
    const double g = G / pT;
    EXPECT_LE(g * g * g * g * DiskRadianceBound(bh), eps);
    // Brighter display or a brighter disk: fewer rays culled.
    EXPECT_GT(RedshiftCullPt(bh, RedshiftCullDisplayEps(4.0)), pT);
    EXPECT_GT(RedshiftCullPt(bh, kRedshiftCullExactEps), pT);
}

TEST(RedshiftCull, NothingIsCulledWithoutABound)
{
    const double eps = kRedshiftCullExactEps;
    EXPECT_EQ(RedshiftCullPt(DefaultHole(), 0.0), 0.0f);
    BlackHoleParams p;
    p.skyDoppler = 0.0f;                            // the sky is not shifted
    EXPECT_EQ(RedshiftCullPt(ToGpu(p), eps), 0.0f);
    p = {};
    p.diskDebug = 2;
    EXPECT_EQ(RedshiftCullPt(ToGpu(p), eps), 0.0f);
    p = {};
    p.starEnabled = true;
    EXPECT_EQ(RedshiftCullPt(ToGpu(p), eps), 0.0f);
    p = {};
    p.objEnabled = true;
    EXPECT_EQ(RedshiftCullPt(ToGpu(p), eps), 0.0f);
    p = {};
    p.diskInnerRadius = 1.0;                        // gas where no orbit bounds it
    p.spin = 0.0;
    EXPECT_EQ(RedshiftCullPt(ToGpu(p), eps), 0.0f);
}

TEST(RedshiftCull, HalfTheDopplerStrengthNeedsTheSquareOfTheRedshift)
{
    BlackHoleParams p;
    p.diskEnabled = false;
    const double full = RedshiftCullPt(ToGpu(p), kRedshiftCullExactEps);
    p.skyDoppler = 0.5f;
    const double half = RedshiftCullPt(ToGpu(p), kRedshiftCullExactEps);
    ASSERT_GT(full, 1.0);
    EXPECT_NEAR(half, full * full, full * full * 1e-4);
}

// The radius VR's "automatic" picks: the simulated headset (2240 rows over tangents +-1.22),
// spin 0.9, a quarter pixel, camera 1000 M out. The exact Schwarzschild bending leaves only the
// spin's higher orders, so the radius is about half of what the old series needed. The radius is
// checked against the integrator in Tests/TestWeakFieldKerr.cpp.
TEST(RedshiftCull, TheAutomaticFarFieldRadiusAtHeadsetPixelSizes)
{
    for (const float scale : {0.6f, 0.8f, 1.0f})
    {
        const float tol = 0.25f * 2.44f / (2240.0f * scale);
        const float b   = WeakFieldAutoB(0.9f, tol, 1.0f, 1000.0f);
        EXPECT_GT(b, 8.0f);
        EXPECT_LT(b, 0.6f * std::cbrt(15.0f * 3.14159265f * 0.9f / tol));   // well under the old radius
        EXPECT_LT(b, 30.0f);
        EXPECT_LT(WeakFieldModelError(0.9f, b, 1000.0f), 1.0001f * tol);
    }
    EXPECT_EQ(WeakFieldAutoB(0.0f, 1.0f, 30.0f, 1000.0f), 30.0f);   // the floor
    EXPECT_EQ(WeakFieldAutoB(0.0f, 1.0f, 1.0f, 1000.0f), 8.0f);     // the exact bending needs B >= 8 M
}
