// BlackHole/TetradKS.hlsl - observer tetrad + camera ray generation (FP64).
//
// GPU port of Source/Physics/Tetrad.{h,cpp}.
// Rays are generated from a local orthonormal tetrad built by Gram-Schmidt
// against the metric (seam-free), never from guessed coordinate directions.

#ifndef BLACKHOLE_TETRAD_KS_HLSL
#define BLACKHOLE_TETRAD_KS_HLSL

#include "KerrSchildKS.hlsl"

// Metric inner product <a,b> = g_{mu nu} a^mu b^nu, closed form:
//   = eta(a,b) + f (l_dn.a)(l_dn.b).
double DotG(KSPoint k, double4 a, double4 b)
{
    return EtaDot(a, b) + k.f * SumDot(k.l_dn, a) * SumDot(k.l_dn, b);
}

// Lower an index: p_mu = g_{mu nu} p^nu = eta-lower(p) + f l_mu (l_dn.p).
double4 LowerKS(KSPoint k, double4 pUp)
{
    double ldp = SumDot(k.l_dn, pUp);
    double4 pDn;
    pDn[0] = -pUp[0] + k.f * k.l_dn[0] * ldp;
    pDn[1] =  pUp[1] + k.f * k.l_dn[1] * ldp;
    pDn[2] =  pUp[2] + k.f * k.l_dn[2] * ldp;
    pDn[3] =  pUp[3] + k.f * k.l_dn[3] * ldp;
    return pDn;
}

// Kerr-Schild slice-normal observer (despite the name, NOT the Boyer-Lindquist
// ZAMO): u^mu = -g^{mu t}/sqrt(-g^{tt}), the unit normal of the KS t = const
// slices. It falls inward and is defined everywhere, inside the horizon too
// (g^{tt} = -(1+f) < 0). The hovering BL ZAMO is in ObserverKS below.
// Closed form: g^{tt} = -(1+f), g^{it} = f l^i, so u^0 = sqrt(1+f),
// u^i = -f l^i / sqrt(1+f).
double4 ZamoFromK(KSPoint k)
{
    double s = SqrtKS(1.0 + k.f);
    return double4(s,
                   -k.f * k.l_up[1] / s,
                   -k.f * k.l_up[2] / s,
                   -k.f * k.l_up[3] / s);
}

struct Tetrad { double4 e[4]; };

// e[0] = u (normalized timelike); e[1..3] spacelike, Gram-Schmidt of the
// coordinate axes against g. Satisfies g(e_a,e_b) = eta_(a)(b).
Tetrad BuildTetradKS(KSPoint k, double4 u)
{
    Tetrad t;
    double uu = DotG(k, u, u);                 // < 0
    t.e[0] = u / SqrtKS(-uu);

    double4 seeds[3] = {
        double4(0, 1, 0, 0), double4(0, 0, 1, 0), double4(0, 0, 0, 1)
    };
    [unroll] for (int kk = 1; kk <= 3; ++kk)
    {
        double4 v = seeds[kk - 1];
        v -= (DotG(k, v, t.e[0]) / DotG(k, t.e[0], t.e[0])) * t.e[0];
        [unroll] for (int j = 1; j < kk; ++j)
            v -= (DotG(k, v, t.e[j]) / DotG(k, t.e[j], t.e[j])) * t.e[j];
        t.e[kk] = v / SqrtKS(DotG(k, v, v));
    }
    return t;
}

// Pixel direction (a unit vector of the flat scene space) as a unit vector of the
// slice-normal observer's rest space. The map must be a linear ISOMETRY of the whole
// direction sphere, or the picture is not what a pinhole camera carried by the observer
// records: angles on screen would not be the angles the observer measures. (Normalizing
// each direction by itself, as was done before, stretches the picture across the radial
// direction by sqrt(1 + f): 3 % at r = 30 M, far more near the horizon. The image-level
// shadow check Tests/shadow_check.py found it.)
// The observer's spatial metric in Kerr-Schild is h = I + f l l^T with |l| = 1, so the
// symmetric (rotation-free) frame is h^(-1/2) = I + (1/sqrt(1 + f) - 1) l l^T.
double4 CameraDirNormalKS(KSPoint k, float3 worldDir)
{
    double3 d  = double3(worldDir);
    d /= SqrtKS(dot(d, d));                    // arrives in float: unit to 1e-7 only
    double3 l  = k.l_up.yzw;
    double  ld = dot(l, d);
    double3 s  = d + (1.0 / SqrtKS(1.0 + k.f) - 1.0) * ld * l;
    return double4(0.0, s);
}

