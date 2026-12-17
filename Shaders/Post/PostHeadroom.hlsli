// Post/PostHeadroom.hlsli - the highlight roll-off to a display's headroom h = peak / paper
// white. Written in the C++/HLSL common subset; Post/PostCompat.hlsli is included first (by
// Post/PostTonemap.hlsli, Post/PostDisplayEncode.hlsli). Pure ASCII.

#ifndef POST_HEADROOM_HLSLI
#define POST_HEADROOM_HLSLI

// Clamp to the positive half-float range. pfmax (fmax on CPU) maps NaN to zero
// before the upper bound turns positive infinity into a saturated highlight.
PP_FN float3 HalfRangeLight(float3 c)
{
    return pmin(float3(pfmax(c.x, 0.0f), pfmax(c.y, 0.0f), pfmax(c.z, 0.0f)), F3(65504.0f));
}

// Exposure can take finite highlights above half range before the curve.
// Keep those values intact. Only replace invalid radiance.
PP_FN float ReinhardInput(float x)
{
    return pisfinite(x) ? pfmax(x, 0.0f) : (x > 0.0f ? 65504.0f : 0.0f);
}

// The highlight roll-off to a display's headroom h = peak / paper white (per channel):
// x / (1 + x / h), slope 1 at 0, asymptote h. h <= 1 is the SDR curve, Reinhard x / (x + 1),
// written exactly as the display pass and the full render's composite always wrote it, so
// the SDR path stays bit-identical for nonnegative finite inputs.
PP_FN float3 TonemapReinhardH(float3 x, float h)
{
    x = float3(ReinhardInput(x.x), ReinhardInput(x.y), ReinhardInput(x.z));
    if (h <= 1.0f)
        return x / (x + 1.0f);
    return x / (1.0f + x / h);
}

#endif // POST_HEADROOM_HLSLI
