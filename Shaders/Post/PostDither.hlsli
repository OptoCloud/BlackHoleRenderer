// Post/PostDither.hlsli - output dithering: the last step before a picture is rounded to
// the integer codes of a display or a file. Written in the C++/HLSL common subset
// (Post/PostCompat.hlsli, included first): the GPU display pass (Composite/PreviewDisplay.hlsl)
// and the CPU 8-bit PNG writer (Assets/ImageWriter, through PostProcessCore/OutputDither.h)
// run this same source.
//
// Why: a smooth dark gradient rounded to 8 bits shows steps (banding), most visibly on
// OLED panels with deep blacks. Adding noise before the rounding trades the steps for a
// fine grain that the eye averages away.
//
// How:
//   - in the OUTPUT ENCODING space (after the sRGB or gamma encode), where the codes are
//     evenly spaced, so the amplitude is the same 1 LSB everywhere;
//   - triangular-PDF noise (the sum of two independent uniforms), peak +-strength LSB.
//     With strength 1 the rounding error is unbiased for every input (E[q] = x) and its
//     variance does not depend on the signal (no noise modulation); round to nearest,
//     never truncation;
//   - white noise from an integer hash of (x, y, channel, seed): exact integer and
//     power-of-two arithmetic, so the noise is the same bits on the CPU and the GPU, needs
//     no texture or asset, and does not show the cross-hatch of interleaved gradient noise.
//     The seed is the frame's dither seed: it changes while the picture changes and is
//     held while it does not, so a held image does not crawl.
// Pure ASCII.

#ifndef POST_DITHER_HLSLI
#define POST_DITHER_HLSLI

// 8-bit output: codes 0..255.
PP_CONST float kDitherLevels8 = 255.0f;

// lowbias32 (C. Wellons): a full-avalanche 32-bit integer hash.
PP_FN uint DitherHash(uint x)
{
    x ^= x >> 16u;
    x *= 0x7FEB352Du;
    x ^= x >> 15u;
    x *= 0x846CA68Bu;
    x ^= x >> 16u;
    return x;
}

// Triangular-PDF noise in (-1, 1), mean exactly 0, for pixel (x, y), channel c (0..3), seed.
// Two independent 23-bit uniforms are summed as integers and scaled by 2^-23: every step is
// exact in float, so the CPU and the GPU produce the same value.
PP_FN float DitherTpdf(uint x, uint y, uint c, uint seed)
{
    const uint h1 = DitherHash(x + DitherHash(y + DitherHash(seed * 4u + c)));
    const uint h2 = DitherHash(h1 ^ 0x9E3779B9u);
    const int  sum = int(h1 >> 9u) + int(h2 >> 9u) - int(0x7FFFFF);   // [-(2^23-1), 2^23-1]
    return float(sum) * (1.0f / 8388608.0f);
}

// Round an encoded value e (0..1) to one of `levels` + 1 codes, with `noise` (DitherTpdf)
// scaled by `strength` LSB added first. Returns the code as an encoded value, code / levels.
// strength 0 is plain round to nearest.
PP_FN float DitherQuantize(float e, float levels, float strength, float noise)
{
    const float q = pfloor(e * levels + strength * noise + 0.5f);
    return pclamp(q, 0.0f, levels) / levels;
}

// The sRGB transfer function (IEC 61966-2-1), linear <-> encoded, on [0, 1].
PP_FN float DitherSrgbEncode(float l)
{
    return l <= 0.0031308f ? 12.92f * l : 1.055f * ppow(l, 1.0f / 2.4f) - 0.055f;
}

PP_FN float DitherSrgbDecode(float e)
{
    return e <= 0.04045f ? e / 12.92f : ppow((e + 0.055f) / 1.055f, 2.4f);
}

// A linear value (0..1) that an sRGB target will store as an 8-bit code: encode, dither and
// round in the encoded space, decode to the linear value of exactly that code. The sRGB
// target (swapchain, VR submit image) then re-encodes it to the same code, so the
// hardware's undithered rounding has nothing left to round.
PP_FN float DitherLinearForSrgb8(float l, float strength, float noise)
{
    const float e = DitherSrgbEncode(pclamp(l, 0.0f, 1.0f));
    return DitherSrgbDecode(DitherQuantize(e, kDitherLevels8, strength, noise));
}

#endif // POST_DITHER_HLSLI
