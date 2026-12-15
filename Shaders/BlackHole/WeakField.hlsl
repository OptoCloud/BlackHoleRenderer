// BlackHole/WeakField.hlsl - closed-form light bending for rays that pass far
// from the hole.
//
// A ray whose straight-line closest approach to the hole is well outside
// everything it could hit (disk, star, scene object) is only deflected by a
// small angle, which has a closed form. Such rays skip the geodesic integrator
// entirely: they cost a sky lookup instead of dozens to hundreds of steps, and
// far from the hole they can no longer run out of steps on the way in.

#ifndef BLACKHOLE_WEAK_FIELD_HLSL
#define BLACKHOLE_WEAK_FIELD_HLSL

#include "BlackHoleCommon.hlsl"
#include "KerrSchildKS.hlsl"

// The core, independent of the UBO (the GPU test harness calls it directly).
// Returns the deflection angle (radians, >= 0) when the ray qualifies, or -1.
//   a      : the spin (length, signed; the axis is +Z)
//   x0     : ray origin relative to the hole
//   rayDir : unit ray direction at x0 (for the full render: the photon's own
//            coordinate velocity, which already holds the observer's aberration)
//   reach  : the ray (and its origin) must stay beyond this distance from the hole
float WeakFieldDeflectionCore(float M, float a, float3 x0, float3 rayDir, float reach, inout float3 bentDir)
{
    float  r0     = max(length(x0), 1e-6);
    float3 toHole = -x0 / r0;
    float  cosT   = dot(rayDir, toHole);
    float3 perp   = toHole - cosT * rayDir;           // from the ray toward the hole
    float  sinT   = length(perp);
    // The closest approach: on the line when the hole is ahead, else the start itself.
    float  b      = cosT > 0.0 ? r0 * sinT : r0;

    if (b <= reach || r0 <= reach)
        return -1.0;

    // Post-Newtonian series for a source at infinity (4u + 15pi/4 u^2 + 128/3 u^3,
    // u = M/b), weighted by the share of the path a finite-distance observer covers.
    // To first order the bending still ahead of a point on the Schwarzschild track
    // y = b - (M/b)(2x^2 + y^2)/r is 2M(1 + cos)/b plus (M/r0) sin cos: the track's
    // own coordinate tilt at r0 (the same tail the integrator adds at its escape
    // sphere, so the two agree). The higher orders gather near the closest approach.
    float gauge = M / r0 * sinT * cosT;
    float alpha;
    if (cosT > 0.0)
    {
        float u = M / b;
        alpha = 2.0 * u * (1.0 + cosT) + gauge
              + 0.5 * (1.0 + cosT) * (11.780972 * u * u + 42.666668 * u * u * u);
    }
    else
    {
        // Heading away: the closest approach is the start (r0 > reach), so only the
        // first order matters; 2M (1 + cos) / (r0 sin) = 2M sin / (r0 (1 - cos)) stays
        // finite straight away from the hole.
        alpha = 2.0 * M * sinT / (r0 * (1.0 - cosT)) + gauge;
    }
    float3 n    = perp / max(sinT, 1e-12);
    float3 bent = rayDir * cos(alpha) + n * sin(alpha);

    // The spin's first-order (frame dragging) deflection. It is the Born integral of the
    // integrator's own force along the straight line from x0 to infinity, plus the
    // velocity-to-momentum conversion at x0, in these Kerr-Schild coordinates, so it is right at
    // a finite camera distance (the textbook 4 a M / b^2 assumes the camera at infinity and is
    // off by about a / r0^2). Spin along +Z, `a` signed, rayDir the traced direction; with
    // c = cosT, xi the part of x0 across the ray and Lam = z . (x0 x d):
    //   2 M a [ Pp(d x z) (1 / (r0^2 (1 - c)) - 1 / (2 r0^2))
    //           - Lam xi (2 - c) / (r0^4 (1 - c)^2) + (1 + c) Pp(z x x0) / r0^3 ]
    // Pp projects across the ray. What it leaves is cubic: about 10 pi |a| u^3.
    if (a != 0.0)
    {
        const float3 z   = float3(0.0, 0.0, 1.0);
        float  xd        = dot(x0, rayDir);
        float3 xi        = x0 - xd * rayDir;
        float  Lam       = dot(z, cross(x0, rayDir));
        float  omc       = cosT > 0.0 ? dot(perp, perp) / (1.0 + cosT) : 1.0 - cosT;   // 1 - c without cancellation
        float  r2        = r0 * r0;
        float3 dxz       = cross(rayDir, z);
        float3 zxx       = cross(z, x0);
        float3 da = (dxz - dot(dxz, rayDir) * rayDir) * (1.0 / (r2 * omc) - 0.5 / r2)
                  - Lam * xi * ((2.0 - cosT) / (r2 * r2 * omc * omc))
                  + (1.0 + cosT) * (zxx - dot(zxx, rayDir) * rayDir) / (r2 * r0);
        bent += 2.0 * M * a * da;
    }
    bentDir = normalize(bent);
    return atan2(length(cross(rayDir, bentDir)), dot(rayDir, bentDir));
}

