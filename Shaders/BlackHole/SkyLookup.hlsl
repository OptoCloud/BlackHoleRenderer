// BlackHole/SkyLookup.hlsl - the sky every tracer shows: the full render (TileTransport),
// the preview / VR tracer (SparseTransport), its far-field split (GenerateSamples) and the
// analytic shadow. One copy, so the sky modes cannot drift apart between them.
//
// Needs BlackHoleCommon.hlsl (GpuBlackHole) first.

#ifndef BLACKHOLE_SKY_LOOKUP_HLSL
#define BLACKHOLE_SKY_LOOKUP_HLSL

#include "../FlatSpace/SkyModel.hlsli"
#include "../FlatSpace/Starfield.hlsli"   // the opt-in physical starfield sky
#include "SkyDoppler.hlsli"               // SkyDopplerKS: the frequency shift the camera sees

// The sky seen along `dir`: computed per ray (procedural, starfield) or read from the
// cubemap. `radius` is the ray's footprint on the sky in radians (procedural), `lod` the
// matching cubemap mip. A real branch on purpose: HLSL evaluates both arms of
// `cond ? a : b`, and the procedural sky is the most expensive thing a typical ray does.
float3 SampleSkyKS(TextureCube<float4> cube, SamplerState smp, float3 dir, float radius, float lod, GpuBlackHole bh)
{
    if (bh.starfield0.w > 0.5)
        return StarfieldSky(bh.starfieldOrigin.xyz, dir, radius, bh.starfield0, bh.starfield1, bh.starfieldNear,
                           bh.starfieldNearShift)
             + SkySun(dir, radius, bh.sunDirSize, bh.sunColor);
    if (BH_SkyProcedural(bh))
        return SkyColorFull(dir, radius, bh.skyLook, bh.sunDirSize, bh.sunColor);
    return cube.SampleLevel(smp, dir, lod).rgb;
}

// A preview ray's footprint on the sky is g times its pixel's angle (aberration squeezes the
// sky ahead of a fast camera into few pixels), so stars there blend into glow instead of
// strobing; behind it narrows. The full render's lens-map Jacobian already holds this.
void SkyFootprintKS(float pT, inout float radius, inout float lod)
{
    float g = pT > 0.0 ? 1.0 / pT : 1.0;
    radius = min(radius * g, 3.0);
    lod    = max(lod + log2(g), 0.0);
}

// The sky seen along `dir` by a camera ray of conserved p_t = pT (SampleSkyKS, then
// SkyDopplerKS). "Relativistic shading OFF" (disk debug 2) leaves the sky unshifted too.
float3 ShiftSkyKS(float3 c, GpuBlackHole bh, float pT)
{
    if (BH_DiskDebug(bh) == 2)
        return c;
    return SkyDopplerKS(c, pT > 0.0 ? 1.0 / pT : 0.0, bh.diskLook3.w);
}

float3 SampleSkyShiftedKS(TextureCube<float4> cube, SamplerState smp, float3 dir, float radius, float lod,
                          GpuBlackHole bh, float pT)
{
    return ShiftSkyKS(SampleSkyKS(cube, smp, dir, radius, lod, bh), bh, pT);
}

// The physical starfield split for the full render, which evaluates its stars once per pixel
// through the lens map's Jacobian (Starfield.hlsli SfKernel) rather than once per sub-sample:
// SampleStarfieldPixelKS is the starfield seen through one pixel (shifted), and
// SampleSunShiftedKS the rest of the sky (the nearby sun), still sampled per sub-sample since
// its disc edge is resolved. Only valid while the starfield is on (bh.starfield0.w > 0.5).
float3 SampleStarfieldPixelKS(float3 dir, SfKernel K, GpuBlackHole bh, float pT)
{
    // Footprint for the point / glow split of the far stars: a quarter pixel, the value the
    // full render used with its four sub-samples (so the far stars look as they did).
    return ShiftSkyKS(StarfieldSkyK(bh.starfieldOrigin.xyz, dir, 0.25 * K.pxSky, K, bh.starfield0, bh.starfield1,
                                    bh.starfieldNear, bh.starfieldNearShift), bh, pT);
}

float3 SampleSunShiftedKS(float3 dir, float radius, GpuBlackHole bh, float pT)
{
    return ShiftSkyKS(SkySun(dir, radius, bh.sunDirSize, bh.sunColor), bh, pT);
}

#endif // BLACKHOLE_SKY_LOOKUP_HLSL
