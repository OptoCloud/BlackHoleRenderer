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
#include "WeakFieldAuto.hlsli"   // WeakFieldAutoB
#include "WeakFieldKerr.hlsli"   // WeakFieldBendKerr
#include "WeakFieldGate.hlsli"   // WfShortcutApplies, WfBendFinite

// The core, independent of the UBO (the GPU test harness calls it directly).
// Returns the deflection angle (radians, >= 0) when the ray qualifies, or -1.
//   a      : the spin (length, signed; the axis is +Z)
//   x0     : ray origin relative to the hole
//   rayDir : unit ray direction at x0 (for the full render: the photon's own
//            coordinate velocity, which already holds the observer's aberration)
//   reach  : the ray (and its origin) must stay beyond this distance from the hole
float WeakFieldDeflectionCore(float M, float a, float3 x0, float3 rayDir, float reach, inout float3 bentDir)
{
    // The exact Schwarzschild bending for this observer distance and the spin to the order the
    // fits reach (WeakFieldKerr.hlsli). The gate (WeakFieldGate.hlsli) tests the straight-line
    // closest approach against the reach and the orbit's own impact parameter against 8 M, on
    // both sides of the closest approach: a ray heading away from the hole with B < 8 M is traced.
    if (!WfShortcutApplies(M, a, x0, rayDir, reach))
        return -1.0;
    WfBend r = WeakFieldBendKerr(M, a, x0, rayDir);
    // A non-finite result is traced, decided here rather than by a NaN compare in the caller.
    if (!WfBendFinite(r))
        return -1.0;
    bentDir = r.dir;
    // Without spin alpha is a sum of order-one terms and can round to a few 1e-8 below zero for a
    // ray far out heading away; the direction is right, so the ray stays accepted.
    return max(r.alpha, 0.0);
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
float WeakFieldAutoReach(GpuBlackHole bh, float tolRad, float minB, float starMinRadius, float3 x0)
{
    float M = max(BH_Mass(bh), 1e-30);
    return WeakFieldReach(bh, WeakFieldAutoB(BH_Spin(bh) / M, tolRad, minB, length(x0) / M), starMinRadius);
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
                              : WeakFieldAutoReach(bh, tolRad, -weakB, starMinRadius, x0);
    return WeakFieldDeflectionCore(BH_Mass(bh), BH_Spin(bh), x0, rayDir, reach, bentDir);
}

#endif // BLACKHOLE_WEAK_FIELD_HLSL
