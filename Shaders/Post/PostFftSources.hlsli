// Post/PostFftSources.hlsli - the FFT-stage sources, one texel each (the lens-PSF bloom input).
// Part of the shared post-process source (PostShared.hlsli includes every part), compiled
// by C++ and DXC; rules in PostCompat.hlsli. Pure ASCII.

#ifndef POST_FFT_SOURCES_HLSLI
#define POST_FFT_SOURCES_HLSLI

#include "Post/PostCommon.hlsli"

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

#endif // POST_FFT_SOURCES_HLSLI
