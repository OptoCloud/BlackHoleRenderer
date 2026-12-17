#pragma once

// Physics/ShipCoast.h - the coasting (unforced) flight of the ship with gravity on, integrated
// so that an orbit keeps its parameters.
//
// The ship is a timelike geodesic of the Hamiltonian H = 1/2 g^{mu nu}(x) p_mu p_nu = -1/2
// (Physics/Geodesic.h). Its constants of motion are E = -p_t, L_z = x p_y - y p_x, the mass
// shell H and (Kerr) the Carter constant. The integrator here is chosen to keep them:
//
// - Gauss-Legendre collocation with 3 stages (implicit Runge-Kutta, order 6). It is
//   symplectic, so the errors of H and the Carter constant stay bounded and oscillate instead of
//   growing, and it keeps every linear and quadratic first integral exactly: E (p_t does not
//   change, dp_t = 0 identically) and L_z (bilinear in x and p) to round-off at any step size.
// - A fixed step in a fictitious time s with dtau = G(r) ds, G = r^(3/2) / sqrt(M) for a bound
//   orbit (a Poincare time transformation of the Hamiltonian, K = G (H + 1/2), which keeps the
//   map symplectic). Every orbit then gets the same number of steps per revolution, at r = 6 M
//   as at r = 1e6 M, and an eccentric orbit gets short steps at periapsis and long ones at
//   apoapsis. An unbound ship gets G ~ r / speed far out (detail::ShipCoastTimeScale). G depends on r
//   only, so L_z stays a quadratic invariant of K.
// - The committed state only ever advances by whole steps of one coast (a run with no
//   thrust), on a grid in s fixed when the coast starts. Where the ship is at a frame's
//   instant is a separate partial step from the last grid point that is shown but never
//   integrated from. So the orbit does not depend on the frame rate or the time rate, and
//   nothing is projected, renormalised or damped while coasting.
// - Increments are summed with compensation (Kahan), so the sums add no round-off of their own;
//   what is left, the rounding of each step's increment, adds up like a random walk
//   (~eps sqrt(steps) for L_z).
// - The ship stops at stopFactor times the outer horizon: the instant shown is never inside it.

#include "Physics/Geodesic.h"
#include "Physics/KerrSchild.h"
#include "Utils/Math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace bhr::physics {

// Phase-space point of the coasting ship: position, spatial covariant momentum, and the proper
// time it was reached at (relative to the start of the coast). p_t is constant over a coast.
struct ShipPhase
{
    DVec3  x{0.0};
    DVec3  p{0.0};
    double tau = 0.0;
};

// Steps per revolution of a circular orbit (any radius): ds = 2 pi / kShipStepsPerOrbit.
inline constexpr double kShipStepsPerOrbit = 256.0;
// Most fixed-point iterations of one step (round-off is reached in about 10 to 20).
inline constexpr int kShipMaxIterations = 40;