// Past-directed, unit-local-energy sightline of the slice-normal observer: q = -u + n.
double4 GenerateCameraRayKS(double3 pos, float3 worldDir, double M, double a)
{
    KSPoint k = EvalKS(pos, M, a);
    return LowerKS(k, -ZamoFromK(k) + CameraDirNormalKS(k, worldDir));
}

// Hovering observer: the Boyer-Lindquist ZAMO, u_mu ~ -grad t_BL. It stays at fixed r
// and theta and co-rotates with frame dragging (zero angular momentum). In ingoing KS,
// t_BL = t_KS - F(r) with dF/dr = 2 M r / Delta, so grad t_BL = dt - (2 M r / Delta) dr,
// with dr/dx^i from r^4 - (rho^2 - a^2) r^2 - a^2 z^2 = 0. It exists only outside the
// horizon (Delta > 0); there it diverges from the infalling slice-normal observer like
// 1/sqrt(Delta): a hovering camera near r_+ sees the outside sky blueshifted and
// crushed into a small window (the "folded" near-horizon view).
// hover in [0,1] blends the two (future cones are convex, so the blend is timelike);
// at or inside the horizon it falls back to the slice-normal observer.
double4 ObserverKS(KSPoint k, double3 pos, double M, double a, double hover)
{
    double4 uN = ZamoFromK(k);
    if (hover <= 0.0)
        return uN;
    double r = k.r, r2 = r * r;
    double Delta = r2 - 2.0 * M * r + a * a;
    double Sigma = KerrSigmaKS(pos, r, a);
    if (Delta <= 1e-9 * M * M || Sigma <= 0.0)
        return uN;
    double3 dr = SigmaGradRKS(pos, r, a) / Sigma;
    double  c  = 2.0 * M * r / Delta;
    double4 w  = double4(1.0, -c * dr);                               // grad t_BL (covector)
    double  lw = dot(k.l_up, w);
    double4 wu = double4(-w.x, w.yzw) - k.f * lw * k.l_up;            // g^{mu nu} w_nu
    double  N  = -dot(w, wu);
    if (N <= 0.0)
        return uN;
    double4 uZ = -wu / SqrtKS(N);
    if (uZ.x < 0.0)
        uZ = -uZ;
    double4 u = uN + (uZ - uN) * min(hover, 1.0);
    return u / SqrtKS(-DotG(k, u, u));
}

// The camera observer actually used for ray generation: the hover blend above, then
// (velBlend > 0) blended toward a supplied 4-velocity camVel (contravariant KS, e.g. the
// trajectory sim's u for this frame) and renormalized with the metric here. camVel is
// first normalized at this point (it arrives in float); if it is not future-directed
// timelike, or the blend is not timelike, the hover observer is kept unchanged.
// The camera 4-velocity from its spatial part: u^t solved from g(u, u) = -1 for the given u^i.
// camVel arrives in float. Normalizing all four rounded components (as was done before)
// cancels gamma^2-sized terms down to -1: at gamma ~ 3000 (0.99999995 c) the float rounding
// alone made the result spacelike and the view fell back to the camera at rest. Solving for
// u^t keeps u exactly unit at any speed; the rounding then only tilts it by ~1e-7.
// KS: g_tt = -(1 - f), g_ti = f l_i, g_ij = delta_ij + f l_i l_j, so with B = f (l . u),
// C = |u|^2 + f (l . u)^2 + 1:  -(1 - f) t^2 + 2 B t + C = 0, future root (cancellation-free
// for either sign of B). Inside the ergoregion (f >= 1) every u^t root form fails; the input
// is then normalized as it is.
double4 CameraVelocityKS(KSPoint k, double4 camVel)
{
    double3 us = camVel.yzw;
    double  lu = dot(k.l_up.yzw, us);
    double  A  = 1.0 - k.f;
    double  B  = k.f * lu;
    double  C  = dot(us, us) + k.f * lu * lu + 1.0;
    if (A > 1e-9)
    {
        double sD = SqrtKS(B * B + A * C);
        double t  = B >= 0.0 ? (B + sD) / A : C / (sD - B);
        return double4(t, us);
    }
    double vv = DotG(k, camVel, camVel);
    return vv < 0.0 ? camVel / SqrtKS(-vv) : double4(0.0, 0.0, 0.0, 0.0);
}

