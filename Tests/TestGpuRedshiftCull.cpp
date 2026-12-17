// TestGpuRedshiftCull.cpp - the shipped shader's redshift factors against the bounds the
// preview's redshift cull rests on (BlackHole/RedshiftCull.h). Device from Tests/GpuHarness.h.

#include "GpuHarness.h"

#include "BlackHole/RedshiftCull.h"

#include <fmt/format.h>

using namespace bhr;
using namespace GpuHarness;

namespace {

// VolumeRedshift over random null momenta must not exceed the bound per unit p_t.
void CheckGasUnderItsBound(bool f32)
{
    std::mt19937 rng(11);
    std::normal_distribution<double> n;
    const double M = 1.0;
    for (const double a : {0.0, 0.9, -0.6})
        for (const double r : {6.5, 9.0, 20.0})
        {
            const double x  = std::sqrt(r * r + a * a);
            const double f  = 2.0 * M / r;
            const double lx = r * x / (r * r + a * a), ly = -a * x / (r * r + a * a);
            std::vector<In> in;
            for (int i = 0; i < 2000; ++i)
            {
                const double px = n(rng), py = n(rng), pz = n(rng), lp = lx * px + ly * py;
                const double A = -(1.0 + f), B = 2.0 * f * lp, C = px * px + py * py + pz * pz - f * lp * lp;
                const double root = std::sqrt(B * B - 4.0 * A * C);
                In c;
                c.v[0] = {M, a, r, 1.0};
                c.v[1] = {(i & 1 ? (-B + root) : (-B - root)) / (2.0 * A), px, py, pz};
                in.push_back(c);
            }
            const auto out = GpuContext::Get().Run(TEST_REDSHIFT, in, f32);
            ASSERT_EQ(out.size(), in.size());
            const double G = GasBlueshiftBound(M, a, 1.0, r, 0.0);
            double worst = 0.0;
            for (size_t i = 0; i < in.size(); ++i)
                worst = std::max(worst, out[i].v[0][1] * std::abs(in[i].v[1][0]));
            EXPECT_LE(worst, G * (1.0 + 1e-4)) << fmt::format("a {} r {}", a, r);
            EXPECT_GE(worst, G * 0.98) << fmt::format("a {} r {}", a, r);
        }
}

// SkyDopplerKS at the culling threshold leaves less than eps of the brightest sky assumed.
void CheckSkyUnderItsThreshold(bool f32)
{
    const double eps = kRedshiftCullExactEps, L = kRedshiftCullSkyMax;
    const double g = SkyCullG(eps, L);
    std::vector<In> in;
    for (const double br : {0.05, 0.3, 1.0, 3.0, 20.0})       // blue / red: cool to hot fits
    {
        In c;
        c.v[0] = {1.0, 1.0, br, g};
        c.v[1] = {1.0, 0.0, 0.0, 0.0};
        in.push_back(c);
    }
    const auto out = GpuContext::Get().Run(TEST_SKYDOPPLER, in, f32);
    ASSERT_EQ(out.size(), in.size());
    for (size_t i = 0; i < in.size(); ++i)
        for (int k = 0; k < 3; ++k)
            EXPECT_LE(out[i].v[0][k] / std::max(1.0, in[i].v[0][2]) * L, eps * 1.01) << i << " channel " << k;
}

} // namespace

TEST(GpuShaders, RedshiftCullBoundsHold)
{
    REQUIRE_GPU();
    CheckGasUnderItsBound(false);
    CheckSkyUnderItsThreshold(false);
}

TEST(GpuShadersF32, RedshiftCullBoundsHold)
{
    REQUIRE_GPU();
    CheckGasUnderItsBound(true);
    CheckSkyUnderItsThreshold(true);
}

// Ahead of a fast camera the sky's Planck ratio is unbounded: a reddish pixel is fitted at the
// 1000 K floor and its red gain is 1.6e8 at g = 5, 2.5e10 at g = 45. The result is stored in
// rgba16f targets (largest finite value 65504): unclamped it became Inf there, then NaN in the
// tone map and the bloom. The shifted sky must stay finite and at most 60000, the clamp the sky
// itself uses before the shift (SkyModel.hlsli), and a channel that is 0 must stay 0.
void CheckShiftedSkyStaysInHalfRange(bool f32)
{
    std::vector<In> in;
    for (const double g : {5.0, 45.0, 1e3, 1e30})
        for (const D4 c : {D4{1.0, 0.05, 1e-4, 0}, D4{1.0, 0.3, 0.01, 0}, D4{0.5, 0.0, 0.0, 0}, D4{60000.0, 3e4, 1e4, 0}})
        {
            In i;
            i.v[0] = {c[0], c[1], c[2], g};
            i.v[1] = {1.0, 0.0, 0.0, 0.0};
            in.push_back(i);
        }
    const auto out = GpuContext::Get().Run(TEST_SKYDOPPLER, in, f32);
    for (size_t i = 0; i < in.size(); ++i)
        for (int k = 0; k < 3; ++k)
        {
            const double v = out[i].v[0][k];
            EXPECT_TRUE(std::isfinite(v)) << "case " << i << " channel " << k << " g " << in[i].v[0][3];
            EXPECT_GE(v, 0.0) << "case " << i << " channel " << k;
            EXPECT_LE(v, 60000.0 * (1.0 + std::ldexp(1.0, -22))) << "case " << i << " channel " << k << " g " << in[i].v[0][3];   // 2 float roundings of the scale
            if (in[i].v[0][k] == 0.0) EXPECT_EQ(v, 0.0) << "case " << i << " channel " << k;
        }
}

TEST(GpuShaders, ShiftedSkyStaysInHalfRange)
{
    REQUIRE_GPU();
    CheckShiftedSkyStaysInHalfRange(false);
}

TEST(GpuShadersF32, ShiftedSkyStaysInHalfRange)
{
    REQUIRE_GPU();
    CheckShiftedSkyStaysInHalfRange(true);
}
