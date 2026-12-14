#pragma once

// Physics/KerrSchild.h — ingoing Cartesian Kerr-Schild spacetime.
//
// This is the trusted reference for the geodesic core.
// KS coordinates are regular across the horizon, have a closed-form
// inverse metric, and carry no theta-pole or phi-wrap seam.
//
// Conventions (fixed):
//   * Geometric units G = c = 1; mass M is an explicit parameter.
//   * Metric signature (-,+,+,+):  eta = diag(-1, 1, 1, 1).
//   * Spin axis is +z; the equatorial plane is z = 0.
//   * 4-vector index order is (t, x, y, z) == (0, 1, 2, 3).
//   * Spin a is signed, 0 <= |a| < M.
//
// PRECISION: templated on the scalar type T. T=double
// is the FP64 strong-field path (MUST for the final render); T=float is the
// fast, low-accuracy preview path. Header-only templates so both instantiations
// share one source — extends the single-source discipline to precision.
// Singularity guards use std::numeric_limits<T>::min() rather than a hardcoded
// 1e-300, so they stay valid in float (where 1e-300 underflows to zero).

#include "Utils/GpuQualifiers.h"
#include "Utils/Math.h"

#include <cmath>
#include <limits>

namespace bhr::physics {

// ---------------------------------------------------------------------------
// Implicit Kerr radius: positive real root of
//   r^4 - (rho^2 - a^2) r^2 - a^2 z^2 = 0,   rho^2 = x^2 + y^2 + z^2,
//   r^2 = 1/2 [ (rho^2 - a^2) + sqrt( (rho^2 - a^2)^2 + 4 a^2 z^2 ) ].
// ---------------------------------------------------------------------------
template<class T>
BHR_HD inline T KerrRadius(const TVec3<T>& pos, T a)
{
    T rho2 = pos.x * pos.x + pos.y * pos.y + pos.z * pos.z;
    T A    = rho2 - a * a;
    T S    = std::sqrt(A * A + T(4) * a * a * pos.z * pos.z);
    // A < 0 (rho < |a|, deep inside the horizon): A + S cancels; use the conjugate
    // form r^2 = 2 a^2 z^2 / (S - A). Identical result (bit for bit) where A >= 0.
    T r2   = A >= T(0) ? T(0.5) * (A + S) : (S - A > T(0) ? T(2) * a * a * pos.z * pos.z / (S - A) : T(0));
    if (r2 < T(0)) r2 = T(0);   // guard FP roundoff on the ring/center
    return std::sqrt(r2);
}

// KSData — everything needed to assemble the metric and its derivatives at one
// point, computed once per metric evaluation.
template<class T>
struct KSDataT
{
    T          r;        // Kerr radius
    T          f;        // scalar 2 M r^3 / (r^4 + a^2 z^2)
    TVec4<T>   l_dn;     // covariant null vector l_mu   = (1, lx, ly, lz)
    TVec4<T>   l_up;     // contravariant null vector l^mu = (-1, lx, ly, lz)
};

template<class T>
BHR_HD inline KSDataT<T> EvalKS(const TVec3<T>& pos, T M, T a)
{
    KSDataT<T> d;
    d.r = KerrRadius<T>(pos, a);

    const T r  = d.r;
    const T r2 = r * r;
    const T W  = r2 + a * a;                       // r^2 + a^2
    const T Q  = r2 * r2 + a * a * pos.z * pos.z;   // r^4 + a^2 z^2

    d.f = (Q > T(0)) ? (T(2) * M * r2 * r / Q) : T(0);

    const T lx = (r * pos.x + a * pos.y) / W;
    const T ly = (r * pos.y - a * pos.x) / W;
    const T lz = (r > T(0)) ? (pos.z / r) : T(0);

    d.l_dn = TVec4<T>(T(1),  lx, ly, lz);   // l_mu  (l_t = +1)
    d.l_up = TVec4<T>(T(-1), lx, ly, lz);   // l^mu  (l^t = -1, spatial unchanged)
    return d;
}

namespace detail {
// eta = diag(-1, 1, 1, 1).  m[a][b] = eta_diag[a][b] + signLL * f * l[a] * l[b].
template<class T>
BHR_HD inline TMat4<T> AssembleMetric(T f, const TVec4<T>& l, T signLL)
{
    TMat4<T> m(T(0));
    for (int a = 0; a < 4; ++a)
        for (int b = 0; b < 4; ++b)
        {
            T eta = (a == b) ? ((a == 0) ? T(-1) : T(1)) : T(0);
            m[a][b] = eta + signLL * f * l[a] * l[b];
        }
    return m;
}
} // namespace detail

// Covariant metric   g_{mu nu} = eta_{mu nu} + f l_mu l_nu.
template<class T>
BHR_HD inline TMat4<T> Metric(const TVec3<T>& pos, T M, T a)
{
    KSDataT<T> d = EvalKS<T>(pos, M, a);
    return detail::AssembleMetric<T>(d.f, d.l_dn, T(1));
}

// Contravariant (inverse) metric  g^{mu nu} = eta^{mu nu} - f l^mu l^nu.
// Closed form — never numerically invert.
template<class T>
BHR_HD inline TMat4<T> InverseMetric(const TVec3<T>& pos, T M, T a)
{
    KSDataT<T> d = EvalKS<T>(pos, M, a);
    return detail::AssembleMetric<T>(d.f, d.l_up, T(-1));
}

// Spatial derivatives of the inverse metric: d[i] = d/dx^i g^{alpha beta}, for
// i in {1,2,3}={x,y,z}. d[0] (d/dt) is identically zero (stationary). Derived
// analytically by chain rule through r(x,y,z) (the
// highest-risk piece; validated against the FD oracle in the test suite).
template<class T>
struct MetricDerivsT
{
    TMat4<T> d[4];   // d[mu] = d g^{alpha beta} / d x^mu
};

template<class T>
BHR_HD inline MetricDerivsT<T> InverseMetricDerivs(const TVec3<T>& pos, T M, T a)
{
    const T x = pos.x, y = pos.y, z = pos.z;
    const T rho2 = x * x + y * y + z * z;
    const T A    = rho2 - a * a;

    KSDataT<T> d = EvalKS<T>(pos, M, a);
    const T r  = d.r;
    const T r2 = r * r;
    const T W  = r2 + a * a;
    const T Q  = r2 * r2 + a * a * z * z;

    // dr/dx^i via implicit differentiation of the quartic. D = 2r^2 - A (= S).
    const T D = T(2) * r2 - A;
    // Guards: on the equatorial ring (r -> 0) or the degenerate D -> 0 the
    // derivatives are singular; the integrator never enters that region (the
    // horizon terminates rays first), but keep the math finite. Use the
    // precision's smallest normal so this stays valid in float as well as double.
    const T tiny  = std::numeric_limits<T>::min();
    const T Dsafe = (std::abs(D) < tiny) ? tiny : D;
    const T rSafe = (r < tiny) ? tiny : r;

    TVec4<T> drdx(T(0),
                  x * r / Dsafe,
                  y * r / Dsafe,
                  z * W / (rSafe * Dsafe));   // d[0] = dr/dt = 0

    // d/dx^i of f = 2 M r^3 / Q.
    const T Q2 = Q * Q;
    TVec4<T> dQ(T(0),
                T(4) * r2 * r * drdx[1],
                T(4) * r2 * r * drdx[2],
                T(4) * r2 * r * drdx[3] + T(2) * a * a * z);
    TVec4<T> df(T(0), T(0), T(0), T(0));
    if (Q2 > T(0))
        for (int i = 1; i <= 3; ++i)
            df[i] = T(2) * M * (T(3) * r2 * drdx[i] * Q - r2 * r * dQ[i]) / Q2;

    // Kronecker delta of (x,y,z) against the derivative direction i (1,2,3=x,y,z).
    auto kron = [](int i, int comp) -> T { return (i == comp) ? T(1) : T(0); };

    // d/dx^i of the spatial l components (l^j = l_j; l^t const so dl^t = 0).
    TVec4<T> dlx(T(0), T(0), T(0), T(0));  // d lx / dx^i
    TVec4<T> dly(T(0), T(0), T(0), T(0));
    TVec4<T> dlz(T(0), T(0), T(0), T(0));
    const T W2 = W * W;
    for (int i = 1; i <= 3; ++i)
    {
        T dr  = drdx[i];
        T dW  = T(2) * r * dr;
        T dXc = kron(i, 1);   // d x / dx^i
        T dYc = kron(i, 2);   // d y / dx^i
        T dZc = kron(i, 3);   // d z / dx^i

        dlx[i] = ((dr * x + r * dXc + a * dYc) * W - (r * x + a * y) * dW) / W2;
        dly[i] = ((dr * y + r * dYc - a * dXc) * W - (r * y - a * x) * dW) / W2;
        dlz[i] = (dZc * r - z * dr) / (rSafe * rSafe);
    }

    // Assemble d g^{ab} / dx^i = -(df) l^a l^b - f (dl^a l^b + l^a dl^b).
    MetricDerivsT<T> out;
    out.d[0] = TMat4<T>(T(0));   // stationary: d/dt = 0
    for (int i = 1; i <= 3; ++i)
    {
        TVec4<T> dl_up(T(0), dlx[i], dly[i], dlz[i]);   // dl^t = 0
        TMat4<T> dG(T(0));
        for (int aa = 0; aa < 4; ++aa)
            for (int bb = 0; bb < 4; ++bb)
            {
                dG[aa][bb] =
                    -df[i] * d.l_up[aa] * d.l_up[bb]
                    - d.f * (dl_up[aa] * d.l_up[bb] + d.l_up[aa] * dl_up[bb]);
            }
        out.d[i] = dG;
    }
    return out;
}

// Central finite-difference estimate — the debug oracle.
// Never used in production; the test suite asserts InverseMetricDerivs agrees.
template<class T>
BHR_HD inline MetricDerivsT<T> InverseMetricDerivsFD(const TVec3<T>& pos, T M, T a,
                                                     T h = T(1e-5))
{
    MetricDerivsT<T> out;
    out.d[0] = TMat4<T>(T(0));
    for (int i = 0; i < 3; ++i)   // spatial axes x,y,z -> derivative index 1,2,3
    {
        TVec3<T> dp(T(0));
        dp[i] = h;
        TMat4<T> gp = InverseMetric<T>(pos + dp, M, a);
        TMat4<T> gm = InverseMetric<T>(pos - dp, M, a);
        TMat4<T> deriv(T(0));
        for (int aa = 0; aa < 4; ++aa)
            for (int bb = 0; bb < 4; ++bb)
                deriv[aa][bb] = (gp[aa][bb] - gm[aa][bb]) / (T(2) * h);
        out.d[i + 1] = deriv;
    }
    return out;
}

// Outer event horizon  r_+ = M + sqrt(M^2 - a^2).
template<class T>
BHR_HD inline T OuterHorizon(T M, T a)
{
    T disc = M * M - a * a;
    if (disc < T(0)) disc = T(0);
    return M + std::sqrt(disc);
}

// Double-precision aliases for the existing FP64 call sites (tests, tools, the
// CPU reference). New float-preview code uses the <float> instantiations.
using KSData       = KSDataT<double>;
using MetricDerivs = MetricDerivsT<double>;

} // namespace bhr::physics
