#include <gtest/gtest.h>

#include "Physics/Ship.h"
#include "Physics/ShipCoast.h"
#include "Physics/Particle.h"
#include "ShipOrbitReference.h"

#include <cmath>
#include <cstdint>
#include <vector>

using namespace bhr;
using namespace bhr::physics;

namespace {

double MassShellError(const DVec3& rel, const DVec4& p, double M, double a)
{
    return TimelikeError<double>(MakeState(rel, p), M, a);
}

// Coast for dTau from (rel, p), as one frame of the app does; returns the coast result.
ShipCoastResult Coast(ShipCoast& c, DVec3& rel, DVec4& p, double dTau, double M, double a)
{
    ShipPhase shown;
    const ShipCoastResult res = ShipCoastAdvance(c, dTau, M, a, shown);
    rel = shown.x;
    p   = DVec4(c.pt, shown.p.x, shown.p.y, shown.p.z);
    return res;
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
    ShipCoast c = ShipCoastBegin(rel, p, M, a);
    for (int i = 0; i < 200; ++i)
        Coast(c, rel, p, 0.1, M, a);
    EXPECT_LT(KerrRadius<double>(rel, a), r0 - 0.4);
    EXPECT_LT(MassShellError(rel, p, M, a), 1e-12);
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
    ShipCoast c = ShipCoastBegin(rel, p, M, a);
    for (int i = 0; i < n; ++i)
    {
        const ShipCoastResult res = Coast(c, rel, p, period / n, M, a);
        EXPECT_FALSE(res.captured);
        worst = std::max(worst, std::abs(glm::length(rel) - r));
    }
    // Order 6 at 256 steps per orbit: (2 pi / 256)^6 ~ 2e-10 per orbit before constants.
    EXPECT_LT(worst, 1e-9 * r);
    EXPECT_NEAR(rel.x, r, 1e-8 * r);        // back where it started
    EXPECT_NEAR(rel.y, 0.0, 1e-8 * r);
    EXPECT_NEAR(ShipLocalSpeed(rel, p, M, a), r * omega / std::sqrt(1.0 - 2.0 * M / r), 1e-12);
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
        ShipCoast c = ShipCoastBegin(rel, p, M, a);
        Coast(c, rel, p, 0.02, M, a);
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

// ---- The coasting orbit (Physics/ShipCoast.h) ----

namespace {

using test::OrbitConsts;
using test::OrbitConstsOf;

DVec4 Momentum(const ShipCoast& c) { return DVec4(c.pt, c.at.p.x, c.at.p.y, c.at.p.z); }

// Largest relative change of Q (against max(|Q0|, 1)) and of H over `orbits` revolutions of
// whole grid steps, split into the first and the last `window` revolutions.
struct Drift
{
    double qFirst = 0.0, qLast = 0.0, hFirst = 0.0, hLast = 0.0, lz = 0.0;
    bool   eExact = true;
    std::int64_t steps = 0;
};

Drift CoastDrift(const DVec3& x0, const DVec4& p0, double M, double a, double stepsPerOrbit,
                 int orbits, int window)
{
    ShipCoast c = ShipCoastBegin(x0, p0, M, a, stepsPerOrbit);
    const OrbitConsts k0 = OrbitConstsOf(x0, p0, M, a);
    const int steps = static_cast<int>(stepsPerOrbit) * orbits;
    const int split = static_cast<int>(stepsPerOrbit) * window;
    Drift d;
    for (int i = 0; i < steps; ++i)
    {
        ShipCoastApply(c, ShipCoastStep(c.at.x, c.at.p, c.pt, c.ds, M, a));
        const OrbitConsts k = OrbitConstsOf(c.at.x, Momentum(c), M, a);
        const double q = std::abs(k.Q - k0.Q) / std::max(std::abs(k0.Q), 1.0);
        const double h = std::abs(k.H - k0.H);
        if (i < split)          { d.qFirst = std::max(d.qFirst, q); d.hFirst = std::max(d.hFirst, h); }
        if (i >= steps - split) { d.qLast  = std::max(d.qLast, q);  d.hLast  = std::max(d.hLast, h); }
        d.lz = std::max(d.lz, std::abs(k.Lz - k0.Lz) / std::abs(k0.Lz));
        d.eExact = d.eExact && k.E == k0.E;
    }
    d.steps = c.steps;
    return d;
}

} // namespace

// E = -p_t and L_z are a linear and a quadratic first integral, and Gauss-Legendre collocation
// keeps both exactly: p_t is never changed, and L_z moves only by round-off, which adds up like
// a random walk over the steps (test::LzRoundOff).
TEST(ShipCoast, KeepsEnergyAndAngularMomentumToRoundOff)
{
    const double M = 1.0, a = 0.9;
    DVec3 x;
    const DVec4 p = test::EccentricOrbit(12.0, 0.5, M, a, 0.7, x);   // generic: inclined, eccentric
    const Drift d = CoastDrift(x, p, M, a, kShipStepsPerOrbit, 200, 20);
    EXPECT_TRUE(d.eExact);
    EXPECT_EQ(d.steps, 200 * static_cast<std::int64_t>(kShipStepsPerOrbit));
    EXPECT_LT(d.lz, test::LzRoundOff(d.steps));
}

// The mass shell H and the Carter constant Q are not quadratic, so they are kept only to the
// method's order, but symplectically: the error is bounded and does not grow. Order 6: halving
// the step divides the error by 2^6 = 64. At the app's 256 steps per orbit the bound is then
// the 24-step error times (24 / 256)^6 = 1.4e-6, under round-off.
TEST(ShipCoast, MassShellAndCarterConstantStayBoundedAtOrderSix)
{
    const double M = 1.0, a = 0.9;
    DVec3 x;
    const DVec4 p = test::EccentricOrbit(12.0, 0.5, M, a, 0.7, x);
    const Drift d24 = CoastDrift(x, p, M, a, 24.0, 4, 4);
    const Drift d48 = CoastDrift(x, p, M, a, 48.0, 4, 4);
    const double hRatio = d24.hFirst / d48.hFirst, qRatio = d24.qFirst / d48.qFirst;
    EXPECT_GT(hRatio, 32.0) << hRatio;          // 64 within a factor of two
    EXPECT_LT(hRatio, 128.0) << hRatio;
    EXPECT_GT(qRatio, 32.0) << qRatio;
    EXPECT_LT(qRatio, 128.0) << qRatio;

    // No secular growth over 200 orbits at the app's step: the last 20 orbits stay within twice
    // the first 20, and both under the order-6 bound or round-off (64 eps), whichever is larger.
    const Drift d = CoastDrift(x, p, M, a, kShipStepsPerOrbit, 200, 20);
    const double scale = std::pow(24.0 / kShipStepsPerOrbit, 6.0);
    const double roundOff = 64.0 * 2.2e-16;
    EXPECT_LT(d.hLast, 2.0 * d.hFirst + roundOff);
    EXPECT_LT(d.qLast, 2.0 * d.qFirst + roundOff);
    EXPECT_LT(d.hLast, std::max(d24.hFirst * scale, roundOff));
    EXPECT_LT(d.qLast, std::max(d24.qFirst * scale, roundOff));
}

namespace {

// Periapsis passages of an equatorial orbit: the azimuth (unwrapped) and the radius at each,
// found by bisection on the proper time of a partial step to dr/dtau = 0.
struct Periapses
{
    std::vector<double> phi, r;
};

Periapses FindPeriapses(const DVec3& x0, const DVec4& p0, double M, double a, int count)
{
    Periapses out;
    ShipCoast c = ShipCoastBegin(x0, p0, M, a);
    double turns = 0.0, prevPhi = std::atan2(x0.y, x0.x);
    double prevRate = test::RadialRate(x0, p0, M, a);
    for (int guard = 0; guard < 4096 * count && static_cast<int>(out.phi.size()) < count; ++guard)
    {
        const ShipCoast before = c;
        const ShipStep st = ShipCoastStep(c.at.x, c.at.p, c.pt, c.ds, M, a);
        ShipCoastApply(c, st);
        const double rate = test::RadialRate(c.at.x, Momentum(c), M, a);
        if (prevRate < 0.0 && rate >= 0.0)
        {
            double lo = 0.0, hi = st.dtau;
            ShipPhase at;
            for (int i = 0; i < 60; ++i)
            {
                const double mid = 0.5 * (lo + hi);
                at = ShipCoastAt(before, mid, M, a);
                (test::RadialRate(at.x, DVec4(c.pt, at.p.x, at.p.y, at.p.z), M, a) < 0.0 ? lo : hi) = mid;
            }
            double phi = std::atan2(at.x.y, at.x.x);
            double d = phi - prevPhi;
            if (d < -PI) d += 2.0 * PI;
            out.phi.push_back(turns + (prevPhi + d));
            out.r.push_back(KerrRadius<double>(at.x, a));
        }
        prevRate = rate;
        const double phi = std::atan2(c.at.x.y, c.at.x.x);
        if (phi - prevPhi < -PI) turns += 2.0 * PI;
        prevPhi = phi;
    }
    return out;
}

} // namespace

// Schwarzschild: the periapsis advances per radial period by the exact geodesic value
// 4 sqrt(P / (P - 6 + 2e)) K(4e / (P - 6 + 2e)) - 2 pi, in the strong field (P = 12, e = 0.5,
// 2.65 rad per orbit) and in the weak field (P = 1e4: 1.9e-3 rad, the textbook 6 pi M / P up to
// the next order (3 pi / 2)(18 + e^2) / P^2). The periapsis radius stays P / (1 + e).
// Tolerance: order-6 phase error at 256 steps per orbit, (2 pi / 256)^6 ~ 2e-10 rad per orbit,
// times a margin of 10.
TEST(ShipCoast, SchwarzschildPeriapsisAdvanceMatchesGeneralRelativity)
{
    const double M = 1.0;
    for (const double P : {12.0, 1e4})
    {
        const double e = 0.5;
        DVec3 x;
        const DVec4 p = test::EccentricOrbit(P, e, M, 0.0, 0.0, x);
        const int n = P < 100.0 ? 12 : 4;
        const Periapses pa = FindPeriapses(x, p, M, 0.0, n);
        ASSERT_EQ(static_cast<int>(pa.phi.size()), n) << P;
        const double advance = (pa.phi.back() - pa.phi.front()) / (n - 1) - 2.0 * PI;
        EXPECT_NEAR(advance, test::SchwarzschildPeriapsisAdvance(P, e), 2e-9) << P;
        if (P > 100.0)
            EXPECT_NEAR(advance, 6.0 * PI / P, 1.5 * PI * (18.0 + e * e) / (P * P) * 1.1) << P;
        for (const double r : pa.r)
            EXPECT_NEAR(r / (P / (1.0 + e)), 1.0, 1e-10) << P;
    }
}

// A circular orbit of a spinning hole keeps its radius over 100 revolutions.
TEST(ShipCoast, KerrCircularOrbitKeepsItsRadius)
{
    const double M = 1.0, a = 0.9, r = 8.0;
    DVec3 x;
    const DVec4 p = test::CircularOrbit(r, M, a, x);
    ShipCoast c = ShipCoastBegin(x, p, M, a);
    double worst = 0.0;
    for (int i = 0; i < 100 * static_cast<int>(kShipStepsPerOrbit); ++i)
    {
        ShipCoastApply(c, ShipCoastStep(c.at.x, c.at.p, c.pt, c.ds, M, a));
        worst = std::max(worst, std::abs(KerrRadius<double>(c.at.x, a) - r));
    }
    EXPECT_LT(worst, 1e-11 * r);
}

// The shown state does not depend on how the proper time was cut into frames: whole grid steps
// are the same steps, and the partial step to the instant is solved to round-off.
TEST(ShipCoast, ShownStateIsIndependentOfTheFrames)
{
    const double M = 1.0, a = 0.7;
    DVec3 x;
    const DVec4 p = test::EccentricOrbit(10.0, 0.4, M, a, 0.3, x);
    ShipCoast c1 = ShipCoastBegin(x, p, M, a), c2 = c1;
    ShipPhase s1, s2;
    double total = 0.0;
    for (int i = 0; i < 400; ++i)                   // uneven frames, 0.01 .. 3 M
    {
        const double dT = 0.01 + 2.99 * std::fmod(0.6180339887 * i, 1.0);
        ShipCoastAdvance(c1, dT, M, a, s1);
        total += dT;
    }
    for (int i = 0; i < 37; ++i)
        ShipCoastAdvance(c2, total / 37.0, M, a, s2);
    EXPECT_NEAR(s1.tau, s2.tau, 1e-12 * total);
    EXPECT_LT(glm::length(s1.x - s2.x), 1e-11 * glm::length(s1.x));
    EXPECT_LT(glm::length(s1.p - s2.p), 1e-11 * glm::length(s1.p));
}
