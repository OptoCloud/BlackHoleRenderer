// FlatSpace/SkyPostProcess.hlsl - finishing pass over the generated sky cubemap:
// a soft glow around bright stars, then a dither for the 11-bit float target.

#include "../Common/Rec709.hlsli"

[[vk::binding(0, 0)]] [[vk::image_format("r11f_g11f_b10f")]] RWTexture2DArray<float4> Cubemap;

struct PushConstants
{
    uint  faceSize;
    uint  faceIndex;
    float glowRadius;
    float glowIntensity;
};

[[vk::push_constant]] PushConstants pc;

#include "FlatSpace/SkyModel.hlsli"   // SkyHashU

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.faceSize || id.y >= pc.faceSize)
        return;

    float3 center = Cubemap[uint3(id.xy, pc.faceIndex)].rgb;

    // Gather glow from bright neighbours. The star mask is a soft ramp well above
    // the brightest diffuse glow (the bulge peaks near 0.3), so the galaxy itself
    // never trips it and the mask has no contour of its own. Normalizing by the
    // gaussian's full mass keeps this a true blur: a lone star spreads its light
    // instead of painting a flat plateau over its neighbourhood.
    float3 glow = float3(0, 0, 0);
    int    radius = int(pc.glowRadius);
    float  sigma = pc.glowRadius * 0.5;
    float  invSigSq = 1.0 / (sigma * sigma);

    for (int dy = -radius; dy <= radius; dy++)
    {
        for (int dx = -radius; dx <= radius; dx++)
        {
            if (dx == 0 && dy == 0) continue;

            int sx = int(id.x) + dx;
            int sy = int(id.y) + dy;
            if (sx < 0 || sx >= int(pc.faceSize) || sy < 0 || sy >= int(pc.faceSize))
                continue;

            float3 s = Cubemap[uint3(uint2(sx, sy), pc.faceIndex)].rgb;
            float  m = saturate((Rec709Luminance(s) - 0.45) / 0.5);
            if (m > 0.0)
                glow += s * (exp(-0.5 * float(dx * dx + dy * dy) * invSigSq) * m);
        }
    }

    float3 result = center + glow * (pc.glowIntensity / max(6.2831853 * sigma * sigma, 1e-3));

    // The cubemap is B10G11R11: 6 mantissa bits (5 for blue), i.e. ~1.5-3% steps,
    // which posterizes the smooth galactic glow into visible contour bands. A
    // +-half-step multiplicative dither trades the bands for imperceptible grain.
    uint  h  = SkyHashU(id.x * 0x8da6b343u ^ id.y * 0xd8163841u ^ pc.faceIndex * 0xcb1ab31fu);
    float3 n = float3(float(h & 1023u), float((h >> 10) & 1023u), float((h >> 20) & 1023u)) / 1023.0 - 0.5;
    result *= 1.0 + n * float3(1.0 / 64.0, 1.0 / 64.0, 1.0 / 32.0);

    // Never let a NaN/Inf reach the cubemap (see SkyModel.hlsli, SkyToGalactic).
    result = min(max(result, float3(0, 0, 0)), float3(60000.0, 60000.0, 60000.0));
    Cubemap[uint3(id.xy, pc.faceIndex)] = float4(result, 1.0);
}
