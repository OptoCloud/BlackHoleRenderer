#include <gtest/gtest.h>

#include "Physics/Ship.h"
#include "Physics/Particle.h"

#include <cmath>

using namespace bhr;
using namespace bhr::physics;

namespace {

double MassShellError(const DVec3& rel, const DVec4& p, double M, double a)
{
    return TimelikeError<double>(MakeState(rel, p), M, a);
}

} // namespace

// A ship released at rest falls toward the hole and stays on the mass shell.
TEST(Ship, ReleasedAtRestFallsIn)
{
    const double M = 1.0, a = 0.6;
    DVec3 rel(20.0, 0.0, 3.0);
    DVec4 p = ShipSeed(rel, DVec3(0.0), M, a);
    EXPECT_LT(MassShellError(rel, p, M, a), 1e-12);
    const double r0 = KerrRadius<double>(rel, a);
    for (int i = 0; i < 200; ++i)
        ShipAdvance(rel, p, 0.1, M, a);
    EXPECT_LT(KerrRadius<double>(rel, a), r0 - 0.4);
    EXPECT_LT(MassShellError(rel, p, M, a), 1e-9);
}

// A circular orbit of a non-rotating hole stays circular over one period, stepped in
// frame-sized pieces like the application does.
TEST(Ship, CircularOrbitStaysCircular)
{
    const double M = 1.0, a = 0.0, r = 10.0;
    const double omega = std::sqrt(M / (r * r * r));
    const double ut = 1.0 / std::sqrt(1.0 - 3.0 * M / r);
    DVec3 rel(r, 0.0, 0.0);
    DVec4 p = ShipSeed(rel, DVec3(0.0, r * omega * ut, 0.0), M, a);
    const double period = 2.0 * 3.14159265358979323846 / omega / ut;      // proper time
    const int n = 2000;
    double worst = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const ShipAdvanceResult res = ShipAdvance(rel, p, period / n, M, a);
        EXPECT_FALSE(res.captured);
        worst = std::max(worst, std::abs(glm::length(rel) - r));
    }
    EXPECT_LT(worst, 1e-3);
    EXPECT_NEAR(rel.x, r, 2e-2);            // back where it started
    EXPECT_NEAR(rel.y, 0.0, 5e-2);
    EXPECT_NEAR(ShipLocalSpeed(rel, p, M, a), r * omega / std::sqrt(1.0 - 2.0 * M / r), 1e-4);
}

// Thrust adds rapidity: the speed approaches c and never reaches it. No clamp is involved.
TEST(Ship, ThrustNeverReachesLightSpeed)
{
    const double M = 1.0, a = 0.9;
    const DVec3 rel(4000.0, 100.0, -50.0);              // far out: nearly flat
    DVec4 p = ShipSeed(rel, DVec3(0.0), M, a);
    for (int i = 0; i < 24; ++i)
        ShipThrust(p, rel, DVec3(0.0, 1.0, 0.0), 0.5, M, a);
    const double v = ShipLocalSpeed(rel, p, M, a);
    EXPECT_LT(v, 1.0);
    const double gamma = 1.0 / std::sqrt(1.0 - v * v);
    EXPECT_NEAR(gamma / std::cosh(12.0), 1.0, 0.01);    // rapidity 24 * 0.5
    EXPECT_LT(MassShellError(rel, p, M, a) / (gamma * gamma), 1e-9);

    // Braking takes it back to rest and stops there.
    for (int i = 0; i < 30; ++i)
        ShipBrake(p, rel, 0.5, M, a);
    EXPECT_LT(ShipLocalSpeed(rel, p, M, a), 1e-6);
}

// Near the hole the thrust still keeps the ship timelike.
TEST(Ship, ThrustNearTheHoleStaysTimelike)
{
    const double M = 1.0, a = 0.95;
    DVec3 rel(2.5, 0.5, 0.2);                           // inside the ergoregion's neighbourhood
    DVec4 p = ShipSeed(rel, DVec3(0.0), M, a);
    for (int i = 0; i < 50; ++i)
    {
        ShipThrust(p, rel, glm::normalize(DVec3(1.0, 0.3, 0.2)), 0.05, M, a);
        ShipAdvance(rel, p, 0.02, M, a);
        const double ut = ShipFourVelocity(rel, p, M, a).x;
        ASSERT_LT(MassShellError(rel, p, M, a) / (ut * ut), 1e-7);
        ASSERT_GT(ShipFourVelocity(rel, p, M, a).x, 0.0);          // future-directed
        ASSERT_LT(ShipLocalSpeed(rel, p, M, a), 1.0);
    }
}

