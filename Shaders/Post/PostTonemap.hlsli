// Post/PostTonemap.hlsli - the tone-mapping operators (None, Reinhard, ACES, AgX).
// Part of the shared post-process source (PostShared.hlsli includes every part), compiled
// by C++ and DXC; rules in PostCompat.hlsli. Pure ASCII.

#ifndef POST_TONEMAP_HLSLI
#define POST_TONEMAP_HLSLI

#include "Post/PostCommon.hlsli"
#include "Post/PostHeadroom.hlsli"

// --------------------------------------------------------------------------
// Tone-mapping operators (linear HDR in, linear display-referred out, before gamma).
// --------------------------------------------------------------------------
PP_FN float3 TonemapReinhard(float3 x)
{
    return TonemapReinhardH(x, 1.0f);
}

// Narkowicz 2015 ACES filmic fit.
PP_FN float3 TonemapACES(float3 x)
{
    const float a = 2.51f, b = 0.03f, c = 2.43f, d = 0.59f, e = 0.14f;
    float3 num = x * (a * x + F3(b));
    float3 den = x * (c * x + F3(d)) + F3(e);
    return pclamp(num / den, 0.0f, 1.0f);
}

// Minimal AgX (Troy Sobotka's AgX, Benjamin Wrensch's compact approximation).
PP_FN float3 AgxContrastApprox(float3 x)
{
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return 15.5f * x4 * x2 - 40.14f * x4 * x + 31.96f * x4 - 6.868f * x2 * x
           + 0.4298f * x2 + 0.1191f * x - F3(0.00232f);
}

PP_FN float3 TonemapAgX(float3 val)
{
    // AgX inset (sRGB -> AgX base) and outset matrices, as columns: M * v = c0 v.x + c1 v.y + c2 v.z.
    const float3 i0 = float3(0.842479062253094f,  0.0423282422610123f, 0.0423756549057051f);
    const float3 i1 = float3(0.0784335999999992f, 0.878468636469772f,  0.0784336f);
    const float3 i2 = float3(0.0792237451477643f, 0.0791661274605434f, 0.879142973793104f);
    const float3 o0 = float3( 1.19687900512017f,  -0.0528968517574562f, -0.0529716355144438f);
    const float3 o1 = float3(-0.0980208811401368f, 1.15190312990417f,   -0.0980434501171241f);
    const float3 o2 = float3(-0.0990297440797205f,-0.0989611768448433f,  1.15107367264116f);

    const float minEv = -12.47393f;
    const float maxEv = 4.026069f;

    float3 v = i0 * val.x + i1 * val.y + i2 * val.z;
    v = pmax(v, F3(1e-10f));
    v = pclamp(plog2v(v), minEv, maxEv);
    v = (v - F3(minEv)) / (maxEv - minEv);
    v = AgxContrastApprox(v);
    v = o0 * v.x + o1 * v.y + o2 * v.z;
    // AgX is authored in 2.2-gamma display space; linearize so the shared encode is uniform.
    return ppow(pclamp(v, 0.0f, 1.0f), F3(2.2f));
}

PP_FN float3 ApplyTonemap(float3 hdr, uint op)
{
    if (op == kTonemapReinhard) return TonemapReinhard(hdr);
    if (op == kTonemapACES)     return TonemapACES(hdr);
    if (op == kTonemapAgX)      return TonemapAgX(hdr);
    return hdr;
}

// The operator for a display with headroom h = peak / paper white (a PostParams
// displayHeadroom; 1 or less is an SDR display and returns the operator exactly). Reinhard
// rolls off to h instead of 1. ACES and AgX end at 1, so above their shoulder the larger of
// their value and the Reinhard-to-h curve is shown: the same picture up to about white, then
// the highlights keep rising to the peak instead of clipping at paper white. None has no
// curve and is not changed.
PP_FN float3 ApplyTonemap(float3 hdr, uint op, float headroom)
{
    if (headroom <= 1.0f || op == kTonemapNone)
        return ApplyTonemap(hdr, op);
    if (op == kTonemapReinhard)
        return TonemapReinhardH(hdr, headroom);
    return pmax(ApplyTonemap(hdr, op), TonemapReinhardH(pmax(hdr, F3(0.0f)), headroom));
}

#endif // POST_TONEMAP_HLSLI
