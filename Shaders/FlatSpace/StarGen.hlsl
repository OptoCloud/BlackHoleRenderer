// FlatSpace/StarGen.hlsl - Compute shader that splats one star onto the cubemap.
// Dispatched with N = starCount threads. Each thread splats one star onto the face
// it projects to, writing a small gaussian kernel.

struct Star
{
    float3 direction;
    float  brightness;
    float3 color;
    float  pad;
};

[[vk::binding(0, 0)]] [[vk::image_format("r11f_g11f_b10f")]] RWTexture2DArray<float4> Cubemap;
[[vk::binding(1, 0)]] StructuredBuffer<Star>   Stars;

struct PushConstants
{
    uint  faceSize;
    uint  starCount;
    float starSigma;   // gaussian sigma in pixels
    float pad;
};

[[vk::push_constant]] PushConstants pc;

#include "FlatSpace/CubeFace.hlsli"

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint starIdx = id.x;
    if (starIdx >= pc.starCount)
        return;

    Star star = Stars[starIdx];

    uint   face;
    float2 uv = CubeFaceUV(star.direction, face);

    float fSize = float(pc.faceSize);
    float px = (uv.x + 1.0) * 0.5 * fSize - 0.5;
    float py = (uv.y + 1.0) * 0.5 * fSize - 0.5;

    int cx = int(round(px));
    int cy = int(round(py));

    // Bright stars get bigger, softer halos; dim ones are compact
    float logBright = log2(max(star.brightness, 0.001)) + 3.0; // map brightness to ~0-6 range
    float sigma = pc.starSigma * (0.55 + 0.45 * saturate(logBright * 0.15));
    int radius = int(ceil(sigma * 3.0));
    radius = clamp(radius, 1, 128);   // raised for high-res faces (sigma scales with faceSize)

    float coreSigSq = sigma * sigma * 0.25; // tight core
    float haloSigSq = sigma * sigma;        // soft halo
    float invCoreSigSq = 1.0 / max(coreSigSq, 0.01);
    float invHaloSigSq = 1.0 / max(haloSigSq, 0.01);

    for (int dy = -radius; dy <= radius; dy++)
    {
        for (int dx = -radius; dx <= radius; dx++)
        {
            int sx = cx + dx;
            int sy = cy + dy;
            if (sx < 0 || sx >= int(pc.faceSize) || sy < 0 || sy >= int(pc.faceSize))
                continue;

            float distSq = (float(sx) - px) * (float(sx) - px)
                         + (float(sy) - py) * (float(sy) - py);

            // Skip pixels beyond 3-sigma of the halo
            if (distSq > haloSigSq * 9.0)
                continue;

            // Two-layer Airy-like profile: sharp core + diffuse halo
            float core = exp(-0.5 * distSq * invCoreSigSq);
            float halo = exp(-0.5 * distSq * invHaloSigSq);
            float weight = core * 0.6 + halo * 0.4;

            float4 contrib = float4(star.color * star.brightness * weight, 0.0);

            float4 current = Cubemap[uint3(uint2(sx, sy), face)];
            Cubemap[uint3(uint2(sx, sy), face)] = current + contrib;
        }
    }
}