// Flat space: parallel thrusts add rapidities exactly; a sideways thrust does not change
// the speed already held beyond what relativity allows.
TEST(Ship, FlatThrustAddsRapidity)
{
    DVec3 u(0.0);
    for (int i = 0; i < 20; ++i)
        u = FlatThrust(u, DVec3(1.0, 0.0, 0.0), 0.5);
    EXPECT_NEAR(u.x / std::sinh(10.0), 1.0, 1e-9);

    // Sideways thrust of rapidity w from speed u: gamma' = gamma cosh(w).
    const double g0 = std::sqrt(1.0 + glm::dot(u, u));
    const DVec3 u2 = FlatThrust(u, DVec3(0.0, 1.0, 0.0), 0.3);
    EXPECT_NEAR(std::sqrt(1.0 + glm::dot(u2, u2)) / (g0 * std::cosh(0.3)), 1.0, 1e-9);

    DVec3 b = u;
    for (int i = 0; i < 19; ++i) b = FlatBrake(b, 0.5);
    EXPECT_NEAR(glm::length(b), std::sinh(0.5), 1e-6);
    b = FlatBrake(b, 0.5);
    b = FlatBrake(b, 0.5);
    EXPECT_EQ(glm::length(b), 0.0);
}

// Braking near a spinning hole ends at rest in the hovering frame: fixed radius, turning
// with the frame dragging, and it stays put from there only by falling (no radial speed).
TEST(Ship, BrakeEndsHovering)
{
    const double M = 1.0, a = 0.9;
    const DVec3 rel(6.0, 1.0, 2.0);
    DVec4 p = ShipSeed(rel, DVec3(0.3, -0.2, 0.1), M, a);
    for (int i = 0; i < 40; ++i)
        ShipBrake(p, rel, 0.1, M, a);
    EXPECT_LT(ShipLocalSpeed(rel, p, M, a), 1e-7);
    const DVec4 u = ShipFourVelocity(rel, p, M, a);
    EXPECT_NEAR(u.w, 0.0, 1e-9);                                    // no motion along the spin axis
    EXPECT_NEAR(u.y * rel.x + u.z * rel.y, 0.0, 1e-9);              // none toward or away from the axis
    EXPECT_GT(rel.x * u.z - rel.y * u.y, 0.0);                      // dragged the way the hole spins
}

// The brake removes exactly the rapidity it is given, at any Lorentz factor. Written as
// u' = cosh(dw) u + sinh(dw) e with e = z - gamma u, it cancelled gamma^2-sized terms: from
// gamma ~ 1e3 the result lost its digits, and at 1e12 it overflowed.
TEST(Ship, BrakeIsExactAtAnyLorentzFactor)
{
    const double M = 1.0, a = 0.9;
    for (const double r : {6.0, 50.0, 1e6, 1e12})
        for (const double g0 : {10.0, 1e3, 1e6, 1e9, 1e12, 3e14})
        {
            const DVec3 rel = r * glm::normalize(DVec3(0.6, 0.8, 0.1));
            const DVec4 p0 = ShipSeed(rel, glm::normalize(DVec3(0.3, -0.5, 0.8)) * g0, M, a);
            const DVec4 z = ShipHoverObserver(rel, M, a);
            const auto gammaOf = [&](const DVec4& p) {
                return -Dot<double>(Metric<double>(rel, M, a), ShipFourVelocity(rel, p, M, a), z);
            };
            const double w = std::acosh(gammaOf(p0));
            for (const double frac : {0.1, 0.5, 0.9, 0.999})
            {
                DVec4 p = p0;
                ShipBrake(p, rel, frac * w, M, a);
                const double g = gammaOf(p);
                ASSERT_TRUE(std::isfinite(g)) << "r " << r << " gamma " << g0 << " frac " << frac;
                EXPECT_NEAR(std::acosh(std::max(g, 1.0)), (1.0 - frac) * w, 1e-9 * w)
                    << "r " << r << " gamma " << g0 << " frac " << frac;
            }
        }
}

// The gravity-on speed limit holds gamma (against the hovering observer) at the cap and keeps the
// direction of motion; under the cap it leaves the momentum untouched.
TEST(Ship, LimitGammaHoldsTheCapAndTheDirection)
{
    const double M = 1.0, a = 0.9, cap = 1e6;
    const DVec3 rel(40.0, -30.0, 10.0);
    const DVec4 z = ShipHoverObserver(rel, M, a);
    const DMat4 g = Metric<double>(rel, M, a);
    const auto gammaOf = [&](const DVec4& p) { return -Dot<double>(g, ShipFourVelocity(rel, p, M, a), z); };
    const DVec3 dir = glm::normalize(DVec3(0.3, -0.5, 0.8));
    for (const double g0 : {10.0, 1e9, 1e12, 3e14})
    {
        DVec4 p = ShipSeed(rel, dir * g0, M, a);
        const DVec4 before = p;
        const bool limited = ShipLimitGamma(p, rel, cap, M, a);
        EXPECT_EQ(limited, g0 > cap) << g0;
        if (!limited)
        {
            EXPECT_EQ(p, before);
            continue;
        }
        EXPECT_NEAR(gammaOf(p) / cap, 1.0, 1e-9) << g0;
        const DVec4 u = ShipFourVelocity(rel, p, M, a);
        EXPECT_NEAR(glm::dot(glm::normalize(DVec3(u.y, u.z, u.w)), dir), 1.0, 1e-9) << g0;
        EXPECT_LT(MassShellError(rel, p, M, a) / (cap * cap), 1e-9);
    }
}
