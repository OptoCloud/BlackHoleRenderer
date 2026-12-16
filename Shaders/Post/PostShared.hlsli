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

#include "Post/PostGrain.hlsli"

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