namespace detail {

// Gauss-Legendre, 3 stages: nodes c, weights b, matrix A (Hairer, Lubich and Wanner, Geometric
// Numerical Integration, II.1.3). s15 = sqrt(15).
inline constexpr double kS15 = 3.87298334620741688518;
inline constexpr std::array<double, 3> kGlB{5.0 / 18.0, 4.0 / 9.0, 5.0 / 18.0};
inline constexpr std::array<std::array<double, 3>, 3> kGlA{{
    {5.0 / 36.0,               2.0 / 9.0 - kS15 / 15.0, 5.0 / 36.0 - kS15 / 30.0},
    {5.0 / 36.0 + kS15 / 24.0, 2.0 / 9.0,               5.0 / 36.0 - kS15 / 24.0},
    {5.0 / 36.0 + kS15 / 30.0, 2.0 / 9.0 + kS15 / 15.0, 5.0 / 36.0},
}};

// The time scale G(r) = r^(3/2) / sqrt(M + k r), k = max(E^2 - 1, 0), and dG/dr. Bound (k = 0):
// the Kepler time scale, r^(3/2) / sqrt(M). Unbound: at large r the ship moves at the proper
// speed sqrt(k) (E = gamma at infinity), and G tends to r / sqrt(k), the time to cross its own
// radius, so a step still moves it by a fixed fraction of r. E is constant over a coast, so G is a
// function of r alone and L_z stays a quadratic invariant of K.
struct ShipTimeScale
{
    double G, dGdr;
};

inline ShipTimeScale ShipCoastTimeScale(double r, double pt, double M)
{
    const double m  = M > 0.0 ? M : 1.0;
    const double k  = std::max(pt * pt - 1.0, 0.0);
    const double w  = m + k * r;
    const double sr = std::sqrt(r);
    const double iw = 1.0 / std::sqrt(w);
    // dG/dr = r^(1/2) (3/2 M + k r) / w^(3/2)
    return ShipTimeScale{r * sr * iw, sr * (1.5 * m + k * r) * iw / w};
}

// d/ds of (x, p, tau) for K = G(r) (H + 1/2): the geodesic flow scaled by G, plus the term
// -(H + 1/2) grad G that makes it Hamiltonian (it vanishes on the mass shell).
struct ShipRate
{
    DVec3  x, p;
    double tau;
};

inline ShipRate ShipCoastRate(const DVec3& x, const DVec3& p, double pt, double M, double a)
{
    const GeoState  s  = MakeState<double>(x, DVec4(pt, p.x, p.y, p.z));
    const GeoState  k  = Rhs<double>(s, M, a);
    const double    H  = 0.5 * (pt * k.x[0] + p.x * k.x[1] + p.y * k.x[2] + p.z * k.x[3]);
    // The gradient of G through r(x, y, z): r^4 - (rho^2 - a^2) r^2 - a^2 z^2 = 0 gives
    // dr/dx^i = (r^2 x, r^2 y, (r^2 + a^2) z) / D, D = r (2 r^2 - rho^2 + a^2).
    const double r    = KerrRadius<double>(x, a);
    const ShipTimeScale g = ShipCoastTimeScale(r, pt, M);
    const double D    = r * (2.0 * r * r - glm::dot(x, x) + a * a);
    const double gr   = D != 0.0 ? g.dGdr / D : 0.0;
    const DVec3  dG   = gr * DVec3(r * r * x.x, r * r * x.y, (r * r + a * a) * x.z);
    const double off  = H + 0.5;
    ShipRate out;
    out.x   = g.G * DVec3(k.x[1], k.x[2], k.x[3]);
    out.p   = g.G * DVec3(k.p[1], k.p[2], k.p[3]) - off * dG;
    out.tau = g.G;
    return out;
}

} // namespace detail

// The increment of one Gauss-Legendre step of fictitious time ds from (x, p): the stage
// equations are solved by fixed-point iteration to round-off (ok = false when they did not
// converge; the increment is then the last iterate, and the caller treats it as a failure).
struct ShipStep
{
    DVec3  dx{0.0}, dp{0.0};
    double dtau = 0.0;
    bool   ok   = false;
};

// Stage rates of a step, to start the next solve of a nearby step from (warm start).
struct ShipStages
{
    std::array<detail::ShipRate, 3> k{};
    bool set = false;
};

