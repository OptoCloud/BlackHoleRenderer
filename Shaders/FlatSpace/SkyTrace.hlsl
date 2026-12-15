// FlatSpace/SkyTrace.hlsl - Compute shader that traces rays against a sky cubemap.
// For each pixel, reconstructs the world-space ray direction from the camera,
// samples the cubemap, and writes the result to a storage image.

#include "../Common/Camera.hlsl"
#include "../BlackHole/BlackHoleCommon.hlsl"   // GpuBlackHole: the starfield settings
#include "Starfield.hlsli"                     // the physical starfield (also includes SkyModel.hlsli)

// Set 0, binding 0: Camera uniform buffer
[[vk::binding(0, 0)]] ConstantBuffer<CameraData> camera;

// Set 0, binding 1: Output storage image
[[vk::binding(1, 0)]] RWTexture2D<float4> OutputImage;

// Set 1, binding 0: Sky cubemap (sampled image)
[[vk::binding(0, 1)]] TextureCube<float4> SkyCubemap;
// Set 1, binding 1: Sky sampler
[[vk::binding(1, 1)]] SamplerState        SkySampler;
// Set 1, binding 2: the black hole parameters (read for the physical starfield only)
[[vk::binding(2, 1)]] ConstantBuffer<GpuBlackHole> bh;

struct PushConstants
{
    uint   width;
    uint   height;
    uint   pad0, pad1;
    float4 lens;   // xyz: the hole relative to the camera, w: its mass M (same units); w <= 0 = no lens
    float4 glowPt;  // the unresolved disk / star as a point of light at the hole: rgb = flux
                    // (radiance x steradians), w = spread sigma (radians); w <= 0 = none
};

[[vk::push_constant]] PushConstants pc;

// The point of light, a normalised Gaussian around the hole's direction: summed over
// the pixels it gives back the flux, however the pixel grid falls.
float3 PointLight(float3 rayDir)
{
    if (pc.glowPt.w <= 0.0 || pc.lens.w <= 0.0)
        return float3(0.0, 0.0, 0.0);
    float3 toHole = normalize(pc.lens.xyz);
    float  c      = dot(rayDir, toHole);
    if (c <= 0.0)
        return float3(0.0, 0.0, 0.0);
    float  s2     = max(1.0 - c * c, 0.0);              // sin^2 of the angle off the hole
    float  sig2   = pc.glowPt.w * pc.glowPt.w;
    return pc.glowPt.rgb * (exp(-0.5 * s2 / sig2) / (6.2831853 * sig2));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.width || id.y >= pc.height)
        return;

    float3 rayDir = ReconstructWorldRay(id.xy, float2(pc.width, pc.height), camera.invViewProj);
    float3 glow   = PointLight(rayDir);

    // The far tier's hole: too small to resolve, but it still bends the light of the
    // stars around it (weak-field point lens, the same series as WeakField.hlsl,
    // weighted by the share of the path a finite-distance observer covers).
    if (pc.lens.w > 0.0)
    {
        float  M      = pc.lens.w;
        float  r0     = max(length(pc.lens.xyz), 1e-6);
        float3 toHole = pc.lens.xyz / r0;
        float  cosT   = dot(rayDir, toHole);
        float3 perp   = toHole - cosT * rayDir;
        float  sinT   = length(perp);
        float  b      = r0 * sinT;
        if (cosT > 0.0 && b < 5.196152 * M)
        {
            OutputImage[id.xy] = float4(glow, 1.0);   // captured: the shadow (plus the point)
            return;
        }
        float u     = M / max(b, 5.196152 * M);
        float alpha = 0.5 * (1.0 + cosT) * (4.0 * u + 11.780972 * u * u + 42.666668 * u * u * u);
        float3 n    = perp / max(sinT, 1e-6);
        rayDir      = normalize(rayDir * cos(alpha) + n * sin(alpha));
    }

    // The physical starfield is computed per ray (the cubemap only holds the procedural sky).
    // It is the same lookup the tracers use, seen from the hole's position in the field.
    if (bh.starfield0.w > 0.5)
    {
        float3 dx    = ReconstructWorldRay(id.xy + uint2(1, 0), float2(pc.width, pc.height), camera.invViewProj) - rayDir;
        float  skyRad = 0.5 * length(dx);
        float3 stars = StarfieldSky(bh.starfieldOrigin.xyz, rayDir, skyRad, bh.starfield0, bh.starfield1, bh.starfieldNear)
                     + SkySun(rayDir, skyRad, bh.sunDirSize, bh.sunColor);
        OutputImage[id.xy] = float4(stars + glow, 1.0);
        return;
    }

    float  skyLod = SkyPixelLod(SkyCubemap, float2(id.xy) + 0.5, float2(pc.width, pc.height), camera.invViewProj);
    float4 skyColor = SkyCubemap.SampleLevel(SkySampler, rayDir, skyLod);

    OutputImage[id.xy] = float4(skyColor.rgb + glow, skyColor.a);
}
