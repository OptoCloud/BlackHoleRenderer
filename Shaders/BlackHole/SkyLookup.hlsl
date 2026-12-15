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
        return StarfieldSky(bh.starfieldOrigin.xyz, dir, radius, bh.starfield0, bh.starfield1, bh.starfieldNear)
             + SkySun(dir, radius, bh.sunDirSize, bh.sunColor);
    if (BH_SkyProcedural(bh))
        return SkyColorFull(dir, radius, bh.skyLook, bh.sunDirSize, bh.sunColor);
    return cube.SampleLevel(smp, dir, lod).rgb;
}

// The sky seen along `dir` by a camera ray of conserved p_t = pT (SampleSkyKS, then
// SkyDopplerKS). "Relativistic shading OFF" (disk debug 2) leaves the sky unshifted too.
float3 SampleSkyShiftedKS(TextureCube<float4> cube, SamplerState smp, float3 dir, float radius, float lod,
                          GpuBlackHole bh, float pT)
{
    float3 c = SampleSkyKS(cube, smp, dir, radius, lod, bh);
    if (BH_DiskDebug(bh) == 2)
        return c;
    return SkyDopplerKS(c, pT > 0.0 ? 1.0 / pT : 0.0, bh.diskLook3.w);
}

#endif // BLACKHOLE_SKY_LOOKUP_HLSL