inline ShipStep ShipCoastStep(const DVec3& x, const DVec3& p, double pt, double ds, double M, double a,
                              ShipStages* warm = nullptr)
{
    using detail::kGlA;
    using detail::kGlB;
    std::array<detail::ShipRate, 3> k{};
    if (warm && warm->set) k = warm->k;
    else                   k.fill(detail::ShipCoastRate(x, p, pt, M, a));
    ShipStep out;
    // Fixed-point iteration until round-off: stop when an iteration no longer changes the stage
    // rates, or changes them no less than the one before (Hairer, Lubich and Wanner, VIII.6).
    double prev = std::numeric_limits<double>::infinity();
    for (int it = 0; it < kShipMaxIterations; ++it)
    {
        std::array<detail::ShipRate, 3> kn{};
        double cx = 0.0, cp = 0.0, sx = 0.0, sp = 0.0;
        for (int i = 0; i < 3; ++i)
        {
            DVec3 zx(0.0), zp(0.0);
            for (int j = 0; j < 3; ++j)
            {
                zx += kGlA[i][j] * k[j].x;
                zp += kGlA[i][j] * k[j].p;
            }
            kn[i] = detail::ShipCoastRate(x + ds * zx, p + ds * zp, pt, M, a);
            for (int c = 0; c < 3; ++c)
            {
                cx = std::max(cx, std::abs(kn[i].x[c] - k[i].x[c]));
                cp = std::max(cp, std::abs(kn[i].p[c] - k[i].p[c]));
                sx = std::max(sx, std::abs(kn[i].x[c]));
                sp = std::max(sp, std::abs(kn[i].p[c]));
            }
        }
        const double tiny = std::numeric_limits<double>::min();
        const double change = std::max(cx / std::max(sx, tiny), cp / std::max(sp, tiny));
        const bool stalled = change == 0.0 || (change >= prev && change < 1e-12);
        if (change < prev || change == 0.0) k = kn;     // keep the better iterate
        out.ok = change < 1e-12;
        if (stalled) break;
        prev = change;
    }
    for (int i = 0; i < 3; ++i)
    {
        out.dx   += kGlB[i] * k[i].x;
        out.dp   += kGlB[i] * k[i].p;
        out.dtau += kGlB[i] * k[i].tau;
    }
    out.dx *= ds;
    out.dp *= ds;
    out.dtau *= ds;
    if (warm) { warm->k = k; warm->set = true; }
    return out;
}

// A coast: the committed grid point, its compensation terms, p_t and the fixed step.
struct ShipCoast
{
    ShipPhase at;                   // last grid point (tau from the start of the coast)
    DVec3     cx{0.0}, cp{0.0};     // Kahan compensation of at.x and at.p
    double    ctau = 0.0;
    double    pt   = 0.0;           // -E, constant over the coast
    double    ds   = 0.0;           // fictitious step, fixed for the whole coast
    double    lag  = 0.0;           // proper time from the grid point to the instant shown
    ShipStep  next;                 // the step from the grid point, once computed (next.dtau > 0)
    std::int64_t steps = 0;         // whole steps taken (round-off of L_z grows like sqrt(steps))
};

// Start a coast at (x, p) (p on the mass shell). The step is 2 pi / stepsPerOrbit, made smaller
// for a fast ship so a step moves it by at most 12.8 / stepsPerOrbit of its radius at the start
// (5 % at the app's 256 steps; the bound scales with the step, so a coarser grid stays the same
// method at a coarser resolution).
inline ShipCoast ShipCoastBegin(const DVec3& x, const DVec4& p, double M, double a,
                                double stepsPerOrbit = kShipStepsPerOrbit)
{
    ShipCoast c;
    c.at.x = x;
    c.at.p = DVec3(p[1], p[2], p[3]);
    c.pt = p[0];
    const double leap = glm::length(detail::ShipCoastRate(c.at.x, c.at.p, c.pt, M, a).x);
    c.ds = 2.0 * PI / stepsPerOrbit;
    if (leap > 0.0) c.ds = std::min(c.ds, (12.8 / stepsPerOrbit) * KerrRadius<double>(x, a) / leap);
    return c;
}

// Apply a step to the grid point with compensated summation.
inline void ShipCoastApply(ShipCoast& c, const ShipStep& s)
{
    const auto kahan = [](double& sum, double& comp, double inc) {
        const double y = inc - comp;
        const double t = sum + y;
        comp = (t - sum) - y;
        sum  = t;
    };
    for (int i = 0; i < 3; ++i)
    {
        kahan(c.at.x[i], c.cx[i], s.dx[i]);
        kahan(c.at.p[i], c.cp[i], s.dp[i]);
    }
    kahan(c.at.tau, c.ctau, s.dtau);
    ++c.steps;
}

