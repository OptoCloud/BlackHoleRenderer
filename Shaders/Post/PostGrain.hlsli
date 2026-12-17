// Post/PostGrain.hlsli - film grain (display space, after the tone map).
// Part of the shared post-process source (PostShared.hlsli includes every part), compiled
// by C++ and DXC; rules in PostCompat.hlsli. Pure ASCII.

#ifndef POST_GRAIN_HLSLI
#define POST_GRAIN_HLSLI

#include "Post/PostCommon.hlsli"
#include "../Common/Rec709.hlsli"

// --------------------------------------------------------------------------
// Film grain (display space, after the tone map).
// --------------------------------------------------------------------------
PP_FN float GrainHash(int ix, int iy, uint seed)
{
    uint h = uint(ix) * 73856093u ^ uint(iy) * 19349663u ^ seed * 83492791u;
    h ^= h >> 13; h *= 0x9E3779B1u; h ^= h >> 16;
    return float(h & 0xFFFFFFu) / float(0x1000000u);
}

PP_FN float GrainValueNoise(int px, int py, float clump, uint seed)
{
    float fx = float(px) / clump;
    float fy = float(py) / clump;
    int   x0 = int(pfloor(fx));
    int   y0 = int(pfloor(fy));
    float tx = fx - float(x0);
    float ty = fy - float(y0);
    tx = tx * tx * (3.0f - 2.0f * tx);
    ty = ty * ty * (3.0f - 2.0f * ty);
    float n00 = GrainHash(x0,     y0,     seed);
    float n10 = GrainHash(x0 + 1, y0,     seed);
    float n01 = GrainHash(x0,     y0 + 1, seed);
    float n11 = GrainHash(x0 + 1, y0 + 1, seed);
    return plerp(plerp(n00, n10, tx), plerp(n01, n11, tx), ty);
}

PP_FN float3 FilmGrainPixel(float3 ldr, int px, int py, PP_IN(PostParams) s)
{
    float luma     = Rec709Luminance(ldr);
    float response = pclamp(1.0f - pfabs(luma - 0.5f) * 2.0f, 0.0f, 1.0f) * s.grainStrength;

    uint lumaSeed   = s.grainSeed       + s.frameIndex * 2654435761u;
    uint chromaSeed = s.grainSeed + 1u  + s.frameIndex * 2654435761u;
    float lN = (GrainValueNoise(px, py, s.grainClump, lumaSeed)   - 0.5f) * 2.0f;
    float cN = (GrainValueNoise(px, py, s.grainClump, chromaSeed) - 0.5f) * 2.0f;

    float lGrain = lN * response;
    float cGrain = cN * response * s.grainChroma;

    float3 outc;
    outc.x = ldr.x + lGrain + cGrain;
    outc.y = ldr.y + lGrain - cGrain * 0.5f;
    outc.z = ldr.z + lGrain + cGrain * 0.5f;
    return pclamp(outc, 0.0f, 1.0f);
}

#endif // POST_GRAIN_HLSLI
