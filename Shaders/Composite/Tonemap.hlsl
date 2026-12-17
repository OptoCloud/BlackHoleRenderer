// Composite/Tonemap.hlsl - Full-frame tone map + debug-view composite.
//
// Reads the full-frame HdrColor (and optionally HitMask / StepCount) and
// writes the final LDR-ish image to the Renderer's shared storage image
// that BlitToSwapchain consumes.
//
// The debug-view selector lets the user cycle through:
//   0 - normal tone-mapped HDR color
//   1 - hit mask (outside / absorbed / escaped / maxed / disk)
//   2 - step count heatmap
//   3 - closest-approach heatmap
//   4 - SSAA sample count heatmap
//   5 - escape-direction normal, color-encoded
//
// This uses a simple Reinhard operator and a fixed exposure. The selectable
// operators (ACES, AgX) live in the post chain (Post/PostShared.hlsli).

struct Push
{
    uint  width;
    uint  height;
    uint  debugView;     // 0=normal 1=hitmask 2=stepcount 3=closestR 4=ssaa 5=escapeDir
    float exposureEV;
    uint  maxStepBudget; // used to normalize step count heatmap
    float bloomIntensity;
    float maxClosestR;   // influence radius, used to normalize closest-approach heatmap
    uint  maxSsaaSamples; // used to normalize SSAA count heatmap
    float headroom;      // peak / paper white of an HDR display (1 = SDR Reinhard)
};

#include "../BlackHole/Codes.hlsli"
#include "Post/PostCompat.hlsli"
#include "Post/PostHeadroom.hlsli"

[[vk::push_constant]] Push pc;

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_HdrColor;
[[vk::binding(1, 0)]] [[vk::image_format("r32ui")]]   RWTexture2D<uint>   g_HitMask;
[[vk::binding(2, 0)]] [[vk::image_format("r32ui")]]   RWTexture2D<uint>   g_StepCount;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Output;
[[vk::binding(4, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Bloom; // 1/2-res bloom mip[0]
[[vk::binding(5, 0)]] [[vk::image_format("r32f")]]    RWTexture2D<float>  g_ClosestR;
[[vk::binding(6, 0)]] [[vk::image_format("r32ui")]]   RWTexture2D<uint>   g_SsaaCount;
[[vk::binding(7, 0)]] [[vk::image_format("rgba32f")]] RWTexture2D<float4> g_EscapeDir;

// Bilinear-upsample the 1/2-res bloom mip[0].
float3 BloomGlow(uint2 px)
{
    uint bw = (pc.width  + 1u) / 2u, bh = (pc.height + 1u) / 2u;
    float2 bc = (float2(px) + 0.5) / 2.0 - 0.5; // full-res px -> half-res bloom space
    int2 i0 = int2(floor(bc));
    float2 f = bc - float2(i0);
    int2 lim = int2(int(bw) - 1, int(bh) - 1);
    int2 p00 = clamp(i0,               int2(0, 0), lim);
    int2 p10 = clamp(i0 + int2(1, 0),  int2(0, 0), lim);
    int2 p01 = clamp(i0 + int2(0, 1),  int2(0, 0), lim);
    int2 p11 = clamp(i0 + int2(1, 1),  int2(0, 0), lim);
    float3 a = lerp(g_Bloom[uint2(p00)].rgb, g_Bloom[uint2(p10)].rgb, f.x);
    float3 b = lerp(g_Bloom[uint2(p01)].rgb, g_Bloom[uint2(p11)].rgb, f.x);
    return lerp(a, b, f.y);
}

float3 Heatmap(float t)
{
    // Simple magma-ish gradient: black -> red -> yellow -> white
    t = saturate(t);
    float3 c;
    c.r = smoothstep(0.0, 0.5, t);
    c.g = smoothstep(0.25, 0.75, t);
    c.b = smoothstep(0.55, 1.0, t);
    return c;
}

float3 HitMaskColor(uint kind)
{
    // 0 outside = black (skip, let HDR show through)
    // 1 absorbed (marched into horizon) = deep red
    // 2 escaped = cyan
    // 3 maxed = magenta
    // 4 disk = orange
    if (kind == HIT_ABSORBED) return float3(0.9, 0.1, 0.1);
    if (kind == HIT_ESCAPED)  return float3(0.1, 0.7, 0.9);
    if (kind == HIT_MAXED)    return float3(0.9, 0.2, 0.9);
    if (kind == HIT_DISK)     return float3(1.0, 0.5, 0.0);
    return float3(0.0, 0.0, 0.0);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.width || id.y >= pc.height)
        return;

    uint2 px = id.xy;
    float expo = exp2(pc.exposureEV);
    float3 hdr = g_HdrColor[px].rgb * expo;

    // Additive bloom (disk / photon-ring glow) on the normal view only.
    if (pc.debugView == 0u)
        hdr += pc.bloomIntensity * BloomGlow(px);

    // Reinhard maps HDR -> linear [0,1]. Do NOT gamma-encode here: the storage
    // image is linear RGBA16F and BlitToSwapchain copies it into the sRGB
    // swapchain, which applies the sRGB (gamma) encode. Encoding here too would
    // double-gamma and wash everything brighter than the sparse preview (which
    // writes linear and gets the single blit encode).
    float3 final = TonemapReinhardH(hdr, pc.headroom);

    // Debug view overlays.
    if (pc.debugView == 1u)
    {
        uint kind = g_HitMask[px] & HIT_KIND_MASK;   // low byte = centre-ray kind; 0x100 = a sub-sample hit the budget
        float3 overlay = HitMaskColor(kind);
        final = (kind == 0u) ? final : overlay;
    }
    else if (pc.debugView == 2u)
    {
        uint steps = g_StepCount[px];
        float t = float(steps) / max(float(pc.maxStepBudget), 1.0);
        final = Heatmap(t);
    }
    else if (pc.debugView == 3u)
    {
        // Closest-approach heatmap: bright = ray passed close to the black hole.
        // Untraced (outside influence sphere) pixels are stored as 1e30, which
        // saturates to 0 here - same appearance as the unaffected sky.
        float closestR = g_ClosestR[px];
        float t = 1.0 - saturate(closestR / max(pc.maxClosestR, 1.0));
        final = Heatmap(t);
    }
    else if (pc.debugView == 4u)
    {
        // SSAA sample count: shows where the photon-ring oversampling engaged.
        uint count = g_SsaaCount[px];
        float t = float(count) / max(float(pc.maxSsaaSamples), 1.0);
        final = Heatmap(t);
    }
    else if (pc.debugView == 5u)
    {
        // Escape-direction normal, color-encoded [-1,1] -> [0,1] per channel
        // (the buffer itself stores the raw direction, same pattern as
        // g_ClosestR storing raw distance rather than a pre-baked heatmap).
        float3 dir = g_EscapeDir[px].rgb;
        final = dir * 0.5 + 0.5;
    }

    g_Output[px] = float4(final, 1.0);
}