// The impact parameter (in M) beyond which the series is good to `tolRad`: the
// terms it leaves out are the spin's cubic cross term (about 10 pi |a|/M u^3, measured
// against the integrator at a finite camera distance: 10 to 32 |a| u^3) and the 4th
// order (3465 pi/64 u^4 ~ 170 u^4), each with 1.5x headroom. Never below minB.
float WeakFieldAutoB(float aOverM, float tolRad, float minB)
{
    float tol = max(tolRad, 1e-9);
    float bSpin  = pow(15.0 * 3.14159265 * abs(aOverM) / tol, 1.0 / 3.0);
    float bOrder = pow(255.0 / tol, 0.25);
    return max(minB, max(bSpin, bOrder));
}

// Everything the ray could hit must lie within its closest approach. starMinRadius is the
// radius the integrator really tests the star with (inflated to about a pixel at its
// distance, MakeKSScene): a ray passing between the true and the inflated radius would
// otherwise take the shortcut and miss a star the integrator would have drawn.
float WeakFieldReach(GpuBlackHole bh, float weakB, float starMinRadius)
{
    float M     = BH_Mass(bh);
    float reach = weakB * M;
    if (BH_DiskEnabled(bh))       reach = max(reach, BH_DiskOuter(bh) + 4.0 * M);
    if (bh.objPosSize.w > 0.0)    reach = max(reach, length(bh.objPosSize.xyz) + 2.0 * bh.objPosSize.w + 4.0 * M);
    if (bh.starPosRadius.w > 0.0)
        reach = max(reach, length(bh.starPosRadius.xyz) + max(bh.starPosRadius.w, starMinRadius) + 4.0 * M);
    return reach;
}

// The direction the photon actually leaves the camera in: the spatial part of its
// coordinate velocity dX = g^{mu nu} P_nu (RhsKS), so the moving observer's
// aberration (about sqrt(2M/r) for the default infalling camera, 14 px at 10^4 M)
// is in it. The raw camera direction is not.
float3 WeakFieldPhotonDirKS(double3 pos, double4 P, double M, double a)
{
    KSPoint k  = EvalKS(pos, M, a);
    double  lp = SumDot(k.l_up, P);
    double3 v  = double3(P[1] - k.f * k.l_up[1] * lp,
                         P[2] - k.f * k.l_up[2] * lp,
                         P[3] - k.f * k.l_up[3] * lp);
    return normalize((float3) v);
}

// The shortcut threshold for one ray: the impact parameter (in M) beyond which the
// series error stays under `tolRad`, never below minB and never inside anything the
// ray could hit.
float WeakFieldAutoReach(GpuBlackHole bh, float tolRad, float minB, float starMinRadius)
{
    return WeakFieldReach(bh, WeakFieldAutoB(BH_Spin(bh) / max(BH_Mass(bh), 1e-30), tolRad, minB), starMinRadius);
}

// The VR / preview entry.
//   weakB : > 0 fixed threshold (impact parameter in M); < 0 automatic: the series
//           error stays under tolRad, with |weakB| as the floor; 0 never.
float WeakFieldDeflection(GpuBlackHole bh, float3 x0, float3 rayDir, float weakB, float tolRad,
                          float starMinRadius, inout float3 bentDir)
{
    if (weakB == 0.0)
        return -1.0;
    float reach = weakB > 0.0 ? WeakFieldReach(bh, weakB, starMinRadius)
                              : WeakFieldAutoReach(bh, tolRad, -weakB, starMinRadius);
    return WeakFieldDeflectionCore(BH_Mass(bh), BH_Spin(bh), x0, rayDir, reach, bentDir);
}

#endif // BLACKHOLE_WEAK_FIELD_HLSL
