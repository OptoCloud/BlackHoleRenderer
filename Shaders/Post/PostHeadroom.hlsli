// Post/PostHeadroom.hlsli - the highlight roll-off to a display's headroom h = peak / paper
// white. Written in the C++/HLSL common subset; Post/PostCompat.hlsli is included first (by
// Post/PostTonemap.hlsli, Post/PostDisplayEncode.hlsli). Pure ASCII.

#ifndef POST_HEADROOM_HLSLI
#define POST_HEADROOM_HLSLI

// The highlight roll-off to a display's headroom h = peak / paper white (per channel):
// x / (1 + x / h), slope 1 at 0, asymptote h. h <= 1 is the SDR curve, Reinhard x / (x + 1),
// written exactly as the display pass and the full render's composite always wrote it, so
// the SDR path stays bit-identical.
PP_FN float3 TonemapReinhardH(float3 x, float h)
{
    if (h <= 1.0f)
        return x / (x + 1.0f);
    return x / (1.0f + x / h);
}

#endif // POST_HEADROOM_HLSLI