double4 CameraObserverKS(KSPoint k, double3 pos, double M, double a, double hover,
                         double4 camVel, double velBlend)
{
    double4 u = ObserverKS(k, pos, M, a, hover);
    if (velBlend <= 0.0)
        return u;
    if (!(camVel.x > 0.0))
        return u;
    double4 uV = CameraVelocityKS(k, camVel);
    if (!(uV.x > 0.0))
        return u;
    if (velBlend >= 1.0)
        return uV;
    double4 b  = u + (uV - u) * velBlend;
    double  bb = DotG(k, b, b);
    if (!(bb < 0.0) || !(b.x > 0.0))
        return u;
    return b / SqrtKS(-bb);
}

// Camera ray for an arbitrary observer (CameraObserverKS). The pixel direction n is first
// expressed in the slice-normal observer's frame (CameraDirNormalKS), then carried to the
// observer u by the rotation-free Lorentz boost between the two (u = gamma (uN + beta e)):
// the past-directed ray q = -u + n' in uN's frame is
//     q = -gamma (1 - beta c) uN + gamma (c - beta) e + n_perp,   c = g(n, e),
// with n_perp = n - c e. Both steps are isometries, so the picture is the one a pinhole camera
// moving with u records, with the correct aberration and Doppler.
// Written this way, not as n' = n + g(n,u)/(1+gamma) (u + uN) and q = -u + n': near light
// speed q looking ahead is ~ 1/(2 gamma) while u is ~ gamma, and that difference cancelled
// gamma^2 relative digits (the fp32 preview lost the forward view past gamma ~ 1000). Here
// 1 - beta = 1 / (gamma (gamma + gamma beta)) and 1 - c = |n_perp|^2 / (1 + c) are exact
// small numbers, so nothing cancels.
double4 GenerateCameraRayObsKS(double3 pos, float3 worldDir, double M, double a, double hover,
                               double4 camVel, double velBlend)
{
    if (hover <= 0.0 && velBlend <= 0.0)
        return GenerateCameraRayKS(pos, worldDir, M, a);
    KSPoint k  = EvalKS(pos, M, a);
    double4 uN = ZamoFromK(k);
    double4 u  = CameraObserverKS(k, pos, M, a, hover, camVel, velBlend);
    double4 n  = CameraDirNormalKS(k, worldDir);
    double  gamma = -DotG(k, u, uN);
    double4 w  = u - gamma * uN;                       // gamma beta e: orthogonal to uN
    double  gb = SqrtKS(max(DotG(k, w, w), 0.0));      // gamma beta
    if (!(gb > 1e-12 * gamma))
        return LowerKS(k, -u + n);
    double4 e  = w / gb;
    double  c  = DotG(k, n, e);
    double4 np = n - c * e;
    double  s2 = max(DotG(k, np, np), 0.0);
    double  omc = c > 0.0 ? s2 / (1.0 + c) : 1.0 - c;  // 1 - c
    double  omb = 1.0 / (gamma * (gamma + gb));        // 1 - beta
    double  beta = gb / gamma;
    double  eN = gamma * (omb + beta * omc);           // gamma (1 - beta c)
    double  eE = gamma * (omb - omc);                  // gamma (c - beta)
    return LowerKS(k, -eN * uN + eE * e + np);
}

#endif // BLACKHOLE_TETRAD_KS_HLSL
