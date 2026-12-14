#pragma once

// Physics/Geodesic.h — null-geodesic integration as a first-order Hamiltonian
// system in Kerr-Schild spacetime.
//
//   H(x, p) = 1/2 g^{mu nu}(x) p_mu p_nu          (MUST stay ~ 0 along the ray)
//   dx^mu/dlambda =  dH/dp_mu = g^{mu nu} p_nu
//   dp_mu/dlambda = -dH/dx^mu = -1/2 (d_mu g^{ab}) p_a p_b
//
// The PRIMARY integration variable is the covariant momentum p_mu (section 2).
//
// PRECISION: the state + RHS + RK4 step are templated on the scalar type T
// (float preview / double final) and header-only, sharing one source across
// precisions (see KerrSchild.h). The adaptive Dormand-Prince integrator
// (DP45Step/Integrate) is the FP64 strong-field reference and stays double-only
// — the preview path uses the cheap fixed RK4Step, not the adaptive integrator.

#include "Physics/KerrSchild.h"
#include "Utils/GpuQualifiers.h"
#include "Utils/Math.h"

#include <cmath>
#include <limits>

namespace bhr::physics {

// State of one ray. Position and covariant momentum are the integrated state.
template<class T>
struct GeoStateT
{
    TVec4<T> x;          // position x^mu = (t, x, y, z)
    TVec4<T> p;          // covariant momentum p_mu  (PRIMARY variable)
    T        lambda = T(0); // affine parameter
};

// Double-precision alias for the FP64 reference / existing call sites.
using GeoState = GeoStateT<double>;

// ---- Metric helpers, written once ------------------------------------------------
// Inner product g(a, b) = g_{mu nu} a^mu b^nu (or g^{mu nu} a_mu b_nu with the inverse).
template<class T>
BHR_HD inline T Dot(const TMat4<T>& g, const TVec4<T>& a, const TVec4<T>& b)
{
    T s = T(0);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            s += g[i][j] * a[i] * b[j];
    return s;
}

// v_mu = g_{mu nu} v^nu and p^mu = g^{mu nu} p_nu. (The same loop; the two names say
// which metric the caller must pass.)
template<class T>
BHR_HD inline TVec4<T> Lower(const TMat4<T>& g, const TVec4<T>& vUp)
{
    TVec4<T> r(T(0));
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r[i] += g[i][j] * vUp[j];
    return r;
}

template<class T>
BHR_HD inline TVec4<T> Raise(const TMat4<T>& gInverse, const TVec4<T>& pDown)
{
    return Lower<T>(gInverse, pDown);
}

// p_t of a future-directed body of squared mass m2 (0 = photon, 1 = unit-mass body) from
// the spatial part of its covariant momentum: the root of g^{mu nu} p_mu p_nu = -m2 with
// E = -p_t > 0. g^{tt} < 0 everywhere in Kerr-Schild (t = const is spacelike), so there is
// always exactly one such root.
template<class T>
BHR_HD inline T SolvePt(const TMat4<T>& gi, const TVec4<T>& p, T m2)
{
    const T A = gi[0][0];
    T b = T(0), c = m2;
    for (int i = 1; i < 4; ++i)
    {
        b += gi[0][i] * p[i];
        for (int j = 1; j < 4; ++j) c += gi[i][j] * p[i] * p[j];
    }
    T disc = b * b - A * c;
    if (disc < T(0)) disc = T(0);
    return (-b + std::sqrt(disc)) / A;
}

// A state at coordinate time 0 and affine parameter 0, and the spatial position of one.
template<class T>
BHR_HD inline GeoStateT<T> MakeState(const TVec3<T>& pos, const TVec4<T>& p)
{
    GeoStateT<T> s;
    s.x = TVec4<T>(T(0), pos.x, pos.y, pos.z);
    s.p = p;
    s.lambda = T(0);
    return s;
}

template<class T>
BHR_HD inline TVec3<T> PosOf(const GeoStateT<T>& s)
{
    return TVec3<T>(s.x[1], s.x[2], s.x[3]);
}

namespace detail {
template<class T>
BHR_HD inline GeoStateT<T> axpy(const GeoStateT<T>& y, T h, const GeoStateT<T>& k) // y + h*k
{
    GeoStateT<T> r;
    r.x = y.x + h * k.x;
    r.p = y.p + h * k.p;
    r.lambda = y.lambda + h * k.lambda;
    return r;
}
} // namespace detail

// H = 1/2 g^{mu nu} p_mu p_nu  — the running null-constraint error.
template<class T>
BHR_HD inline T Hamiltonian(const GeoStateT<T>& s, T M, T a)
{
    return T(0.5) * Dot<T>(InverseMetric<T>(PosOf<T>(s), M, a), s.p, s.p);
}

// Dimensionless null-constraint error |H| / p_t^2.
template<class T>
BHR_HD inline T NullError(const GeoStateT<T>& s, T M, T a)
{
    T pt2 = s.p[0] * s.p[0];
    const T tiny = std::numeric_limits<T>::min();
    if (pt2 < tiny) pt2 = tiny;
    return std::abs(Hamiltonian<T>(s, M, a)) / pt2;
}

// Conserved quantities from the Cartesian state.
template<class T> BHR_HD inline T EnergyOf(const GeoStateT<T>& s)  { return -s.p[0]; }
template<class T> BHR_HD inline T AngMomZOf(const GeoStateT<T>& s) { return s.x[1] * s.p[2] - s.x[2] * s.p[1]; }

// Right-hand side dS/dlambda = (dx, dp).
template<class T>
BHR_HD inline GeoStateT<T> Rhs(const GeoStateT<T>& s, T M, T a)
{
    const TVec3<T> pos   = PosOf<T>(s);
    MetricDerivsT<T> dg  = InverseMetricDerivs<T>(pos, M, a);

    GeoStateT<T> ds;
    ds.x = Raise<T>(InverseMetric<T>(pos, M, a), s.p);   // dx^mu/dlambda = g^{mu nu} p_nu
    // dp_mu/dlambda = -1/2 (d_mu g^{ab}) p_a p_b   (d_t term is zero)
    for (int mu = 0; mu < 4; ++mu)
        ds.p[mu] = T(-0.5) * Dot<T>(dg.d[mu], s.p, s.p);

    ds.lambda = T(1);
    return ds;
}

// One fixed-step classical RK4 step given a PRECOMPUTED first stage k1 = Rhs(s).
// Splitting k1 out lets the caller (a) reuse it for adaptive step sizing and
// (b) retry the step at a smaller h without recomputing k1 (k1 is h-independent)
// — the hybrid null-guard in the trace relies on both.
template<class T>
BHR_HD inline GeoStateT<T> RK4StepK1(const GeoStateT<T>& s, T M, T a, T h,
                                     const GeoStateT<T>& k1)
{
    GeoStateT<T> k2 = Rhs<T>(detail::axpy<T>(s, T(0.5) * h, k1), M, a);
    GeoStateT<T> k3 = Rhs<T>(detail::axpy<T>(s, T(0.5) * h, k2), M, a);
    GeoStateT<T> k4 = Rhs<T>(detail::axpy<T>(s, h, k3), M, a);

    GeoStateT<T> out;
    out.x = s.x + (h / T(6)) * (k1.x + T(2) * k2.x + T(2) * k3.x + k4.x);
    out.p = s.p + (h / T(6)) * (k1.p + T(2) * k2.p + T(2) * k3.p + k4.p);
    out.lambda = s.lambda + h;
    return out;
}

// One fixed-step classical RK4 step (preview integrator + reference, 4.1).
template<class T>
BHR_HD inline GeoStateT<T> RK4Step(const GeoStateT<T>& s, T M, T a, T h)
{
    return RK4StepK1<T>(s, M, a, h, Rhs<T>(s, M, a));
}

// ---------------------------------------------------------------------------
// Adaptive step size for the fast fixed-RK4 march (the GPU/CPU trace path). A
// single forward step target — NOT a reject/retry controller — blended as the
// min of several physically-motivated bounds, so it stays warp-divergence-free
// on the GPU. The factors:
//   * curvature / gravity: bound the FRACTIONAL change of the momentum p_mu per
//     step, eps_c ||p|| / ||dp/dlambda||. dp/dlambda (= k1.p) is large exactly
//     where spacetime curves hard, so this alone refines in the strong field and
//     coarsens toward flat space — no radius threshold needed.
//   * speed: bound the SPATIAL leap dxMax / ||dx/dlambda|| (= k1.x) so fast
//     coordinate motion cannot jump over a thin feature.
//   * BH proximity: h <= kappaH (r - r_+), never overstep toward the horizon.
//   * disk proximity + DIRECTION: only refine near the equatorial plane when the
//     ray is actually approaching it (z * vz < 0) and is near the annulus —
//     moving away costs nothing.
// k1 MUST be Rhs(s) (the same stage RK4StepK1 will consume). Mesh/primitive
// proximity is the obvious next term (h <= kappaG * dist) once M9/M14 geometry
// exists — same approaching-only gate.
template<class T>
BHR_HD inline T AdaptiveStepSize(const GeoStateT<T>& s, const GeoStateT<T>& k1, T M, T r, T rHorizon)
{
    const T tiny   = std::numeric_limits<T>::min();
    const T epsC   = T(0.06);    // fractional |p| change per step (curvature)
    const T dxMax  = T(3) * M;   // max spatial leap per step (speed bound)
    const T kappaH = T(0.15);    // step <= kappaH (r - r_+)
    const T hMax   = T(3) * M;
    const T hMin   = T(0.02) * M;

    // Curvature / gravity.
    T pnorm  = std::sqrt(s.p[0]*s.p[0] + s.p[1]*s.p[1] + s.p[2]*s.p[2] + s.p[3]*s.p[3]);
    T dpnorm = std::sqrt(k1.p[0]*k1.p[0] + k1.p[1]*k1.p[1] + k1.p[2]*k1.p[2] + k1.p[3]*k1.p[3]);
    T h = epsC * pnorm / std::fmax(dpnorm, tiny);

    // Speed (spatial leap).
    T vnorm = std::sqrt(k1.x[1]*k1.x[1] + k1.x[2]*k1.x[2] + k1.x[3]*k1.x[3]);
    h = std::fmin(h, dxMax / std::fmax(vnorm, tiny));

    // BH proximity.
    h = std::fmin(h, std::fmax(hMin, kappaH * (r - rHorizon)));

    // (The disk-proximity and past-camera-ray branches this once had mirrored the photon
    // tracer; no CPU caller used them. Particles and the ship are the only users.)
    return std::fmin(std::fmax(h, hMin), hMax);
}

// ---------------------------------------------------------------------------
// Adaptive Dormand-Prince RK45 with a PI step-size controller — the FP64
// strong-field reference integrator. Double-only;
// declared here, defined in Geodesic.cpp.
// ---------------------------------------------------------------------------
struct IntegratorConfig
{
    double relTol     = 1e-9;     // final-mode tolerances (section 4.2)
    double absTol     = 1e-12;
    double nullTol    = 1e-8;     // |H|/p_t^2 reject threshold
    double hInit      = 1e-2;
    double hMin       = 1e-10;
    double rEscape    = 1000.0;   // rho >= rEscape => escaped (section 4.3)
    double epsHorizon = 1e-3;     // capture at r <= r_+ (1 + epsHorizon)
    int    maxSteps   = 100000;
};

enum class Outcome
{
    Captured,    // fell through the horizon
    Escaped,     // reached rEscape
    MaxSteps,    // exhausted step budget (engineering fallback)
    Stuck        // step underflow after repeated null-guard rejections
};

struct IntegrationResult
{
    Outcome  outcome  = Outcome::MaxSteps;
    GeoState state;            // final state
    int      steps    = 0;     // accepted steps
    int      rejected = 0;     // rejected steps
    double   rMin     = 1e300; // closest-approach Kerr radius
    double   maxNull  = 0.0;   // worst |H|/p_t^2 seen
};

struct StepReport
{
    GeoState next;
    double   errNorm;
    bool     accepted;
};
// Host-only (NOT BHR_HD): the adaptive RK45 is the CPU FP64 reference / oracle;
// the GPU path uses the inline fixed-step RK4Step above, never the adaptive
// integrator. Keeping these off the device also sidesteps a CUDA 13.3 NVVM ICE
// ("parse Invalid instruction with no BB") when this heavy code is device-compiled.
StepReport DP45Step(const GeoState& s, double M, double a,
                    double h, const IntegratorConfig& cfg);

IntegrationResult Integrate(const GeoState& s0, double M, double a,
                            const IntegratorConfig& cfg = {});

} // namespace bhr::physics
