// Post/PostShared.hlsli - every per-pixel post-process effect, ONCE, compiled by both C++
// (PostProcessCore.h includes it inside namespace bhr::post; the CPU backend runs it on a
// thread pool) and DXC (the GPU post chain, Shaders/Post/*.hlsl). Written in the common
// subset described in PostCompat.hlsli. The physics and the look of each effect are
// documented where the code is; the host-side settings, per-frame builders and lens
// precomputes live in Source/PostProcessCore (C++ only).
//
// Every function takes PostParams (flat scalars built once per frame from
// PostProcessSettings by MakePostParams) instead of the settings struct, so the same
// bytes can be uploaded to the GPU. Pure ASCII.

#ifndef POST_SHARED_HLSLI
#define POST_SHARED_HLSLI

#include "Post/PostCompat.hlsli"

#include "Post/PostConstants.hlsli"

#include "Post/PostCommon.hlsli"

#include "Post/PostTonemap.hlsli"

#include "Post/PostBloom.hlsli"

#include "Post/PostFlare.hlsli"

#include "Post/PostStress.hlsli"

#include "Post/PostComposite.hlsli"

#include "Post/PostCamera.hlsli"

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
    float luma     = pdot(ldr, float3(0.2126f, 0.7152f, 0.0722f));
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

// --------------------------------------------------------------------------
// FFT-stage sources, one texel each (the GPU and CPU fill their grids with these).
// --------------------------------------------------------------------------
// Lens-PSF bloom: the half-res exposed image, 2x2 box of finite non-negative values.
PP_FN float LensBloomSourceTexel(PostImg src, int w, int h, int x, int y, int ch, float expo)
{
    float acc = 0.0f;
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i)
        {
            const float v = ImgLoadClamped(src, 2 * x + i, 2 * y + j, w, h)[ch];
            acc += pisfinite(v) ? pmaxf(v, 0.0f) : 0.0f;
        }
    return 0.25f * acc * expo;
}

// The VHS record/playback chain: its own file, same rules.
#include "Post/PostVhs.hlsli"

#endif // POST_SHARED_HLSLI
