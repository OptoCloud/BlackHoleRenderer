// ParticleLab/ParticleCommon.hlsli - shared bindings, push constants and helpers
// for the GPU particle renderer (clear / splat / tonemap compute passes). Mirrors
// the math the old CPU renderer in ParticleLab.cpp used (Project / ColorByRadius /
// Reinhard tonemap), so the GPU output matches the previous CPU output.
//
// Binding 0: the HDR target (RGBA16F, GENERAL layout) all three passes touch.
// Binding 1: the per-frame particle buffer (xyz = world pos, w = type tag), only
//            read by the splat pass.
//
// ASCII only (project HLSL rule). No [[vk::image_format]] mismatch: the target is
// rgba16f and we declare it as such so typed loads in the splat/tonemap passes are
// well-defined.

#ifndef PARTICLE_COMMON_HLSLI
#define PARTICLE_COMMON_HLSLI

[[vk::image_format("rgba16f")]]
[[vk::binding(0, 0)]] RWTexture2D<float4>      Target;
[[vk::binding(1, 0)]] StructuredBuffer<float4> Particles;

// Point .w encoding (kept in sync with ParticleGpuRenderer.h / the extract kernel):
//   w >= 0  -> particle. floor(w) = k: 1..254 = smoothing length h/hMax (0 = unknown);
//             frac(w) = internal energy u / tMax (0 = unknown). h sizes the gas blob,
//             u colours it.
//   w == -1 -> inner ring sample,  w == -2 -> outer ring sample.
static const float RING_INNER = -1.0;
static const float RING_OUTER = -2.0;

struct Push
{
    float4 c0, c1, c2, c3;  // view-projection matrix, as 4 columns (glm column-major)
    float4 view;            // x = width, y = height, z = pointRadius (px) OR gas blob scale * hMax (world), w = rInner
    float4 misc;            // x = rOuter, y = exposure, z = horizonCx, w = horizonCy
    float4 misc2;           // x = horizonRadius, y = count, z = bgR, w = bgG
    float4 misc3;           // x = bgB, y = colorMode(0 radius/1 temp) + 2 if GAS mode, z = tMin, w = tMax
};
[[vk::push_constant]] Push pc;

// Project a world point with the column-major VP. Returns (px, py, valid): valid<0
// means cull (behind camera / outside the [0,1] depth range). Avoids `out bool`
// on purpose - see the shader rules in CONTRIBUTING.md.
float3 ProjectPoint(float3 world)
{
    float4 clip = pc.c0 * world.x + pc.c1 * world.y + pc.c2 * world.z + pc.c3;
    if (clip.w <= 1e-5)            return float3(0, 0, -1);
    float3 ndc = clip.xyz / clip.w;
    if (ndc.z < 0.0 || ndc.z > 1.0) return float3(0, 0, -1);
    float px = (ndc.x * 0.5 + 0.5) * pc.view.x;
    float py = (1.0 - (ndc.y * 0.5 + 0.5)) * pc.view.y;   // flip y for screen
    return float3(px, py, 1.0);
}

// Inner(hot, blue-white) -> outer(cool, orange-red), brighter inside. Matches the
// old CPU ColorByRadius exactly.
float3 ColorByRadius(float r)
{
    float t = (r - pc.view.w) / max(1e-3, pc.misc.x - pc.view.w);
    t = saturate(t);
    float3 hot  = float3(0.65, 0.8, 1.0);
    float3 cool = float3(1.0, 0.45, 0.15);
    float intensity = lerp(1.5, 0.4, t);
    return lerp(hot, cool, t) * intensity;
}

// Temperature colour map from internal energy u: cold deep-red -> warm orange ->
// hot blue-white, brighter when hotter. tMin/tMax (push misc3.zw) set the range.
float3 ColorByTemp(float u)
{
    float t = saturate((u - pc.misc3.z) / max(1e-6, pc.misc3.w - pc.misc3.z));
    float3 cold = float3(1.0, 0.15, 0.05);
    float3 warm = float3(1.0, 0.7, 0.25);
    float3 hot  = float3(0.75, 0.85, 1.0);
    float3 c = (t < 0.5) ? lerp(cold, warm, t * 2.0) : lerp(warm, hot, (t - 0.5) * 2.0);
    return c * lerp(0.6, 1.7, t);
}

#endif // PARTICLE_COMMON_HLSLI
