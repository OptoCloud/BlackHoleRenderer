// BlackHole/WeakFieldKerr.hlsli - the closed-form light bending of the far-field shortcut
// (WeakField.hlsl): exact Schwarzschild bending for a finite-distance observer, plus the spin.
// Compiled as HLSL (WeakField.hlsl) and as C++ (Tests/TestWeakFieldKerr.cpp, namespace bhr::wfk).
// Pure ASCII; scalar float math only, no inout, so both languages take it unchanged.
//
// Setup. The observer sits at x0 (relative to the hole, spin along +Z) and the traced ray leaves
// it along the unit coordinate velocity d. The result is the direction the ray has at infinity.
//
// Schwarzschild, exact. With s = B / r, eps = M / B and B the conserved impact parameter L / E,
// the orbit is (ds/dphi)^2 = P(s) = 1 - s^2 + 2 eps s^3. The Kerr-Schild spatial coordinates
// share r and the angular rate with Schwarzschild, so the coordinate velocity d at angle T from
// the direction to the hole gives, in closed form,
//     B = r0 sin T / sqrt(1 - 2 M sin^2 T / r0).
// The angle swept from the observer to infinity is Phi_full + sigma J, with
//     Phi_full = integral_0^{s_m} ds / sqrt(P),   J = integral_{s0}^{s_m} ds / sqrt(P),
// s_m the turning point (root of P) and sigma = +1 for a ray still heading in, -1 once it has
// passed the closest approach. Writing P = (s_m - s) Q(s) and s = s_m - t^2 removes the
// square-root singularity, so a fixed 8-point Gauss-Legendre rule gives both integrals to 1e-8
// (eps up to 0.125, B >= 8 M). The deflection of d is then
//     alpha = Phi_full + sigma J - pi + T,          (infinite observer: 2 Phi_full - pi)
// with no series: all orders in M, any observer distance, either side of the closest approach.
//
// Kerr. The leading effects are:
//   - first order in M, any order in a: Schwarzschild bending by a hole displaced by
//     s = -a z x d (the lens-plane shift of the linearised Kerr field);
//   - second order and higher in M: the same exact Schwarzschild bending (minus its first
//     order) with the shift stretched to 4/3 of it (measured: the M^2 a term of equatorial Kerr
//     is 10 pi a M^2 / b^3 = 4/3 of the shifted-lens 7.5 pi);
//   - the first-order spin deflection at the finite camera distance and in these coordinates
//     (Born integral of the integrator's force plus the momentum-to-velocity conversion);
//   - measured terms of the CPU reference (Source/Physics/Geodesic.cpp), a z_k term 16 a u^3,
//     and at fourth order -53 a z_h, -25.2 a z_b and 35 pi a z_k times u^4, weighted by the share
//     of the bending still ahead of the observer, and a finite-distance cross term
//     a M^2 F(cos T) / (b^2 r0) fitted from the same reference (F: 16 for a ray with the spin
//     axis across the orbit plane at large r0, falling to 0 behind the closest approach).
// z_h, z_b, z_k are the spin axis components along (n x d), -n and d, n the unit vector from the
// ray to the hole across the ray. What is left is the u^5 order, the spin squared at u^4 and the
// error of the fits; WeakFieldAutoB (WeakFieldAuto.hlsli) turns it into a radius.

