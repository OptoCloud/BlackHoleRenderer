// Post/PostDisplayEncode.hlsli - the last step from a display-referred picture to the codes
// of a swapchain that is deeper than 8 bits or HDR (Composite/OutputEncode.hlsl), and the
// highlight curve to a display's peak. Written in the C++/HLSL common subset
// (Post/PostCompat.hlsli, included first; Post/PostDither.hlsli for the sRGB transfer
// function): the GPU encode pass runs this source and the CPU tests check it
// (PostProcessCore/DisplayEncode.h, Tests/TestDisplayEncode.cpp).
//
// Units:
//   - display-relative d: 1.0 = paper white (what an SDR display shows as white);
//   - nits (cd/m^2): d * paper white nits, for the HDR encodings;
//   - scRGB: linear BT.709, 1.0 = 80 nits (the Windows compositor's own space);
//   - HDR10: BT.2020 primaries, SMPTE ST 2084 (PQ), E in [0, 1] with 1 = 10000 nits.
// Pure ASCII.

#ifndef POST_DISPLAY_ENCODE_HLSLI
#define POST_DISPLAY_ENCODE_HLSLI

// SMPTE ST 2084 constants (exact rationals of the standard).
PP_CONST float kPqM1 = 2610.0f / 16384.0f;          // 0.1593017578125
PP_CONST float kPqM2 = 2523.0f / 4096.0f * 128.0f;  // 78.84375
PP_CONST float kPqC1 = 3424.0f / 4096.0f;           // 0.8359375 (= c3 - c2 + 1)
PP_CONST float kPqC2 = 2413.0f / 4096.0f * 32.0f;   // 18.8515625
PP_CONST float kPqC3 = 2392.0f / 4096.0f * 32.0f;   // 18.6875
PP_CONST float kPqPeakNits = 10000.0f;              // E = 1
PP_CONST float kScRgbWhiteNits = 80.0f;             // scRGB 1.0

// What the encode pass writes (the push constant `encoding` of Composite/OutputEncode.hlsl).
PP_CONST uint kEncodeSrgb  = 0u;   // sRGB OETF of d, clamped to [0, 1] (10-bit or fp16 SDR swapchain)
PP_CONST uint kEncodeScRgb = 1u;   // nits / 80, linear BT.709 (fp16 HDR swapchain)
PP_CONST uint kEncodeHdr10 = 2u;   // PQ of the BT.2020 nits (10-bit HDR10 swapchain)

// PQ inverse EOTF: nits (clamped to [0, 10000]) -> E in [0, 1].
PP_FN float PqEncode(float nits)
{
    const float y  = pclamp(nits / kPqPeakNits, 0.0f, 1.0f);
    const float ym = ppow(y, kPqM1);
    return ppow((kPqC1 + kPqC2 * ym) / (1.0f + kPqC3 * ym), kPqM2);
}

// PQ EOTF: E (clamped to [0, 1]) -> nits.
PP_FN float PqDecode(float e)
{
    const float ep = ppow(pclamp(e, 0.0f, 1.0f), 1.0f / kPqM2);
    return kPqPeakNits * ppow(pmaxf(ep - kPqC1, 0.0f) / (kPqC2 - kPqC3 * ep), 1.0f / kPqM1);
}

PP_FN float ScRgbFromNits(float nits) { return nits / kScRgbWhiteNits; }

// Linear BT.709 -> linear BT.2020 (ITU-R BT.2087; derived from the primaries, D65 kept:
// every row sums to 1).
PP_FN float3 Rec709ToRec2020(float3 c)
{
    return float3(pdot(float3(0.6274039f, 0.3292830f, 0.0433131f), c),
                  pdot(float3(0.0690973f, 0.9195404f, 0.0113623f), c),
                  pdot(float3(0.0163914f, 0.0880133f, 0.8955953f), c));
}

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

// One channel of the output encoding: `v` is display-relative for kEncodeSrgb and nits for
// the HDR encodings (after Rec709ToRec2020 for HDR10).
PP_FN float EncodeChannel(float v, uint encoding)
{
    if (encoding == kEncodeScRgb)
        return ScRgbFromNits(v);
    if (encoding == kEncodeHdr10)
        return PqEncode(v);
    return DitherSrgbEncode(pclamp(v, 0.0f, 1.0f));
}

// The value to store for a 10-bit UNORM code: the conversion of a float store to UNORM is
// not rounded the same way on every GPU (to nearest on some, toward zero on others), so the
// code is rounded here, round to nearest as the 8-bit hardware path does, and stored a
// quarter code above itself, which both conversions turn into exactly that code.
PP_FN float Unorm10Store(float e)
{
    return (pfloor(pclamp(e, 0.0f, 1.0f) * 1023.0f + 0.5f) + 0.25f) / 1023.0f;
}

// The scene (display-relative d) under the UI layer (linear, premultiplied alpha, as the
// sRGB UI target stores it), composed in linear light and encoded. sceneWhite and uiWhite
// are the nits of d = 1 and of UI white for the HDR encodings; the sRGB encoding ignores them
// (white is the display's own).
PP_FN float3 ComposeAndEncode(float3 scene, float4 ui, float sceneWhite, float uiWhite, uint encoding)
{
    const bool hdr = encoding != kEncodeSrgb;
    const float sw = hdr ? sceneWhite : 1.0f;
    const float uw = hdr ? uiWhite : 1.0f;
    float3 v = XYZ(ui) * uw + pmax(scene, F3(0.0f)) * (sw * (1.0f - ui.w));
    if (encoding == kEncodeHdr10)
        v = pmax(Rec709ToRec2020(v), F3(0.0f));
    return float3(EncodeChannel(v.x, encoding), EncodeChannel(v.y, encoding), EncodeChannel(v.z, encoding));
}

#endif // POST_DISPLAY_ENCODE_HLSLI
