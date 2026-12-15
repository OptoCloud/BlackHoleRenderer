// BlackHole/TransportCommon.hlsl - what the full tracer (TileTransport) and the preview /
// VR tracer (Progressive/SparseTransport, fp64 and fp32) must do identically. It used to be
// copied into both; a fix made in one and forgotten in the other would only show as a
// difference between the preview and the final render.
//
// Include after GeodesicKS.hlsl, Disk.hlsl and FlatSpace/SkyModel.hlsli.

#ifndef BLACKHOLE_TRANSPORT_COMMON_HLSL
#define BLACKHOLE_TRANSPORT_COMMON_HLSL

#include "SkyLookup.hlsl"                 // SampleSkyKS

// Radius at which a ray counts as escaped. Always beyond the camera, so the camera never
// starts on the escape boundary (that knife-edge once flipped the whole lensed region to
// plain sky on a sub-degree orbit), and beyond the companion star and the scene object, or
// rays would "escape" to the sky before they could reach them. (A star's tidal radius can
// be well outside the default radius: a 12 R_sun star at Sgr A* cannot come closer than
// about 80 M.)
// starMinRadius: the radius the integrator really tests the star with (it is inflated to
// about a pixel for a small, distant star), so the domain must reach that far too.
double EscapeRadiusKS(double3 startBH, GpuBlackHole bh, float starMinRadius)
{
    double M       = (double) BH_Mass(bh);
    double camDist = LengthKS(startBH);
    double rEscape = max((double) BH_InfluenceRadius(bh), camDist * 1.25 + 4.0 * M);
    // The disk: its outer edge can lie beyond the influence radius (outer radius up to
    // 60 M, influence radius down to 10 M), and the volumetric gas reaches VOL_SLAB_SIGMAS
    // (4) scale heights H = hr * r off the plane, so rho <= rOuter * (1 + 4 hr).
    if (BH_DiskEnabled(bh))
        rEscape = max(rEscape, (double) (BH_DiskOuter(bh) * (1.0 + 4.0 * max(bh.diskLook2.w, 0.0))) + 4.0 * M);
    if (bh.objPosSize.w > 0.0)
        rEscape = max(rEscape, (double) (length(bh.objPosSize.xyz) + 2.0 * bh.objPosSize.w) + 4.0 * M);
    if (bh.starPosRadius.w > 0.0)
        rEscape = max(rEscape, (double) (length(bh.starPosRadius.xyz) + max(bh.starPosRadius.w, starMinRadius)) + 4.0 * M);
    return rEscape;
}

// The scene as the integrator wants it. starMinRadius is the caller's: it depends on the
// pixel's footprint at the star's distance.
KSScene MakeKSScene(GpuBlackHole bh, float starMinRadius)
{
    KSScene s;
    s.diskOn        = BH_DiskEnabled(bh);
    s.diskDir       = BH_DiskDirection(bh);
    s.diskInner     = (double) BH_DiskInner(bh);
    s.diskOuter     = (double) BH_DiskOuter(bh);
    s.diskLook      = bh.diskLook;
    s.diskLook2     = bh.diskLook2;
    s.diskLook3     = bh.diskLook3;
    s.starPosRadius = bh.starPosRadius;
    s.starMinRadius = starMinRadius;
    s.objPosSize    = bh.objPosSize;
    s.objParams     = bh.objParams;
    s.sunDirSize    = bh.sunDirSize;
    s.sunColor      = bh.sunColor;
    s.diskDebug     = BH_DiskDebug(bh);
    return s;
}

// Colour of a ray that ended on a surface: the thin disk sheet, the scene object or the
// companion star. Returns false (colour untouched) for every other outcome; the caller
// handles sky, capture, exhausted steps and the gas composite.
// P0 is the ray's initial covariant momentum (past-directed: the arriving photon is -P0).
bool ShadeSurfaceOutcomeKS(KSResult gr, double3 startBH, double4 P0, GpuBlackHole bh, inout float3 color)
{
    float M = BH_Mass(bh), a = BH_Spin(bh);
    if (gr.outcome == KS_DISK)
    {
        double E  = P0[0];
        double Lz = -(startBH.x * P0[2] - startBH.y * P0[1]);
        double lambda = (abs(E) > 1e-30) ? Lz / E : 0.0;
        color = ShadeDisk((double) M, (double) a, BH_DiskDirection(bh), lambda, E, gr.diskR, (double) BH_DiskInner(bh), gr.diskDensity,
                          BH_DiskDebug(bh), bh.diskLook, bh.sunDirSize, bh.sunColor);
        if (BH_DiskDebug(bh) == 0) color *= PhotonRingGain(gr.sweep, bh.diskLook2.z);
        return true;
    }
    if (gr.outcome == KS_OBJECT)
    {
        // Static-emitter redshift at the hit point, with the Kerr-Schild g_tt (off the
        // equator and at high spin the Schwarzschild sqrt(1 - 2M/r) is far off this close).
        float g = (float) StaticEmitterRedshiftKS((double3) gr.objHit, (double) M, (double) a, abs(P0[0]));
        color = ShadeObject(gr.objHit, gr.objNormal, gr.objView, bh.objColor.rgb,
                            bh.sunDirSize, bh.sunColor, bh.diskLook.y, g, gr.objSunVis, gr.objDiskVis);
        return true;
    }
    if (gr.outcome == KS_STAR)
    {
        float g = (float) StaticEmitterRedshiftKS(gr.starHit, (double) M, (double) a, abs(P0[0]));
        color = ShadeStar(g, gr.starMu, bh.starColor.rgb, gr.starScale);
        return true;
    }
    return false;
}

#endif // BLACKHOLE_TRANSPORT_COMMON_HLSL