#ifndef BLACKHOLE_WEAK_FIELD_KERR_HLSLI
#define BLACKHOLE_WEAK_FIELD_KERR_HLSLI

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cmath>
namespace bhr::wfk {
using glm::cross;
using glm::dot;
using glm::length;
using glm::normalize;
using std::abs;
using std::atan2;
using std::cos;
using std::max;
using std::sin;
using std::sqrt;
using float3 = glm::vec3;
#define BHR_WFK_FN inline
#define BHR_WFK_CONST inline constexpr
#else
#define BHR_WFK_FN
#define BHR_WFK_CONST static const
#endif

// Gauss-Legendre, 8 points: the four positive nodes and their weights.
BHR_WFK_CONST float kWfGlX[4] = {0.18343464f, 0.52553241f, 0.79666648f, 0.96028986f};
BHR_WFK_CONST float kWfGlW[4] = {0.36268378f, 0.31370665f, 0.22238103f, 0.10122854f};

// Fitted finite-distance cross term, F(c, s) = sum p[k] c^k (k < 6) + s sum q[k] c^k (k < 4),
// c = cos T, s = sin T; ten coefficients each for the z_h (n), z_b and z_k (n x d) components.
BHR_WFK_CONST float kWfF[30] = {
    -24.300896f, 52.301269f, 56.756984f, -70.474540f, -24.466077f, 26.282246f, 25.721622f, -30.355850f, -23.550447f, 29.264366f,
    -14.507021f, -2.358165f, 19.345920f, -4.238936f, -12.932670f, -1.467670f, 11.865190f, 0.353030f, -11.122110f, -0.360671f,
    3.118706f, 10.546437f, -4.166857f, -16.946187f, 1.125961f, 6.489446f, -7.171745f, -15.635159f, -5.584503f, 2.564472f};

struct WfBend
{
    float3 dir;     // unit direction at infinity
    float  alpha;   // angle between d and dir
};

struct WfAlpha
{
    float alpha;    // exact Schwarzschild deflection of d
    float ainf;     // deflection of an observer at infinity, same impact parameter
    float b;        // the impact parameter B
};

struct WfGeom
{
    float  r0;
    float  cosT;
    float  sinT;
    float3 n;       // unit vector from the ray to the hole, across the ray
};

BHR_WFK_FN WfGeom WfMakeGeom(float3 x0, float3 d)
{
    WfGeom g;
    g.r0 = max(length(x0), 1e-6f);
    float3 toHole = -x0 / g.r0;
    g.cosT = dot(d, toHole);
    float3 perp = toHole - g.cosT * d;
    g.sinT = length(perp);
    g.n = perp / max(g.sinT, 1e-12f);
    return g;
}

// The turning point of P(s) = 1 - s^2 + 2 eps s^3 above s = 1 (Newton from s = 1; four steps are
// exact to float for eps <= 0.125).
BHR_WFK_FN float WfTurningPoint(float eps)
{
    float s = 1.0f;
    for (int i = 0; i < 4; ++i)
    {
        float p  = 1.0f - s * s + 2.0f * eps * s * s * s;
        float dp = -2.0f * s + 6.0f * eps * s * s;
        s -= p / dp;
    }
    return s;
}

// 2 * integral_0^tmax dt / sqrt(Q(s_m - t^2)),  Q(s) = -2 eps s^2 + (1 - 2 eps s_m)(s + s_m).
BHR_WFK_FN float WfPathIntegral(float sm, float eps, float tmax)
{
    float k1  = 1.0f - 2.0f * eps * sm;
    float sum = 0.0f;
    for (int i = 0; i < 4; ++i)
    {
        float t1 = 0.5f * tmax * (1.0f - kWfGlX[i]);
        float t2 = 0.5f * tmax * (1.0f + kWfGlX[i]);
        float s1 = sm - t1 * t1;
        float s2 = sm - t2 * t2;
        float q1 = -2.0f * eps * s1 * s1 + k1 * (s1 + sm);
        float q2 = -2.0f * eps * s2 * s2 + k1 * (s2 + sm);
        sum += kWfGlW[i] * (1.0f / sqrt(q1) + 1.0f / sqrt(q2));
    }
    return tmax * sum;
}

// Exact Schwarzschild deflection of the coordinate-velocity direction d (angle T from the
// direction to the hole), for the lens at the origin. Valid for B >= 8 M.
BHR_WFK_FN WfAlpha WfSchwarzAlpha(float M, float r0, float sinT, float cosT)
{
    float den = 1.0f - 2.0f * M / r0 * sinT * sinT;
    float B   = r0 * sinT / sqrt(den);
    float eps = M / B;
    float s0  = B / r0;
    float sm  = WfTurningPoint(eps);
    float pf  = WfPathIntegral(sm, eps, sqrt(sm));
    float c0  = abs(cosT) / sqrt(den);
    float q0  = -2.0f * eps * s0 * s0 + (1.0f - 2.0f * eps * sm) * (s0 + sm);
    // The path from the observer to the turning point is t^2 = s_m - s0. For a ray well aligned with
    // the hole (s0 small) cosT is near 1 and its float rounding would be amplified by 1/sinT, so the
    // difference is taken from s0 directly; near the periapsis s0 -> s_m cancels and c0^2 / Q(s0) is used.
    float tmax = s0 < 0.5f ? sqrt(max(sm - s0, 0.0f)) : c0 / sqrt(q0);
    float jj  = WfPathIntegral(sm, eps, tmax);
    float sig = cosT >= 0.0f ? 1.0f : -1.0f;
    WfAlpha r;
    // alpha = (pf - pi/2) + (sig jj + T - pi/2). The float pi/2 is split in a high part and a
    // small remainder so that pf - hi is exact (Sterbenz), and the sum is formed from terms of
    // size alpha instead of rounding a result of order 1 to the ulp of pi (2.4e-7) three times.
    const float kHalfPiHi = 1.57079637f;      // float(pi/2), pi/2 - kHalfPiHi = -4.371139e-8
    const float kHalfPiLo = -4.371139e-8f;
    float pfd = (pf - kHalfPiHi) - kHalfPiLo;
    r.alpha = pfd + ((sig * jj + atan2(sinT, cosT)) - kHalfPiHi - kHalfPiLo);
    r.ainf  = 2.0f * pfd;
    r.b     = B;
    return r;
}

// First order in M: the weak-field bending plus the tilt of the Schwarzschild track at r0.
BHR_WFK_FN float WfFirstAlpha(float M, float r0, float sinT, float cosT)
{
    float gauge = M / r0 * sinT * cosT;
    if (cosT > 0.0f)
        return 2.0f * M / (r0 * sinT) * (1.0f + cosT) + gauge;
    return 2.0f * M * sinT / (r0 * (1.0f - cosT)) + gauge;
}

// The first-order (frame dragging) spin deflection at the finite camera distance, see
// WeakField.hlsl / docs/Physics.md: Born integral of the integrator's force plus the conversion
// of the velocity to the momentum at the camera.
BHR_WFK_FN float3 WfSpinFirst(float M, float a, float3 x0, float3 d, WfGeom g)
{
    float3 z   = float3(0.0f, 0.0f, 1.0f);
    float  xd  = dot(x0, d);
    float3 xi  = x0 - xd * d;
    float  Lam = dot(z, cross(x0, d));
    float  omc = g.cosT > 0.0f ? g.sinT * g.sinT / (1.0f + g.cosT) : 1.0f - g.cosT;
    float  r2  = g.r0 * g.r0;
    float3 dxz = cross(d, z);
    float3 zxx = cross(z, x0);
    float3 da  = (dxz - dot(dxz, d) * d) * (1.0f / (r2 * omc) - 0.5f / r2)
               - Lam * xi * ((2.0f - g.cosT) / (r2 * r2 * omc * omc))
               + (1.0f + g.cosT) * (zxx - dot(zxx, d) * d) / (r2 * g.r0);
    return 2.0f * M * a * da;
}

BHR_WFK_FN float WfFitF(int o, float c, float s)
{
    return kWfF[o] + c * (kWfF[o + 1] + c * (kWfF[o + 2] + c * (kWfF[o + 3] + c * (kWfF[o + 4] + c * kWfF[o + 5]))))
         + s * (kWfF[o + 6] + c * (kWfF[o + 7] + c * (kWfF[o + 8] + c * kWfF[o + 9])));
}

// The direction at infinity of the ray leaving x0 along d (unit), and its deflection angle.
//   M, a : mass and spin (length units, a signed, axis +Z).
// Requires the ray's closest approach (or its start) to be at least 8 M from the hole.
BHR_WFK_FN WfBend WeakFieldBendKerr(float M, float a, float3 x0, float3 d)
{
    WfBend res;
    WfGeom g0 = WfMakeGeom(x0, d);
    if (a == 0.0f)
    {
        WfAlpha e = WfSchwarzAlpha(M, g0.r0, g0.sinT, g0.cosT);
        res.dir   = d * cos(e.alpha) + g0.n * sin(e.alpha);
        res.alpha = e.alpha;
        return res;
    }

    // The lens shifted by s = -a z x d; z x d = (-d.y, d.x, 0).
    float3 s  = a * float3(d.y, -d.x, 0.0f);
    float3 xp = x0 - s;
    float3 xm = x0 + s;
    WfGeom gp = WfMakeGeom(xp, d);
    WfGeom gm = WfMakeGeom(xm, d);
    float  a1p = WfFirstAlpha(M, gp.r0, gp.sinT, gp.cosT);
    float  a1m = WfFirstAlpha(M, gm.r0, gm.sinT, gm.cosT);
    // First order in M, odd and even in the shift (the linear part is the exact spin term below).
    float3 bent = 0.5f * (d * (cos(a1p) + cos(a1m)) + gp.n * sin(a1p) + gm.n * sin(a1m));

    // Second order and beyond, with the stretched shift 4/3 s: exact minus first order, written
    // as the difference of two rotations so nothing cancels.
    float3 xk = x0 - (4.0f / 3.0f) * s;
    WfGeom gk = WfMakeGeom(xk, d);
    WfAlpha e = WfSchwarzAlpha(M, gk.r0, gk.sinT, gk.cosT);
    float  a1 = WfFirstAlpha(M, gk.r0, gk.sinT, gk.cosT);
    float  mid = 0.5f * (e.alpha + a1);
    float  hlf = 0.5f * (e.alpha - a1);
    bent += gk.n * (2.0f * cos(mid) * sin(hlf)) - d * (2.0f * sin(mid) * sin(hlf));

    bent += WfSpinFirst(M, a, x0, d, g0);

    // The measured terms.
    float  w  = e.ainf > 1e-12f ? e.alpha / e.ainf : 0.0f;
    float  u  = M / e.b;
    float3 hh = cross(g0.n, d);
    float  zh = hh.z;
    float  zb = -g0.n.z;
    float  zk = d.z;
    float  u3 = a * w * u * u * u;
    float  u4 = u3 * u;
    bent += (16.0f * zk * u3 + (-25.2f * zb + 109.95574f * zk) * u4) * hh + (-53.0f * zh * u4) * g0.n;
    float  fac = a * M * M / (g0.r0 * g0.r0 * g0.r0 * max(g0.sinT * g0.sinT, 0.04f));
    bent += fac * ((WfFitF(0, g0.cosT, g0.sinT) * zh) * g0.n
                 + (WfFitF(10, g0.cosT, g0.sinT) * zb + WfFitF(20, g0.cosT, g0.sinT) * zk) * hh);

    res.dir   = normalize(bent);
    res.alpha = atan2(length(cross(d, res.dir)), dot(d, res.dir));
    return res;
}

#ifdef __cplusplus
} // namespace bhr::wfk
#endif
#undef BHR_WFK_FN
#undef BHR_WFK_CONST

#endif
