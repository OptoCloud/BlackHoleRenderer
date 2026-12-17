// Post/PostBloom.hlsli - the bloom pyramid: bright pass, downsample and upsample, one
// destination texel each.
// Part of the shared post-process source (PostShared.hlsli includes every part), compiled
// by C++ and DXC; rules in PostCompat.hlsli. Pure ASCII.

#ifndef POST_BLOOM_HLSLI
#define POST_BLOOM_HLSLI

#include "Post/PostCommon.hlsli"
#include "Post/PostHeadroom.hlsli"

// --------------------------------------------------------------------------
// Bloom pyramid. Each returns one destination texel.
// --------------------------------------------------------------------------
PP_FN float3 BloomBilinear(PostImg src, int srcW, int srcH, float2 pos, float exposure)
{
    int   x0 = int(pfloor(pos.x));
    int   y0 = int(pfloor(pos.y));
    float fx = pos.x - float(x0);
    float fy = pos.y - float(y0);
    float3 p00 = XYZ(ImgLoadClamped(src, x0,     y0,     srcW, srcH)) * exposure;
    float3 p10 = XYZ(ImgLoadClamped(src, x0 + 1, y0,     srcW, srcH)) * exposure;
    float3 p01 = XYZ(ImgLoadClamped(src, x0,     y0 + 1, srcW, srcH)) * exposure;
    float3 p11 = XYZ(ImgLoadClamped(src, x0 + 1, y0 + 1, srcW, srcH)) * exposure;
    return plerp(plerp(p00, p10, fx), plerp(p01, p11, fx), fy);
}

PP_FN float3 BloomBrightPass(float3 c, float threshold, float knee)
{
    c = HalfRangeLight(c);
    float lum = pdot(c, float3(0.2126f, 0.7152f, 0.0722f));
    float lo  = threshold - knee;
    float hi  = threshold + knee;
    float t;
    if (lum < lo)
        t = 0.0f;
    else if (lum > hi || knee < 1e-5f)
        t = (lum - threshold) / pfmax(lum, 1e-6f);
    else
    {
        float x = lum - lo;
        t = x * x / (4.0f * knee * pfmax(lum, 1e-6f));
    }
    return c * pclamp(t, 0.0f, 1.0f);
}

PP_FN float KarisWeight(float3 c)
{
    return 1.0f / (1.0f + pdot(c, float3(0.2126f, 0.7152f, 0.0722f)));
}

struct BloomTaps
{
    float3 A, B, C, D, E;
};

PP_FN BloomTaps BloomSampleGroups(PostImg src, int srcW, int srcH, int dstX, int dstY, float exposure)
{
    // Centre of the 2 x 2 source block in BloomBilinear's coordinates (integers are texel
    // centres): + 0.5. Every tap then averages a 2 x 2 block and each source texel gets the
    // same weight (+ 1 read single texels: parity-dependent, and the halo drifted per level).
    float2 sc = float2(float(dstX), float(dstY)) * 2.0f + 0.5f;
    BloomTaps taps;
    taps.A = BloomBilinear(src, srcW, srcH, sc + float2(-1, -1), exposure);
    taps.B = BloomBilinear(src, srcW, srcH, sc + float2(+1, -1), exposure);
    taps.C = BloomBilinear(src, srcW, srcH, sc + float2(-1, +1), exposure);
    taps.D = BloomBilinear(src, srcW, srcH, sc + float2(+1, +1), exposure);
    taps.E = BloomBilinear(src, srcW, srcH, sc,                  exposure);
    return taps;
}

// Bloom level 0: bright-pass + Karis-weighted 13-tap downsample of the HDR.
PP_FN float3 BloomBrightDownsamplePixel(PostImg src, int srcW, int srcH, int dstX, int dstY,
                                        float exposure, float threshold, float knee)
{
    const BloomTaps taps = BloomSampleGroups(src, srcW, srcH, dstX, dstY, exposure);
    float3 A = BloomBrightPass(taps.A, threshold, knee);
    float3 B = BloomBrightPass(taps.B, threshold, knee);
    float3 C = BloomBrightPass(taps.C, threshold, knee);
    float3 D = BloomBrightPass(taps.D, threshold, knee);
    float3 E = BloomBrightPass(taps.E, threshold, knee);
    float wA = KarisWeight(A), wB = KarisWeight(B), wC = KarisWeight(C), wD = KarisWeight(D), wE = KarisWeight(E);
    float3 result = (A * wA + B * wB + C * wC + D * wD) * 0.125f + E * wE * 0.5f;
    float  wTotal = (wA + wB + wC + wD) * 0.125f + wE * 0.5f;
    return result / pfmax(wTotal, 1e-6f);
}

// Bloom levels 1..4: plain 13-tap box downsample (no bright-pass).
PP_FN float3 BloomDownsamplePixel(PostImg src, int srcW, int srcH, int dstX, int dstY)
{
    const BloomTaps taps = BloomSampleGroups(src, srcW, srcH, dstX, dstY, 1.0f);
    return (taps.A + taps.B + taps.C + taps.D) * 0.125f + taps.E * 0.5f;
}

// Map pixel centres between levels, including odd image sizes.
PP_FN float2 BloomLevelPosition(int x, int y, int w, int h, int levelW, int levelH)
{
    return (float2(float(x), float(y)) + 0.5f) * float2(float(levelW), float(levelH))
         / float2(float(w), float(h)) - 0.5f;
}

// Bloom upsample: 3x3 tent of the coarser level, accumulated into the finer level's
// existing value. Returns the new finer-level texel.
PP_FN float3 BloomUpsamplePixel(PostImg coarse, int coarseW, int coarseH, float3 fineExisting,
                                int fineW, int fineH, int fineX, int fineY, float scatter)
{
    float2 coarsePos = BloomLevelPosition(fineX, fineY, fineW, fineH, coarseW, coarseH);
    float3 s = F3(0.0f);
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
        {
            float wgt = (dx == 0 ? 2.0f : 1.0f) * (dy == 0 ? 2.0f : 1.0f);
            s += BloomBilinear(coarse, coarseW, coarseH, coarsePos + float2(float(dx), float(dy)), 1.0f) * wgt;
        }
    s /= 16.0f;
    // Even finite levels can overflow the half-float store when added.
    return HalfRangeLight(fineExisting + s * scatter);
}

// Bilinear sample of a half-res layer (bloom mip0 / flare buffer) at a full-frame pixel.
PP_FN float3 BloomGlow(PostImg bloomMip0, int mipW, int mipH, int px, int py, int fullW, int fullH)
{
    float2 bc = BloomLevelPosition(px, py, fullW, fullH, mipW, mipH);
    return BloomBilinear(bloomMip0, mipW, mipH, bc, 1.0f);
}

#endif // POST_BLOOM_HLSLI
