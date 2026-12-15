#include "Physics/Geodesic.h"

#include <algorithm>
#include <cmath>

// Geodesic.cpp — the FP64 adaptive Dormand-Prince reference integrator only.
// The state, RHS, and fixed RK4 step are now header-only templates
// (Geodesic.h, float/double); this file keeps just DP45Step/Integrate, which
// are double-only (the preview path uses RK4Step, not the adaptive integrator).
// detail::axpy is the templated helper from the header.

namespace bhr::physics {

namespace {

// ---------------------------------------------------------------------------
// Dormand-Prince 5(4) coefficients.
// ---------------------------------------------------------------------------

// Nodes (c) are implicit in the a-rows below; only a, b5, b4 are needed.
// constexpr (not const): these namespace-scope constants are referenced from the
// BHR_HD DP45Step, so device code must see them — a plain `const` is host-only and
// nvcc errors with "identifier undefined in device code".
constexpr double a21 = 1.0 / 5.0;
constexpr double a31 = 3.0 / 40.0,      a32 = 9.0 / 40.0;
constexpr double a41 = 44.0 / 45.0,     a42 = -56.0 / 15.0,    a43 = 32.0 / 9.0;
constexpr double a51 = 19372.0 / 6561.0, a52 = -25360.0 / 2187.0,
                 a53 = 64448.0 / 6561.0, a54 = -212.0 / 729.0;
constexpr double a61 = 9017.0 / 3168.0, a62 = -355.0 / 33.0,   a63 = 46732.0 / 5247.0,
                 a64 = 49.0 / 176.0,    a65 = -5103.0 / 18656.0;
constexpr double a71 = 35.0 / 384.0,    a72 = 0.0,             a73 = 500.0 / 1113.0,
                 a74 = 125.0 / 192.0,   a75 = -2187.0 / 6784.0, a76 = 11.0 / 84.0;

// 5th-order solution weights (== a7 row, FSAL).
constexpr double b1 = a71, b2 = a72, b3 = a73, b4 = a74, b5 = a75, b6 = a76, b7 = 0.0;
// 4th-order embedded weights.
constexpr double bh1 = 5179.0 / 57600.0,  bh2 = 0.0,            bh3 = 7571.0 / 16695.0,
                 bh4 = 393.0 / 640.0,     bh5 = -92097.0 / 339200.0,
                 bh6 = 187.0 / 2100.0,    bh7 = 1.0 / 40.0;

} // namespace

StepReport DP45Step(const GeoState& s, double M, double a,
                    double h, const IntegratorConfig& cfg)
{
    GeoState k1 = Rhs(s, M, a);
    GeoState k2 = Rhs(detail::axpy(s, h * a21, k1), M, a);

    GeoState s3 = s; s3.x = s.x + h * (a31 * k1.x + a32 * k2.x);
                     s3.p = s.p + h * (a31 * k1.p + a32 * k2.p);
                     s3.lambda = s.lambda + h * (a31 + a32);
    GeoState k3 = Rhs(s3, M, a);

    GeoState s4 = s; s4.x = s.x + h * (a41 * k1.x + a42 * k2.x + a43 * k3.x);
                     s4.p = s.p + h * (a41 * k1.p + a42 * k2.p + a43 * k3.p);
                     s4.lambda = s.lambda + h * (a41 + a42 + a43);
    GeoState k4 = Rhs(s4, M, a);

    GeoState s5 = s; s5.x = s.x + h * (a51 * k1.x + a52 * k2.x + a53 * k3.x + a54 * k4.x);
                     s5.p = s.p + h * (a51 * k1.p + a52 * k2.p + a53 * k3.p + a54 * k4.p);
                     s5.lambda = s.lambda + h * (a51 + a52 + a53 + a54);
    GeoState k5 = Rhs(s5, M, a);

    GeoState s6 = s; s6.x = s.x + h * (a61 * k1.x + a62 * k2.x + a63 * k3.x + a64 * k4.x + a65 * k5.x);
                     s6.p = s.p + h * (a61 * k1.p + a62 * k2.p + a63 * k3.p + a64 * k4.p + a65 * k5.p);
                     s6.lambda = s.lambda + h * (a61 + a62 + a63 + a64 + a65);
    GeoState k6 = Rhs(s6, M, a);

    // 5th-order solution.
    GeoState y5;
    y5.x = s.x + h * (b1 * k1.x + b3 * k3.x + b4 * k4.x + b5 * k5.x + b6 * k6.x);
    y5.p = s.p + h * (b1 * k1.p + b3 * k3.p + b4 * k4.p + b5 * k5.p + b6 * k6.p);
    y5.lambda = s.lambda + h;

    GeoState k7 = Rhs(y5, M, a);   // FSAL stage at the 5th-order endpoint

    // 4th-order embedded solution (for the error estimate).
    GeoState y4;
    y4.x = s.x + h * (bh1 * k1.x + bh3 * k3.x + bh4 * k4.x + bh5 * k5.x + bh6 * k6.x + bh7 * k7.x);
    y4.p = s.p + h * (bh1 * k1.p + bh3 * k3.p + bh4 * k4.p + bh5 * k5.p + bh6 * k6.p + bh7 * k7.p);

    // Scaled RMS error norm over the 8 state components.
    double sumsq = 0.0;
    int    n = 0;
    auto accum = [&](double y5c, double y4c, double y0c)
    {
        double sc = cfg.absTol + cfg.relTol * std::max(std::abs(y0c), std::abs(y5c));
        double e  = (y5c - y4c) / sc;
        sumsq += e * e;
        ++n;
    };
    for (int i = 0; i < 4; ++i) accum(y5.x[i], y4.x[i], s.x[i]);
    for (int i = 0; i < 4; ++i) accum(y5.p[i], y4.p[i], s.p[i]);
    double errNorm = std::sqrt(sumsq / std::max(1, n));

    StepReport rep;
    rep.next     = y5;
    rep.errNorm  = errNorm;
    rep.accepted = (errNorm <= 1.0);
    return rep;
}

IntegrationResult Integrate(const GeoState& s0, double M, double a,
                            const IntegratorConfig& cfg)
{
    IntegrationResult res;
    GeoState s = s0;
    double h = cfg.hInit;

    const double rPlus   = OuterHorizon(M, a);
    const double rCapture = rPlus * (1.0 + cfg.epsHorizon);
    const double rEsc2   = cfg.rEscape * cfg.rEscape;

    // Hairer dopri5 PI controller parameters.
    const double beta   = 0.04;
    const double alpha  = 0.2 - 0.75 * beta;   // 1/5 - 0.75 beta
    const double safety = 0.9;
    const double facMin = 0.2, facMax = 10.0;
    double errPrev = 1e-4;

    auto kerrR = [&](const GeoState& st) {
        return KerrRadius(DVec3(st.x[1], st.x[2], st.x[3]), a);
    };
    auto rho2 = [&](const GeoState& st) {
        return st.x[1]*st.x[1] + st.x[2]*st.x[2] + st.x[3]*st.x[3];
    };

    res.rMin = kerrR(s);

    for (int step = 0; step < cfg.maxSteps; ++step)
    {
        // Step ceiling near the horizon: h <= kappa (r - r_+) (section 4.2).
        double rNow = kerrR(s);
        double ceil = 0.1 * std::max(rNow - rPlus, cfg.hMin);
        if (h > ceil) h = ceil;
        if (h < cfg.hMin) h = cfg.hMin;

        StepReport rep = DP45Step(s, M, a, h, cfg);

        // Independent null-constraint guard (section 4.2): reject and halve.
        bool nullOk = NullError(rep.next, M, a) < cfg.nullTol || !rep.accepted;
        if (!rep.accepted || !nullOk)
        {
            ++res.rejected;
            if (!nullOk)
            {
                h *= 0.5;
            }
            else
            {
                double fac = safety * std::pow(rep.errNorm, -alpha)
                                    * std::pow(errPrev, beta);
                fac = std::clamp(fac, facMin, 1.0);
                h *= fac;
            }
            if (h <= cfg.hMin)
            {
                res.outcome = Outcome::Stuck;
                res.state   = s;
                return res;
            }
            continue;
        }

        // Accept.
        s = rep.next;
        ++res.steps;
        res.rMin    = std::min(res.rMin, kerrR(s));
        res.maxNull = std::max(res.maxNull, NullError(s, M, a));

        // Termination (priority order, section 4.3).
        if (kerrR(s) <= rCapture)
        {
            res.outcome = Outcome::Captured;
            res.state   = s;
            return res;
        }
        if (rho2(s) >= rEsc2)
        {
            res.outcome = Outcome::Escaped;
            res.state   = s;
            return res;
        }

        // PI step-size update for the next step.
        double fac = safety * std::pow(rep.errNorm, -alpha) * std::pow(errPrev, beta);
        fac = std::clamp(fac, facMin, facMax);
        h *= fac;
        errPrev = std::max(rep.errNorm, 1e-10);
    }

    res.outcome = Outcome::MaxSteps;
    res.state   = s;
    return res;
}

} // namespace bhr::physics
