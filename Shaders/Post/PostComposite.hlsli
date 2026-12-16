// Post/PostComposite.hlsli - the composite and tone map of the normal (non-camera) styles.
// Part of the shared post-process source (PostShared.hlsli includes every part), compiled
// by C++ and DXC; rules in PostCompat.hlsli. Pure ASCII.

#ifndef POST_COMPOSITE_HLSLI
#define POST_COMPOSITE_HLSLI

#include "Post/PostTonemap.hlsli"
#include "Post/PostFlare.hlsli"
#include "Post/PostStress.hlsli"

// --------------------------------------------------------------------------
// Composite + tone map.
// --------------------------------------------------------------------------
PP_FN float3 GammaEncode(float3 c, float gamma)
{
    if (gamma <= 0.0f) return c;
    return ppow(pmax(c, F3(0.0f)), F3(1.0f / gamma));
}

// The optical image at (px,py): exposed HDR + bloom + flare, with lateral colour and tidal
// CA (each channel at its own stretched position) and vignetting. bloomMip0 / flareBuf are
// read only when bloom / flare is enabled.
PP_FN float3 CompositeOpticalPixel(PostImg hdr, int w, int h, int px, int py,
                                   PostImg bloomMip0, int mipW, int mipH,
                                   PostImg flareBuf, int flareW, int flareH,
                                   PP_IN(PostParams) s)
{
    float expo = pexp2(s.exposureEV);
    float3 c;
    const bool bloom = s.bloomEnable != 0u;
    const bool flare = s.flareEnable != 0u;

    if (s.stressTidalCA > 0.0f || s.lateralCA != 0.0f)
    {
        c = XYZ(ImgLoad(hdr, px, py, w)) * expo;
        if (bloom)
            c += BloomMix(s) * BloomGlow(bloomMip0, mipW, mipH, px, py, w, h);
        if (flare)
            c += s.flareIntensity * FlareSample(flareBuf, flareW, flareH, px, py, w, h);
        for (int ch = 0; ch < 3; ch += 2)
        {
            const float2 pos = TidalSamplePos(px, py, w, h, ch, s);
            float3 v = BloomBilinear(hdr, w, h, pos, expo);
            if (bloom)
                v += BloomMix(s) * SampleHalfResAt(bloomMip0, mipW, mipH, pos, w, h);
            if (flare)
                v += s.flareIntensity * SampleHalfResAt(flareBuf, flareW, flareH, pos, w, h);
            c[ch] = v[ch];
        }
    }
    else
    {
        c = XYZ(ImgLoad(hdr, px, py, w)) * expo;
        if (bloom)
            c += BloomMix(s) * BloomGlow(bloomMip0, mipW, mipH, px, py, w, h);
        if (flare)
            c += s.flareIntensity * FlareSample(flareBuf, flareW, flareH, px, py, w, h);
    }

    if (s.vignette > 0.0f)
        c *= NaturalVignette(px, py, w, h, s);
    return c;
}

PP_FN float3 CompositeTonemapPixel(PostImg hdr, int w, int h, int px, int py,
                                   PostImg bloomMip0, int mipW, int mipH,
                                   PostImg flareBuf, int flareW, int flareH,
                                   PP_IN(PostParams) s, PP_IN(SensorUpset) upset)
{
    float3 c = CompositeOpticalPixel(hdr, w, h, px, py, bloomMip0, mipW, mipH, flareBuf, flareW, flareH, s);
    if (s.stressRadiation > 0.0f)
        c += RadiationHitsPixel(px, py, w, h, s);
    c = SensorPixel(c, px, py, w, h, upset, s);
    float3 mapped = ApplyTonemap(c, s.tonemap, s.displayHeadroom);
    return GammaEncode(mapped, s.gamma);
}

#endif // POST_COMPOSITE_HLSLI
