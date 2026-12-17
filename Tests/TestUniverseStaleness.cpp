// Universe/StarStaleness.h against the closed forms of the design (rate, bound, interval table)
// and against an explicit Lorentz boost of the photon; plus the single-precision origin check
// that motivates keeping star positions relative to a reference.

#include "Universe/StarStaleness.h"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdint>

using namespace bhr::universe::stale;

namespace {

using V3 = std::array<double, 3>;

double Dot(const V3& a, const V3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
V3     Unit(V3 v)
{
    const double l = std::sqrt(Dot(v, v));
    return {v[0] / l, v[1] / l, v[2] / l};
}

// The apparent direction (to the star) for an observer moving along +z at speed beta, from the
// photon's 4-momentum boosted explicitly: k = (1, -n_rest), E' = g (E - beta kz), kz' = g (kz - beta E).
V3 Apparent(const V3& nRest, double beta)
{
    const double g = 1.0 / std::sqrt(1.0 - beta * beta);
    const V3     k = {-nRest[0], -nRest[1], -nRest[2]};
    const double e = g * (1.0 - beta * k[2]);
    const double kz = g * (k[2] - beta);
    return {-k[0] / e, -k[1] / e, -kz / e};
}

double Angle(const V3& a, const V3& b)
{
    const V3 c = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    return std::atan2(std::sqrt(Dot(c, c)), Dot(a, b));
}

} // namespace

// Moving the observer by dx along the motion axis moves the apparent direction of a star at
// rest-frame distance d by dx sin(theta') / d (theta' the camera-frame angle from the motion
// axis), for every speed: the aberration magnification and the time dilation cancel.
TEST(StarStaleness, ApparentParallaxIsDisplacementTimesSineOverDistance)
{
    const double d = 1.0, dx = 1e-7;
    for (double beta : {0.0, 0.3, 0.9, 0.99, 0.99999})
        for (double theta : {0.4, 1.0, 1.7, 2.6})
        {
            const V3 s  = {d * std::sin(theta), 0.0, d * std::cos(theta)};
            const V3 n0 = Unit(s);
            const V3 n1 = Unit({s[0], s[1], s[2] - dx});    // the observer moved +z by dx
            const V3 a0 = Apparent(n0, beta), a1 = Apparent(n1, beta);
            const double thetaPrime = std::acos(a0[2]);
            const double expected   = dx * std::sin(thetaPrime) / d;
            EXPECT_NEAR(Angle(a0, a1) / expected, 1.0, 2e-5) << "beta " << beta << " theta " << theta;
        }
}

// The rapidity change moves a star by sin(theta') independent of its distance (the remap is free).
TEST(StarStaleness, AberrationChangeIsDistanceIndependent)
{
    const double theta = 1.3, dEta = 1e-6;
    const V3     n   = {std::sin(theta), 0.0, std::cos(theta)};
    const double b0  = std::tanh(1.2), b1 = std::tanh(1.2 + dEta);
    const V3     a0  = Apparent(n, b0), a1 = Apparent(n, b1);
    EXPECT_NEAR(Angle(a0, a1) / (dEta * std::sin(std::acos(a0[2]))), 1.0, 1e-5);
}

TEST(StarStaleness, RateBoundAndIntervalAreConsistent)
{
    const double gb = 7.0, sinT = 0.6, d = 3.0e16;
    const double rate = ApparentRate(gb, sinT, d);
    // Moving at the bound for eps / rate seconds uses the position bound exactly.
    const double t  = StaleInterval(d, kPixelEps, gb, sinT);
    EXPECT_NEAR(rate * t, kPixelEps, 1e-15);
    EXPECT_NEAR(gb * kLightSpeed * t, PositionBound(d, kPixelEps, sinT), 1e-3);
    EXPECT_GT(PositionBound(d, kPixelEps, 0.01), PositionBound(d, kPixelEps, 1.0));   // near the apex it is looser
    EXPECT_DOUBLE_EQ(FluxBound(100.0, 1.0 / 128.0), 100.0 / 256.0);
}

// The design's table (ship time, eps 2.5e-4, worst direction), two significant digits.
TEST(StarStaleness, IntervalTableMatchesTheDesign)
{
    constexpr double year = 365.25 * 86400.0, day = 86400.0, ly = 9.4607304725808e15;
    auto interval = [&](double gammaBeta, double dM) { return StaleInterval(dM, kPixelEps, gammaBeta, 1.0); };
    EXPECT_NEAR(interval(1.5 / kLightSpeed, 4.2 * ly) / year, 2.1e5, 0.03 * 2.1e5);   // walking
    EXPECT_NEAR(interval(0.1 / std::sqrt(1 - 0.01), 100 * kParsec) / day, 296.0, 0.03 * 296.0);
    const double gb99 = 0.99 / std::sqrt(1.0 - 0.99 * 0.99);
    EXPECT_NEAR(interval(gb99, 4.2 * ly) / 60.0, 79.0, 0.03 * 79.0);
    EXPECT_NEAR(interval(gb99, 1000 * kParsec) / day, 42.0, 0.03 * 42.0);
    EXPECT_NEAR(interval(gb99, 40000 * kParsec) / year, 4.6, 0.03 * 4.6);
    // A refresh every 11 ms at the 4.2 ly shell needs a proper velocity of about 3e6.
    const double need = PositionBound(4.2 * ly, kPixelEps) / (0.011 * kLightSpeed);
    EXPECT_NEAR(need / 3.0e6, 1.0, 0.05);
}

TEST(StarStaleness, ShellsBudgetsAndCloseList)
{
    EXPECT_EQ(ShellOf(0.5), 0u);
    EXPECT_EQ(ShellOf(1.3), 0u);
    EXPECT_EQ(ShellOf(4.99), 0u);
    EXPECT_EQ(ShellOf(5.0), 1u);
    EXPECT_EQ(ShellOf(1e9), kShellInnerPc.size() - 1);
    for (std::size_t i = 1; i < kShellInnerPc.size(); ++i)
        EXPECT_GT(kShellInnerPc[i], 3.5 * kShellInnerPc[i - 1]);
    // Lists tolerate 180 times the displacement of cached values.
    EXPECT_NEAR(ShellBudgetPc(0, true) / ShellBudgetPc(0, false), 180.0, 1e-9);
    // A star at the close-list distance moves exactly the bin margin over the budget.
    const double budget = ShellBudgetPc(0, true);
    EXPECT_NEAR(budget / CloseListDistance(budget), kBinEps, 1e-15);
}

TEST(StarStaleness, LatencyPredictionAndEyes)
{
    EXPECT_DOUBLE_EQ(PredictedPosition(10.0, 2.0, 4.0, 0.5), 10.0 + 1.0 + 0.5);
    EXPECT_FALSE(MustStartRebuild(0.1, 1.0, 1.0, 0.1));
    EXPECT_TRUE(MustStartRebuild(0.9, 1.0, 1.0, 0.1));
    EXPECT_TRUE(EyesShare(0.064 * 1e9, 1.3));       // a 64 mm IPD at world scale 1e9
    EXPECT_FALSE(EyesShare(1e15, 1.3));
}

// The risk the design flags: the star field's observer origin is a float32 of the hole's
// position in the galaxy (8.2 kpc from the centre). One ulp there is 2^-10 pc; a star at d
// jumps by ulp / d when the origin steps. Stars the near-star stream carries (< 30 pc) are
// stored relative to the camera in double and are not affected; the hashed stars beyond it
// see at most ulp / 30 pc, well under the pixel bound; but without the near stars (or with a
// radius shrunk in the dense bulge) a star at 1.3 pc would jump by 0.75 mrad, three pixel
// bounds. This pins those numbers.
TEST(StarStaleness, Float32ObserverOriginQuantisesParallaxNearTheSun)
{
    const double origin = 8200.0;                       // pc from the galactic centre
    const float  ulpF   = std::nextafter(static_cast<float>(origin), 1e9f) - static_cast<float>(origin);
    const double ulp    = static_cast<double>(ulpF);
    EXPECT_NEAR(ulp, std::ldexp(1.0, -10), 1e-12);

    // Walk 1e-3 pc in 1e-5 pc steps: the float origin takes at most 2 distinct values.
    std::array<float, 101> seen{};
    int distinct = 0;
    for (int i = 0; i <= 100; ++i)
    {
        seen[static_cast<std::size_t>(i)] = static_cast<float>(origin + 1e-5 * i);
        if (i == 0 || seen[static_cast<std::size_t>(i)] != seen[static_cast<std::size_t>(i - 1)])
            ++distinct;
    }
    EXPECT_LE(distinct, 2) << "the observer moved 100 steps, the float origin 1 or 2";

    const double jumpNear = ulp / 1.3;       // star at 1.3 pc (Proxima)
    const double jumpHash = ulp / 30.0;      // first hashed star outside the near-star stream
    EXPECT_GT(jumpNear, 2.5 * kPixelEps);    // quantised parallax: visible hop (0.75 px at 1 mrad/px)
    EXPECT_LT(jumpHash, 0.2 * kPixelEps);    // 0.03 px: invisible
    EXPECT_LT(0.5 * jumpNear, 2.0 * kPixelEps);
}