// The state `lag` of proper time past the grid point: one partial step whose fictitious length
// is solved so that it covers exactly that proper time. Newton on tau(s) - lag, with
// dtau/ds = G at the step's end; it reaches round-off in two or three solves, each started from
// the stages of the last. Shown, never integrated from.
inline ShipPhase ShipCoastAt(const ShipCoast& c, double lag, double M, double a, bool* ok = nullptr)
{
    ShipPhase out = c.at;
    if (ok) *ok = true;
    if (!(lag > 0.0))
        return out;
    // First guess: the full step's proper time scaled, else the rate at the grid point.
    double s = c.next.dtau > 0.0 ? c.ds * lag / c.next.dtau
                                 : lag / detail::ShipCoastRate(c.at.x, c.at.p, c.pt, M, a).tau;
    ShipStages warm;
    ShipStep st;
    for (int it = 0; it < 8; ++it)
    {
        st = ShipCoastStep(c.at.x, c.at.p, c.pt, s, M, a, &warm);
        const double gEnd = detail::ShipCoastTimeScale(KerrRadius<double>(c.at.x + st.dx, a), c.pt, M).G;
        if (!(gEnd > 0.0)) break;
        const double step = (st.dtau - lag) / gEnd;
        if (!(std::abs(step) > 4e-16 * s)) break;
        s -= step;
    }
    if (ok) *ok = st.ok;
    out.x   = c.at.x + st.dx;
    out.p   = c.at.p + st.dp;
    out.tau = c.at.tau + lag;
    return out;
}

struct ShipCoastResult
{
    bool   captured = false;    // reached stopFactor * r+
    bool   ok       = true;     // every stage solve converged
    double tau      = 0.0;      // proper time flown this call
};

// Coast for dTau of proper time: whole grid steps while they fit, then the shown state as a
// partial step. At most maxSteps grid steps per call; past that the rest of dTau is dropped (the
// ship falls behind real time but stays on its orbit). A ship that reaches stopFactor * r+ is
// shown at that radius (the last instant outside it, found by bisection) and reported captured.
inline ShipCoastResult ShipCoastAdvance(ShipCoast& c, double dTau, double M, double a,
                                        ShipPhase& shown, double stopFactor = 1.02, int maxSteps = 4096)
{
    ShipCoastResult res;
    const double rStop = stopFactor * OuterHorizon<double>(M, a);
    const double tau0 = c.at.tau + c.lag;
    c.lag += dTau;
    for (int i = 0; i < maxSteps; ++i)
    {
        if (KerrRadius<double>(c.at.x, a) <= rStop) { res.captured = true; c.lag = 0.0; break; }
        if (!(c.next.dtau > 0.0))
            c.next = ShipCoastStep(c.at.x, c.at.p, c.pt, c.ds, M, a);
        const ShipStep st = c.next;
        res.ok = res.ok && st.ok;
        if (!(st.dtau > 0.0) || st.dtau > c.lag) break;
        // The step ends inside the stop radius: the crossing is in it, found below.
        if (KerrRadius<double>(c.at.x + st.dx, a) <= rStop) { c.lag = st.dtau; break; }
        ShipCoastApply(c, st);
        c.next = ShipStep{};
        c.lag -= st.dtau;
        if (i + 1 == maxSteps) c.lag = 0.0;
    }
    bool ok = true;
    shown = ShipCoastAt(c, c.lag, M, a, &ok);
    if (!res.captured && KerrRadius<double>(shown.x, a) <= rStop)
    {
        // The grid point is outside, the instant is not: bisect for the last instant outside.
        res.captured = true;
        double lo = 0.0, hi = c.lag;
        for (int i = 0; i < 50; ++i)
        {
            const double mid = 0.5 * (lo + hi);
            (KerrRadius<double>(ShipCoastAt(c, mid, M, a).x, a) > rStop ? lo : hi) = mid;
        }
        c.lag = lo;
        shown = ShipCoastAt(c, lo, M, a, &ok);
    }
    res.ok = res.ok && ok;
    res.tau = std::max(shown.tau - tau0, 0.0);
    return res;
}

} // namespace bhr::physics
