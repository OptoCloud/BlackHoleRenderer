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

// --------------------------------------------------------------------------
// Enumerations (the values of the C++ enum classes in PostProcessSettings).
// --------------------------------------------------------------------------
PP_CONST uint kTonemapNone     = 0u;
PP_CONST uint kTonemapReinhard = 1u;
PP_CONST uint kTonemapACES     = 2u;
PP_CONST uint kTonemapAgX      = 3u;
PP_CONST uint kBloomPyramid    = 0u;
PP_CONST uint kBloomLens       = 1u;
PP_CONST uint kGhostPoints     = 0u;
PP_CONST uint kGhostImage      = 1u;
PP_CONST uint kGlitchClassic   = 0u;
PP_CONST uint kGlitchPhysical  = 1u;
PP_CONST uint kGlitchCamera    = 2u;

// --------------------------------------------------------------------------
// Lens flare constants (see the flare block in PostProcessCore.h for the energy model).
// --------------------------------------------------------------------------
PP_CONST int   kFlarePsfDim      = 512;  // square RGB diffraction PSF
PP_CONST int   kMaxFlareGhosts   = 64;   // ghost-table capacity
PP_CONST int   kMaxFlareEmitters = 48;   // auto + explicit emitters per frame
PP_CONST int   kMaxFlareLights   = 8;    // explicit point lights in settings

PP_CONST float kFlarePsfStoreScale   = 1.0e6f;
PP_CONST float kFlarePointLightArea  = 4.0e-5f;
PP_CONST float kFlareDiffractionGain = 14.0f;
PP_CONST float kFlareGhostGain       = 0.9f;
PP_CONST float kFlareStreakGain      = 0.02f;
PP_CONST float kLensBloomDiffractionGain = 1.0f;
PP_CONST float kImageGhostGain = 0.02f;

// One bright source feeding the flare. uv is screen-space [0,1]; color is the
// exposure-applied integrated FLUX of the blob; lum its luminance; radius the blob's RMS
// extent in frame-height units.
struct FlareEmitter
{
    float2 uv     PP_INIT(F2(0.0f));
    float  lum    PP_INIT(0.0f);
    float3 color  PP_INIT(F3(0.0f));
    float  radius PP_INIT(0.0f);
};

// One ghost, precomputed from the lens model (frame-independent): the aperture iris
// imaged through one reflective interface pair.
struct FlareGhost
{
    float  axial     PP_INIT(0.0f);  // axial placement factor along source->center axis
    float  radius    PP_INIT(0.0f);  // ghost radius in uv (fraction of frame height)
    float  intensity PP_INIT(0.0f);  // relative two-bounce reflectance in [0,1] (energy, NOT radiance)
    float3 tint      PP_INIT(F3(1.0f));
    float  softness  PP_INIT(0.1f);  // edge softness as a fraction of the radius (defocus)
    float  ring      PP_INIT(0.0f);  // 0 = evenly filled iris, 1 = bright rim / dim center
    float  chroma    PP_INIT(0.0f);  // lateral chromatic aberration: R/B radius scale +-chroma
};

// --------------------------------------------------------------------------
// PostParams: the settings the per-pixel math reads, flat 4-byte scalars (bools as uint),
// one per frame. Field meanings: PostProcessSettings.
// --------------------------------------------------------------------------
struct PostParams
{
    float exposureEV;
    uint  tonemap;
    float gamma;
    uint  bloomEnable;
    uint  bloomMode;
    float bloomThreshold;
    float bloomKnee;
    float bloomIntensity;
    float bloomScatter;
    uint  flareEnable;
    float flareIntensity;
    int   apertureBlades;
    float apertureRotation;
    float apertureRoundness;
    float apertureCurvature;
    uint  diffractionEnable;
    float diffractionScale;
    float diffractionStrength;
    uint  ghostsEnable;
    float ghostStrength;
    uint  ghostSource;
    float anamorphicStreak;
    float streakLength;
    uint  grainEnable;
    float grainStrength;
    float grainClump;
    float grainChroma;
    uint  grainSeed;
    uint  frameIndex;
    float lateralCA;
    float vignette;
    float vignetteFovYDeg;
    uint  sensorNoiseEnable;
    float sensorGain;
    float sensorReadNoise;
    float stressRadiation;
    float stressTidalCA;
    float stressThermal;
    float stressLink;
    uint  glitchStyle;
    uint  tidalAxisEnable;
    float tidalAxisAngle;
    uint  stressSeed;
    float stressDose;
    float stressTidalPeak;
    uint  pad0;
    uint  pad1;
    uint  pad2;
};

// --------------------------------------------------------------------------
// Image access helpers.
// --------------------------------------------------------------------------
PP_FN float4 ImgLoadClamped(PostImg img, int x, int y, int w, int h)
{
    x = x < 0 ? 0 : (x > w - 1 ? w - 1 : x);
    y = y < 0 ? 0 : (y > h - 1 ? h - 1 : y);
    return ImgLoad(img, x, y, w);
}

// --------------------------------------------------------------------------
// Tone-mapping operators (linear HDR in, linear display-referred out, before gamma).
// --------------------------------------------------------------------------
PP_FN float3 TonemapReinhard(float3 x)
{
    return x / (x + F3(1.0f));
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

// Bloom level 0: bright-pass + Karis-weighted 13-tap downsample of the HDR.
PP_FN float3 BloomBrightDownsamplePixel(PostImg src, int srcW, int srcH, int dstX, int dstY,
                                        float exposure, float threshold, float knee)
{
    float2 sc = float2(float(dstX), float(dstY)) * 2.0f + 1.0f;
    float3 A = BloomBrightPass(BloomBilinear(src, srcW, srcH, sc + float2(-1, -1), exposure), threshold, knee);
    float3 B = BloomBrightPass(BloomBilinear(src, srcW, srcH, sc + float2(+1, -1), exposure), threshold, knee);
    float3 C = BloomBrightPass(BloomBilinear(src, srcW, srcH, sc + float2(-1, +1), exposure), threshold, knee);
    float3 D = BloomBrightPass(BloomBilinear(src, srcW, srcH, sc + float2(+1, +1), exposure), threshold, knee);
    float3 E = BloomBrightPass(BloomBilinear(src, srcW, srcH, sc,                  exposure), threshold, knee);
    float wA = KarisWeight(A), wB = KarisWeight(B), wC = KarisWeight(C), wD = KarisWeight(D), wE = KarisWeight(E);
    float3 result = (A * wA + B * wB + C * wC + D * wD) * 0.125f + E * wE * 0.5f;
    float  wTotal = (wA + wB + wC + wD) * 0.125f + wE * 0.5f;
    return result / pfmax(wTotal, 1e-6f);
}

// Bloom levels 1..4: plain 13-tap box downsample (no bright-pass).
PP_FN float3 BloomDownsamplePixel(PostImg src, int srcW, int srcH, int dstX, int dstY)
{
    float2 sc = float2(float(dstX), float(dstY)) * 2.0f + 1.0f;
    float3 A = BloomBilinear(src, srcW, srcH, sc + float2(-1, -1), 1.0f);
    float3 B = BloomBilinear(src, srcW, srcH, sc + float2(+1, -1), 1.0f);
    float3 C = BloomBilinear(src, srcW, srcH, sc + float2(-1, +1), 1.0f);
    float3 D = BloomBilinear(src, srcW, srcH, sc + float2(+1, +1), 1.0f);
    float3 E = BloomBilinear(src, srcW, srcH, sc,                  1.0f);
    return (A + B + C + D) * 0.125f + E * 0.5f;
}

// Bloom upsample: 3x3 tent of the coarser level, accumulated into the finer level's
// existing value. Returns the new finer-level texel.
PP_FN float3 BloomUpsamplePixel(PostImg coarse, int coarseW, int coarseH, float3 fineExisting,
                                int fineW, int fineH, int fineX, int fineY, float scatter)
{
    float2 coarsePos = (float2(float(fineX), float(fineY)) + 0.5f) * float2(float(coarseW), float(coarseH))
                     / float2(float(fineW), float(fineH)) - 0.5f;
    float3 s = F3(0.0f);
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
        {
            float wgt = (dx == 0 ? 2.0f : 1.0f) * (dy == 0 ? 2.0f : 1.0f);
            s += BloomBilinear(coarse, coarseW, coarseH, coarsePos + float2(float(dx), float(dy)), 1.0f) * wgt;
        }
    s /= 16.0f;
    return fineExisting + s * scatter;
}

// Bilinear sample of a half-res layer (bloom mip0 / flare buffer) at a full-frame pixel.
PP_FN float3 BloomGlow(PostImg bloomMip0, int mipW, int mipH, int px, int py, int fullW, int fullH)
{
    float2 bc = (float2(float(px), float(py)) + 0.5f) * float2(float(mipW), float(mipH))
              / float2(float(fullW), float(fullH)) - 0.5f;
    return BloomBilinear(bloomMip0, mipW, mipH, bc, 1.0f);
}

// --------------------------------------------------------------------------
// Lens flare per-pixel evaluation (host-precomputed PSF + ghost table, per-frame emitters).
// --------------------------------------------------------------------------

// Normalized iris radial coordinate: 0 at the center, 1 on the iris edge, >1 outside.
PP_FN float ApertureCoord(float2 p, float radius, int blades, float rot, float roundness, float curvature)
{
    if (radius <= 1e-6f) return 1e9f;
    float r    = plength(p);
    float edge = radius;
    if (blades >= 3)
    {
        const float seg  = 6.28318530718f / float(blades);
        const float half_ = pcos(0.5f * seg);                // apothem / circumradius
        float       ang  = patan2(p.y, p.x) - rot;
        float       a    = ang - seg * pfloor(ang / seg + 0.5f); // [-seg/2, seg/2]
        float       ca   = pcos(a);
        float       polyR = (ca > 1e-4f) ? (half_ / ca) * radius : radius;
        polyR += pclamp(curvature, 0.0f, 1.0f) * (radius - polyR);   // bulge blades
        edge   = plerp(polyR, radius, pclamp(roundness, 0.0f, 1.0f));
    }
    return r / edge;
}

PP_FN float ApertureMask(float2 p, float radius, int blades, float rot, float roundness, float curvature)
{
    float q = ApertureCoord(p, radius, blades, rot, roundness, curvature);
    return pclamp((1.0f - q) / 0.06f, 0.0f, 1.0f);
}

// Radial brightness profile of one ghost at iris coordinate q.
PP_FN float GhostProfile(float q, float softness, float ring)
{
    if (q >= 1.0f) return 0.0f;
    float soft = pclamp(softness, 0.02f, 0.95f);
    float t    = pclamp((1.0f - q) / soft, 0.0f, 1.0f);
    float edge = t * t * (3.0f - 2.0f * t);
    float rim  = pexp(-(q - 0.90f) * (q - 0.90f) * 160.0f);
    float fill = plerp(1.0f, 0.30f + 0.55f * q * q + 1.6f * rim, pclamp(ring, 0.0f, 1.0f));
    return edge * fill;
}

PP_FN bool LensBloomActive(PP_IN(PostParams) s)
{
    return s.bloomEnable != 0u && s.bloomMode == kBloomLens;
}

PP_FN float BloomMix(PP_IN(PostParams) s)
{
    return LensBloomActive(s) ? 1.0f : s.bloomIntensity;
}

// Bilinear sample of the square RGB diffraction PSF; black outside [0,1].
PP_FN float3 SamplePsf(PostImg psf, int dim, float2 uv)
{
    if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f)
        return F3(0.0f);
    return BloomBilinear(psf, dim, dim, uv * float(dim) - 0.5f, 1.0f);
}

// One flare-buffer texel: diffraction starburst, anamorphic streak and point ghosts summed
// over the emitters.
PP_FN float3 FlareRenderPixel(float2 uv, float aspect, PostImg psf, int psfDim, uint hasPsf,
                              PP_BUF(FlareEmitter) emitters, int numEmitters,
                              PP_BUF(FlareGhost) ghosts, int numGhosts, PP_IN(PostParams) s)
{
    const float2 center = F2(0.5f);
    float3 result = F3(0.0f);

    float psfToRadiance = 0.0f;
    if (s.diffractionEnable != 0u && hasPsf != 0u && s.diffractionScale > 1e-4f && !LensBloomActive(s))
    {
        float texel   = 2.0f * s.diffractionScale / float(psfDim);
        psfToRadiance = kFlareDiffractionGain * s.diffractionStrength
                      / (kFlarePsfStoreScale * texel * texel);
    }

    for (int e = 0; e < numEmitters; ++e)
    {
        const FlareEmitter em = emitters[e];

        float2 d = uv - em.uv;
        d.x *= aspect;

        if (psfToRadiance > 0.0f)
        {
            float2 puv = d / (2.0f * s.diffractionScale) + center;
            result += em.color * SamplePsf(psf, psfDim, puv) * psfToRadiance;
        }

        if (s.anamorphicStreak > 0.0f)
        {
            const float w    = 0.0035f + em.radius * 0.5f;
            const float len  = s.streakLength > 1e-3f ? s.streakLength : 1e-3f;
            float       ax   = d.x / len;
            float       ay   = d.y / w;
            float       fall = 1.0f / (1.0f + 24.0f * ax * ax);
            float       lineW = pexp(-ay * ay);
            float       k    = s.anamorphicStreak * kFlareStreakGain / (w * len);
            result += em.color * float3(0.30f, 0.55f, 1.0f) * (k * fall * lineW);
        }

        if (s.ghostsEnable != 0u && s.ghostSource == kGhostPoints)
        {
            float2 axis = center - em.uv;
            axis.x *= aspect;
            float off  = plength(axis);
            float tv   = pclamp((1.7f - off) / 1.3f, 0.0f, 1.0f);
            float vign = tv * tv * (3.0f - 2.0f * tv);
            if (vign <= 0.0f) continue;

            for (int g = 0; g < numGhosts; ++g)
            {
                const FlareGhost gh = ghosts[g];
                float  rEff = psqrt(gh.radius * gh.radius + em.radius * em.radius);
                float2 p    = d - axis * gh.axial;
                float  rMax = rEff * (1.0f + gh.chroma) * 1.02f;
                if (pdot(p, p) > rMax * rMax) continue;

                float q    = ApertureCoord(p, rEff, s.apertureBlades, s.apertureRotation,
                                           s.apertureRoundness, s.apertureCurvature);
                float soft = pclamp(gh.softness + em.radius / rEff, 0.0f, 0.95f);
                float3 prof = float3(GhostProfile(q / (1.0f + gh.chroma), soft, gh.ring),
                                     GhostProfile(q,                       soft, gh.ring),
                                     GhostProfile(q / (1.0f - gh.chroma), soft, gh.ring));
                float k = gh.intensity * s.ghostStrength * kFlareGhostGain * vign
                        / (3.14159265f * rEff * rEff);
                result += em.color * gh.tint * prof * k;
            }
        }
    }
    return result;
}

// Bilinear sample of the half-res flare buffer at a full-frame pixel.
PP_FN float3 FlareSample(PostImg flareBuf, int fw, int fh, int px, int py, int fullW, int fullH)
{
    float2 fc = (float2(float(px), float(py)) + 0.5f) * float2(float(fw), float(fh))
              / float2(float(fullW), float(fullH)) - 0.5f;
    return BloomBilinear(flareBuf, fw, fh, fc, 1.0f);
}

// --------------------------------------------------------------------------
// Camera stress & failure: hashes and per-pixel effects (block comment in PostProcessCore.h).
// --------------------------------------------------------------------------
PP_FN uint StressHash(uint x)
{
    // lowbias32 (Chris Wellons): good avalanche, cheap.
    x ^= x >> 16; x *= 0x7FEB352Du;
    x ^= x >> 15; x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

PP_FN uint StressHash(uint a, uint b, uint c, uint d)
{
    uint h = StressHash(a + 0x9E3779B9u);
    h = StressHash(h ^ (b + 0x85EBCA6Bu));
    h = StressHash(h ^ (c + 0xC2B2AE35u));
    h = StressHash(h ^ (d + 0x27D4EB2Fu));
    return h;
}

PP_FN float StressU01(uint h)
{
    return float(h >> 8) * (1.0f / 16777216.0f);   // [0,1)
}

PP_FN uint StressFrameSeed(PP_IN(PostParams) s)
{
    return StressHash(s.stressSeed * 0x9E3779B1u + 0x5BD1E995u, s.frameIndex, 0xA5A5u, 0x3C6Fu);
}

// Fixed "sensor" seed for permanent defects.
PP_CONST uint kStressSensorSeed = 0x51A7E5EDu;

// --- a) Tidal chromatic aberration ----------------------------------------
PP_CONST float kTidalCAScale = 0.016f;   // fractional channel stretch at strength 1

// Source position (texel-index coordinates) that output pixel (px,py) samples for channel
// ch (0=R, 1=G, 2=B). G is the reference.
PP_FN float2 TidalSamplePos(int px, int py, int w, int h, int ch, PP_IN(PostParams) s)
{
    const float2 p = float2(float(px), float(py));
    if (ch == 1) return p;
    const float2 c = float2(0.5f * float(w - 1), 0.5f * float(h - 1));
    float2       d = p - c;
    const float  sgn = (ch == 0 ? 1.0f : -1.0f);
    if (s.lateralCA != 0.0f)
    {
        const float rc = pfmax(plength(c), 1.0f);
        d /= 1.0f + sgn * 0.5f * s.lateralCA * (float(h) / 1080.0f) / rc;
    }
    const float k = kTidalCAScale * s.stressTidalCA * sgn;
    if (s.tidalAxisEnable == 0u)
        return c + d / (1.0f + k);
    const float2 u = float2(pcos(s.tidalAxisAngle), -psin(s.tidalAxisAngle));
    const float2 v = float2(-u.y, u.x);
    const float  a = pdot(d, u) / (1.0f + k);
    const float  b = pdot(d, v) / (1.0f - 0.5f * k);
    return c + u * a + v * b;
}

// Bilinear sample of a half-res layer at a fractional full-frame texel position.
PP_FN float3 SampleHalfResAt(PostImg buf, int bw, int bh, float2 fullPos, int fullW, int fullH)
{
    float2 bc = (fullPos + 0.5f) * float2(float(bw), float(bh)) / float2(float(fullW), float(fullH)) - 0.5f;
    return BloomBilinear(buf, bw, bh, bc, 1.0f);
}

// --- b) Radiation hits ------------------------------------------------------
PP_CONST int   kHitCandidatesPerCell = 8;
PP_CONST float kHitCellPx720         = 64.0f;
PP_CONST float kHitsPerFrameHeight2  = 150.0f;

PP_FN float StressSegDist2(float2 p, float2 a, float2 ab, PP_INOUT(float) t)
{
    float len2 = pdot(ab, ab);
    t = (len2 > 1e-8f) ? pclamp(pdot(p - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
    float2 q = p - (a + ab * t);
    return pdot(q, q);
}

// Added sensor energy at pixel (px,py), in post-exposure linear units.
PP_FN float3 RadiationHitsPixel(int px, int py, int w, int h, PP_IN(PostParams) s)
{
    float3 sum = F3(0.0f);
    if (!(s.stressRadiation > 0.0f) || w <= 0 || h <= 0) return sum;

    const float scale = float(h) / 720.0f;
    const float cell  = pfmax(16.0f, kHitCellPx720 * scale);
    const float cellH = cell / float(h);
    const float lam   = s.stressRadiation * s.stressRadiation * kHitsPerFrameHeight2 * cellH * cellH;
    const float prob  = pclamp(lam / float(kHitCandidatesPerCell), 0.0f, 1.0f);
    const uint  fs    = StressFrameSeed(s);
    const float2 p    = float2(float(px) + 0.5f, float(py) + 0.5f);
    const int   cx    = int(pfloor(p.x / cell));
    const int   cy    = int(pfloor(p.y / cell));

    for (int oy = -1; oy <= 1; ++oy)
        for (int ox = -1; ox <= 1; ++ox)
        {
            const int gx = cx + ox, gy = cy + oy;
            for (int k = 0; k < kHitCandidatesPerCell; ++k)
            {
                uint hh = StressHash(uint(gx), uint(gy), uint(k), fs);
                if (StressU01(hh) >= prob) continue;
                hh = StressHash(hh); const float r1 = StressU01(hh);
                hh = StressHash(hh); const float r2 = StressU01(hh);
                const float2 a  = float2((float(gx) + r1) * cell, (float(gy) + r2) * cell);
                const float2 da = p - a;
                if (pfabs(da.x) > cell || pfabs(da.y) > cell) continue;

                hh = StressHash(hh); const float kind = StressU01(hh);
                hh = StressHash(hh); const float re   = StressU01(hh);
                hh = StressHash(hh); const float rt   = StressU01(hh);
                hh = StressHash(hh); const float rc   = StressU01(hh);
                float E = 0.9f + 12.0f * re * re * re * re;
                float3 tint = F3(1.0f);
                if (rt < 0.20f)
                {
                    int c = int(rc * 3.0f);
                    tint = float3(c == 0 ? 1.0f : 0.35f, c == 1 ? 1.0f : 0.35f, c == 2 ? 1.0f : 0.35f) * 1.2f;
                }

                float wgt = 0.0f;
                if (kind < 0.62f)
                {   // single hot pixel
                    const float d2 = pdot(da, da);
                    wgt = pexp(-d2 * 2.2f);
                }
                else if (kind < 0.96f)
                {   // track
                    hh = StressHash(hh); const float rl = StressU01(hh);
                    hh = StressHash(hh); const float ra = StressU01(hh);
                    const float  L   = (2.0f + 40.0f * rl * rl * rl) * scale;
                    const float  ang = ra * 6.28318530718f;
                    const float2 ab  = float2(pcos(ang), psin(ang)) * L;
                    float t = 0.0f;
                    const float d2 = StressSegDist2(p, a, ab, t);
                    if (d2 > 9.0f) continue;
                    const float sig2 = 0.30f;
                    wgt = pexp(-d2 / (2.0f * sig2)) * (0.45f + 0.55f * t * t);
                    const float lump = StressU01(StressHash(hh ^ uint(t * L)));
                    wgt *= 0.7f + 0.6f * lump;
                    E *= 0.45f;
                }
                else
                {   // hot spot with a charge-spill halo
                    hh = StressHash(hh); const float rs = StressU01(hh);
                    const float halo = (1.2f + 2.0f * rs) * scale;
                    const float d2   = pdot(da, da);
                    wgt = pexp(-d2 * 1.5f) + 0.05f * pexp(-d2 / (2.0f * halo * halo));
                }
                sum += tint * (E * wgt);
            }
        }
    return sum;
}

// --- c) Thermal / power failure, Classic style (display space, readout) -------
PP_FN float StressValueNoise1D(float x, uint seed)
{
    const float fx = pfloor(x);
    float t = x - fx;
    t = t * t * (3.0f - 2.0f * t);
    const int i = int(fx);
    const float a = StressU01(StressHash(uint(i),     seed, 7u, 11u));
    const float b = StressU01(StressHash(uint(i + 1), seed, 7u, 11u));
    return a + (b - a) * t;
}

// Line-event lookup shared by rows and columns. Returns the event hash (non-zero)
// covering `lineIdx`, or 0.
PP_FN uint StressLineEvent(int lineIdx, float rate, int maxLen, uint fs, uint axis)
{
    for (int j = 0; j < maxLen; ++j)
    {
        const int start = lineIdx - j;
        uint hh = StressHash(uint(start), fs, axis, 0x1111u);
        if (StressU01(hh) >= rate) continue;
        hh = StressHash(hh);
        const int len = 1 + int(StressU01(hh) * float(maxLen));
        if (j < len) return hh | 1u;
    }
    return 0u;
}

// One display-space pixel through the failing readout (Classic). Clamped.
PP_FN float3 ClassicSensorFailurePixel(float3 ldrIn, int px, int py, int w, int h, PP_IN(PostParams) s)
{
    const float t = s.stressThermal;
    if (!(t > 0.0f) || w <= 0 || h <= 0) return ldrIn;

    float3 c = ldrIn;
    const uint  fs    = StressFrameSeed(s) ^ 0xC0FFEEu;
    const float scale = float(h) / 720.0f;
    const float tt    = pfmin(t, 2.0f);

    {
        const float flick = 1.0f + 0.10f * tt * (StressU01(StressHash(fs, 1u, 2u, 3u)) - 0.5f) * 2.0f;
        const float band  = (StressValueNoise1D(float(py) / (14.0f * scale), fs) - 0.5f) * 2.0f;
        const float jit   = (StressU01(StressHash(uint(py), fs, 5u, 9u)) - 0.5f) * 2.0f;
        const float barY  = StressU01(StressHash(fs, 4u, 4u, 4u)) * float(h);
        const float barW  = (0.04f + 0.10f * StressU01(StressHash(fs, 6u, 6u, 6u))) * float(h);
        const float barS  = (StressU01(StressHash(fs, 8u, 8u, 8u)) < 0.5f ? -1.0f : 1.0f);
        const float bd    = (float(py) - barY) / barW;
        const float bar   = barS * pexp(-bd * bd) * 0.18f * tt;
        const float gain  = flick * (1.0f + 0.07f * tt * band + 0.035f * tt * jit + bar);
        c *= pfmax(gain, 0.0f);
        const float col = (StressU01(StressHash(uint(py), kStressSensorSeed, 3u, 3u)) - 0.5f);
        c += F3(0.006f * tt * col);
    }

    {
        const uint  hp = StressHash(uint(px), uint(py), kStressSensorSeed, 1u);
        const float u  = StressU01(hp);
        if (u < 2.0e-4f * t)      c = F3(0.0f);
        else if (u < 3.5e-4f * t)
        {
            const int ch = int(StressU01(StressHash(hp)) * 4.0f);
            c = (ch == 3) ? F3(1.0f) : float3(ch == 0 ? 1.0f : 0.0f, ch == 1 ? 1.0f : 0.0f, ch == 2 ? 1.0f : 0.0f);
        }
        else if (u < 8.0e-4f * t) c += F3(0.25f + 0.5f * StressU01(StressHash(hp ^ 0x77u)));
    }

    {
        const uint re = StressLineEvent(py, 0.012f * tt * tt, 4, fs, 0xA0u);
        if (re != 0u)
        {
            const float k = StressU01(StressHash(re, 1u, 0u, 0u));
            if (k < 0.55f)      c = F3(0.0f);
            else if (k < 0.85f) c = F3(StressU01(StressHash(re, 2u, 0u, 0u)) * 0.6f + 0.1f);
            else                c = float3(0.95f, 0.92f, 1.0f);
        }
        const uint ce = StressLineEvent(py, 0.004f * tt * tt, 2, fs, 0xB0u);
        if (ce != 0u)
        {
            const float x0 = (StressU01(StressHash(ce, 3u, 0u, 0u)) < 0.5f)
                           ? 0.0f : StressU01(StressHash(ce, 4u, 0u, 0u)) * float(w);
            if (float(px) >= x0)
            {
                const float k = StressU01(StressHash(ce, 1u, 0u, 0u));
                if (k < 0.5f)      c = F3(0.0f);
                else if (k < 0.8f) c = F3(StressU01(StressHash(ce, 2u, 0u, 0u)) * 0.6f + 0.1f);
                else               c = F3(1.0f);
            }
        }
    }

    for (int b = 0; b < 3; ++b)
    {
        uint hb = StressHash(fs, uint(b), 0xD0u, 0u);
        if (StressU01(hb) >= 0.45f * tt * psqrt(tt)) continue;
        hb = StressHash(hb); const float rx = StressU01(hb);
        hb = StressHash(hb); const float ry = StressU01(hb);
        hb = StressHash(hb); const float rw = StressU01(hb);
        hb = StressHash(hb); const float rh = StressU01(hb);
        hb = StressHash(hb); const float rk = StressU01(hb);
        const float bw = (0.06f + 0.40f * rw * rw) * float(w);
        const float bh = (0.015f + 0.16f * rh * rh) * float(h);
        const float x0 = rx * (float(w) - bw * 0.5f);
        const float y0 = ry * (float(h) - bh * 0.5f);
        const float fx = float(px), fy = float(py);
        if (fx < x0 || fx >= x0 + bw || fy < y0 || fy >= y0 + bh) continue;
        if (rk < 0.55f) c = F3(0.0f);
        else if (rk < 0.75f) c = F3(0.15f + 0.3f * StressU01(StressHash(hb, 1u, 1u, 1u)));
        else
        {
            const uint hg = StressHash(uint(px / 8), uint(py / 2), hb, 2u);
            c = float3(StressU01(hg), StressU01(StressHash(hg)), StressU01(StressHash(hg ^ 0x55u)));
            c *= c;
        }
    }

    return pclamp(c, 0.0f, 1.0f);
}

// --- d) Physical style, sensor side (HDR, in the composite) -------------------
PP_CONST float kSensorFullWell       = 20000.0f;
PP_CONST float kDarkFloorAtFull      = 0.0025f;
PP_CONST float kDarkDoublingsAtFull  = 6.0f;
PP_CONST float kAdcFullScale         = 4.0f;
PP_CONST float kUpsetsPerFrameAtFull = 0.03f;
PP_CONST int   kUpsetMaxHold         = 60;

// Standard normal from a hash (Box-Muller).
PP_FN float StressGauss(uint h)
{
    const float u1 = (float(h >> 8) + 1.0f) * (1.0f / 16777217.0f);   // (0,1]
    const float u2 = StressU01(StressHash(h ^ 0x68E31DA4u));
    return psqrt(-2.0f * plog(u1)) * pcos(6.28318530718f * u2);
}

PP_FN float DarkFloor(float t)
{
    const float full = pexp2(kDarkDoublingsAtFull) - 1.0f;
    return kDarkFloorAtFull * (pexp2(kDarkDoublingsAtFull * pfmin(t, 2.0f)) - 1.0f) / full;
}

PP_FN bool PhysicalGlitch(PP_IN(PostParams) s)
{
    return s.glitchStyle == kGlitchPhysical;
}

// The register state of the camera this frame (one per frame, built on the host).
struct SensorUpset
{
    float gain     PP_INIT(1.0f);   // gain register step
    float offset   PP_INIT(0.0f);   // black-level register step (exposed units)
    uint  adcClear PP_INIT(0u);     // ADC bits stuck low
    uint  adcSet   PP_INIT(0u);     // ADC bits stuck high
    uint  reset    PP_INIT(0u);     // the camera resets this frame: black
};

// The sensor's response at (px,py): exposed linear signal in and out.
PP_FN float3 SensorPixel(float3 c, int px, int py, int w, int h, PP_IN(SensorUpset) up, PP_IN(PostParams) s)
{
    const bool  phys    = PhysicalGlitch(s);
    const float t       = phys ? pfmin(s.stressThermal, 2.0f) : 0.0f;
    const bool  thermal = t > 0.0f;
    const bool  upset   = up.reset != 0u || up.gain != 1.0f || up.offset != 0.0f || (up.adcClear | up.adcSet) != 0u;
    if (!thermal && s.sensorNoiseEnable == 0u && !upset) return c;
    if (up.reset != 0u) return F3(0.0f);

    const uint ux = uint(px), uy = uint(py);
    const uint fs = StressFrameSeed(s);
    float dark = 0.0f;
    if (thermal)
    {
        const uint  hp = StressHash(ux, uy, kStressSensorSeed, 1u);
        const float u  = StressU01(hp);
        if (u < 2.0e-4f * t) return F3(0.0f);
        float rate = pexp(0.35f * StressGauss(StressHash(hp, 2u, 0u, 0u)));
        if (u > 0.9985f)
        {
            const float r2 = StressU01(StressHash(hp, 3u, 0u, 0u));
            rate = 10.0f * ppow(100.0f, r2 * r2);
        }
        dark = DarkFloor(t) * rate;
        c += F3(dark);
        if (u > 0.995f && u <= 0.9985f)
        {
            const float amp = (0.003f + 0.012f * StressU01(StressHash(hp, 4u, 0u, 0u))) * t;
            const float st  = StressU01(StressHash(ux, uy, fs, 0x7E1u));
            c += F3(amp * (st < 0.6f ? 0.0f : (st < 0.9f ? 1.0f : 2.0f)));
        }
    }

    c *= up.gain;

    if (thermal)
    {
        const float scale = float(h) / 720.0f;
        const float rowN  = 0.0010f * t * StressGauss(StressHash(uy, fs, 0x20Eu, 0u));
        const uint  cam   = StressHash(s.stressSeed, 0xBEA7u, 0u, 0u);
        const float per   = (40.0f + 80.0f * StressU01(cam)) * scale;
        const float drift = 0.03f + 0.10f * StressU01(StressHash(cam));
        const float ph    = float(py) / per + drift * float(s.frameIndex)
                          + StressU01(StressHash(cam ^ 0x51u));
        c += F3(rowN + 0.0015f * t * psin(6.28318530718f * ph));
    }
    c += F3(up.offset);

    if (s.sensorNoiseEnable != 0u || thermal)
    {
        const float ne = kSensorFullWell / pfmax(s.sensorNoiseEnable != 0u ? s.sensorGain : 1.0f, 0.01f);
        const float rd = s.sensorNoiseEnable != 0u ? s.sensorReadNoise : 0.0f;
        for (int ch = 0; ch < 3; ++ch)
        {
            const float sig = s.sensorNoiseEnable != 0u ? pfmax(c[ch], 0.0f) : dark;
            const float sd  = psqrt(sig * ne + rd * rd) / ne;
            c[ch] += sd * StressGauss(StressHash(ux, uy, fs ^ 0x5E75u, uint(ch)));
        }
    }

    if ((up.adcClear | up.adcSet) != 0u)
        for (int ch = 0; ch < 3; ++ch)
        {
            uint dn = uint(pclamp(c[ch] / kAdcFullScale, 0.0f, 1.0f) * 4095.0f + 0.5f);
            dn = (dn & ~up.adcClear) | up.adcSet;
            c[ch] = float(dn) * (kAdcFullScale / 4095.0f);
        }
    return pmax(c, F3(0.0f));
}

// Natural vignetting: illuminance falls as cos^4 of the field angle.
PP_FN float NaturalVignette(int px, int py, int w, int h, PP_IN(PostParams) s)
{
    if (!(s.vignette > 0.0f)) return 1.0f;
    const float half_ = ptan(0.5f * pradians(pclamp(s.vignetteFovYDeg, 1.0f, 170.0f)));
    const float f    = 0.5f * float(h) / half_;
    const float dx   = float(px) + 0.5f - 0.5f * float(w);
    const float dy   = float(py) + 0.5f - 0.5f * float(h);
    const float c2   = 1.0f / (1.0f + (dx * dx + dy * dy) / (f * f));
    return 1.0f + s.vignette * (c2 * c2 - 1.0f);
}

// --- e) Physical style, link side (display image, at the very end) ------------
PP_CONST int kLinkMaxDrops  = 6;
PP_CONST int kLinkMaxSlices = 8;
PP_CONST int kCodecGop      = 30;
PP_CONST int kCodecMaxAge   = 15;

PP_FN float LinkStrength(PP_IN(PostParams) s)
{
    return s.stressLink < 0.0f ? s.stressThermal : s.stressLink;
}

struct LinkSlice
{
    int  m0   PP_INIT(0);
    int  n    PP_INIT(0);
    int  mode PP_INIT(0);
    int  age  PP_INIT(0);
    int  mvx  PP_INIT(0);
    int  mvy  PP_INIT(0);
    uint seed PP_INIT(0u);
};

struct LinkFrame
{
    uint      active PP_INIT(0u);
    int       nDrops PP_INIT(0);
    int       dropY[kLinkMaxDrops] PP_INIT({});
    int       dropN[kLinkMaxDrops] PP_INIT({});
    int       dropMode[kLinkMaxDrops] PP_INIT({});
    int       rollV PP_INIT(0);
    int       rollBar PP_INIT(0);
    int       shearY PP_INIT(-1);
    int       shearX PP_INIT(0);
    int       shearK PP_INIT(0);
    int       slipY PP_INIT(-1);
    int       slipX PP_INIT(0);
    int       slipRows PP_INIT(0);
    float     flipRate PP_INIT(0.0f);
    uint      flipSeed PP_INIT(0u);
    int       gmx PP_INIT(0);
    int       gmy PP_INIT(0);
    int       nSlices PP_INIT(0);
    LinkSlice slice[kLinkMaxSlices];
    int       jpegRow PP_INIT(-1);
    int       jpegBx0 PP_INIT(0);
    int       jpegShift PP_INIT(0);
    float     jdY PP_INIT(0.0f);
    float     jdCb PP_INIT(0.0f);
    float     jdCr PP_INIT(0.0f);
    uint      jpegSeed PP_INIT(0u);
};

PP_FN float LinkU(uint seed, uint a, uint b)
{
    return StressU01(StressHash(seed, a, b, 0x11Bu));
}

PP_FN float3 LinkLoad(PostImg src, int x, int y, int w, int h)
{
    return XYZ(ImgLoadClamped(src, x, y, w, h));
}

// The image the ISP received at output position (x,y).
PP_FN float3 TransportPixel(PostImg src, int x, int y, int w, int h, PP_IN(LinkFrame) f)
{
    x = x < 0 ? 0 : (x >= w ? w - 1 : x);
    y = y < 0 ? 0 : (y >= h ? h - 1 : y);
    int sx = x, sy = y;
    if (f.rollV > 0)
    {
        const int period = h + f.rollBar;
        int ry = (sy - f.rollV) % period;
        if (ry < 0) ry += period;
        if (ry >= h) return F3(0.0f);
        sy = ry;
    }
    const int rowMeant = sy;
    for (int k = 0; k < f.nDrops; ++k)
    {
        if (sy < f.dropY[k]) break;
        if (f.dropMode[k] == 0) { sy += f.dropN[k]; continue; }
        if (sy < f.dropY[k] + f.dropN[k])
        {
            if (f.dropMode[k] == 2 || f.dropY[k] == 0) return F3(0.0f);
            sy = f.dropY[k] - 1;
            break;
        }
    }
    if (sy >= h)
        return LinkLoad(src, x, rowMeant, w, h);

    int o = 0;
    if (f.shearK != 0 && (sy > f.shearY || (sy == f.shearY && sx >= f.shearX)))
    {
        o = f.shearK * (sy - f.shearY + 1);
        const int lin = sy * w + sx + o;
        if (lin < 0 || lin >= w * h)
            return LinkLoad(src, x, rowMeant, w, h);
        sx = lin % w;
        sy = lin / w;
    }
    float3 c = LinkLoad(src, sx, sy, w, h);

    bool slip = (o & 1) != 0;
    if (f.slipY >= 0 && y >= f.slipY && y < f.slipY + f.slipRows && (y > f.slipY || x >= f.slipX))
        slip = !slip;
    if (slip)
        c = float3(c.y, 0.5f * (c.x + c.z), c.y);

    if (f.flipRate > 0.0f)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
            {
                const int qx = x + dx, qy = y + dy;
                const uint hq = StressHash(uint(qx), uint(qy), f.flipSeed, 0xB17u);
                if (StressU01(hq) >= f.flipRate) continue;
                const int site = (qx & 1) + 2 * (qy & 1);
                const float3 tint = site == 0 ? float3(1.0f, 0.0f, 0.0f) : (site == 3 ? float3(0.0f, 0.0f, 1.0f) : float3(0.0f, 1.0f, 0.0f));
                const float wgt = (dx == 0 && dy == 0) ? 1.0f : ((dx == 0 || dy == 0) ? 0.5f : 0.25f);
                c += tint * ((0.5f + 0.5f * StressU01(StressHash(hq))) * wgt);
            }
    return c;
}

PP_FN float3 RgbToYcc(float3 c)
{
    const float y = 0.299f * c.x + 0.587f * c.y + 0.114f * c.z;
    return float3(y, 0.564f * (c.z - y), 0.713f * (c.x - y));
}

PP_FN float3 YccToRgb(float3 q)
{
    return float3(q.x + 1.403f * q.z, q.x - 0.344f * q.y - 0.714f * q.z, q.x + 1.773f * q.y);
}

// One output pixel through the failing link and codec, display-referred, clamped.
PP_FN float3 LinkFailurePixel(PostImg src, int px, int py, int w, int h, PP_IN(LinkFrame) f)
{
    if (f.active == 0u) return LinkLoad(src, px, py, w, h);
    const float kPi_ = 3.14159265358979f;

    const int mbW = (w + 15) / 16;
    const int mb  = (py / 16) * mbW + px / 16;
    for (int k = 0; k < f.nSlices; ++k)
    {
        const LinkSlice sl = f.slice[k];
        if (mb < sl.m0 || mb >= sl.m0 + sl.n) continue;
        const uint hm = StressHash(sl.seed, uint(mb), 0x3Du, 0u);
        const int mx = sl.mvx * (1 + sl.age) + int((StressU01(hm) - 0.5f) * 24.0f);
        const int my = sl.mvy * (1 + sl.age) + int((StressU01(StressHash(hm)) - 0.5f) * 12.0f);
        const float3 smear = TransportPixel(src, px - mx, py - my, w, h, f);
        float3 fill;
        if      (sl.mode == 0) fill = F3(0.5f);
        else if (sl.mode == 1) fill = float3(0.0f, 0.53f, 0.0f);
        else if (sl.mode == 2) fill = TransportPixel(src, px - f.gmx, py - f.gmy, w, h, f);
        else                   fill = smear;
        if (sl.age > 0)
            fill = plerp(fill, smear, pfmin(float(sl.age) / 6.0f, 1.0f));
        return pclamp(fill, 0.0f, 1.0f);
    }

    if (f.jpegRow >= 0 && py / 16 == f.jpegRow && px / 8 >= f.jpegBx0)
    {
        const int bx = px / 8 - f.jpegBx0 + 1;
        int sx = (px + f.jpegShift * 8) % w;
        if (sx < 0) sx += w;
        float3 q = RgbToYcc(TransportPixel(src, sx, py, w, h, f));
        q += float3(f.jdY, f.jdCb, f.jdCr) * float(bx);
        const uint  hb = StressHash(uint(px / 8), uint(py / 8), f.jpegSeed, 0xACu);
        const int   u  = int(StressU01(hb) * 8.0f);
        const int   v  = int(StressU01(StressHash(hb)) * 8.0f);
        const float a  = (0.04f + 0.20f * StressU01(StressHash(hb ^ 0x9u))) * ((StressHash(hb ^ 0x7u) & 1u) != 0u ? 1.0f : -1.0f);
        const float lx = float(px % 8) + 0.5f, ly = float(py % 8) + 0.5f;
        q.x += a * pcos(kPi_ * float(u) * lx / 8.0f) * pcos(kPi_ * float(v) * ly / 8.0f);
        const uint  hc = StressHash(uint(px / 16), uint(py / 16), f.jpegSeed, 0xCCu);
        const int   uc = int(StressU01(hc) * 8.0f);
        const int   vc = int(StressU01(StressHash(hc)) * 8.0f);
        const float ac = 0.08f * (StressU01(StressHash(hc ^ 0x3u)) - 0.5f);
        const float cx = (float(px % 16) + 0.5f) * 0.5f, cy = (float(py % 16) + 0.5f) * 0.5f;
        const float bc = pcos(kPi_ * float(uc) * cx / 8.0f) * pcos(kPi_ * float(vc) * cy / 8.0f);
        q.y += ac * bc;
        q.z -= ac * bc;
        return pclamp(YccToRgb(q), 0.0f, 1.0f);
    }
    return pclamp(TransportPixel(src, px, py, w, h, f), 0.0f, 1.0f);
}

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
    float3 mapped = ApplyTonemap(c, s.tonemap);
    return GammaEncode(mapped, s.gamma);
}

// --------------------------------------------------------------------------
// Camera style (GlitchStyle::Camera). Block comment in PostProcessCore.h.
// --------------------------------------------------------------------------
PP_CONST int   kCamMaxFrags    = 16;
PP_CONST int   kCamMaxBlocks   = 12;
PP_CONST int   kCamWatchdog    = 48;
PP_CONST float kCamDefocus     = 0.0055f;
PP_CONST float kCamAstig       = 0.0130f;
PP_CONST float kCamWellCool    = 64.0f;
PP_CONST float kCamWellStops   = 5.0f;
PP_CONST float kCamDarkAtFull  = 0.004f;

PP_FN bool CameraGlitch(PP_IN(PostParams) s)
{
    return s.glitchStyle == kGlitchCamera;
}

PP_FN bool CameraStressActive(PP_IN(PostParams) s)
{
    return CameraGlitch(s) && (s.stressRadiation > 0.0f || s.stressTidalCA > 0.0f || s.stressThermal > 0.0f);
}

PP_FN float CamDose(PP_IN(PostParams) s)
{
    return s.stressDose >= 0.0f ? s.stressDose : 8.0f * s.stressRadiation;
}

PP_FN float CamTidalPeak(PP_IN(PostParams) s)
{
    return pfmax(s.stressTidalPeak, s.stressTidalCA);
}

PP_FN float CamDamage(float dose)
{
    return 1.0f - pexp(-pfmax(dose, 0.0f) / 5.0f);
}

// A pixel's view through the cracked element: the fragments in its footprint, each with
// its own image shift and area share, and the share of the light reaching the sensor.
struct CamCrackSample
{
    int    n PP_INIT(0);
    float2 shift[kCamMaxFrags] PP_INIT({});
    float  w[kCamMaxFrags] PP_INIT({});
    float  direct PP_INIT(1.0f);
};

// Crack field lookup (LensCrackField on the host; buffers on the GPU). weight: qw*qh*
// kCamMaxFrags, scatter: qw*qh*nBins, shifts: kCamMaxFrags.
PP_FN CamCrackSample SampleCrackField(PP_BUF(float) weight, PP_BUF(float) scatter, PP_BUF(float2) shifts,
                                      int qw, int qh, int step, int nFrag, int nBins, int px, int py)
{
    CamCrackSample cs;
    cs.n = 0;
    cs.direct = 1.0f;
    for (int i = 0; i < kCamMaxFrags; ++i) { cs.shift[i] = F2(0.0f); cs.w[i] = 0.0f; }
    if (nFrag <= 0) return cs;
    const float fx = pclamp((float(px) + 0.5f) / float(step) - 0.5f, 0.0f, float(qw - 1));
    const float fy = pclamp((float(py) + 0.5f) / float(step) - 0.5f, 0.0f, float(qh - 1));
    const int   x0 = int(fx), y0 = int(fy);
    const int   x1 = pmin(x0 + 1, qw - 1), y1 = pmin(y0 + 1, qh - 1);
    const float tx = fx - float(x0), ty = fy - float(y0);
    int   idx[4];
    float wt[4];
    idx[0] = y0 * qw + x0; idx[1] = y0 * qw + x1; idx[2] = y1 * qw + x0; idx[3] = y1 * qw + x1;
    wt[0] = (1 - tx) * (1 - ty); wt[1] = tx * (1 - ty); wt[2] = (1 - tx) * ty; wt[3] = tx * ty;
    float lost = 0.0f;
    cs.n = nFrag;
    for (int c = 0; c < 4; ++c)
    {
        for (int k = 0; k < nFrag; ++k) cs.w[k] += wt[c] * weight[idx[c] * kCamMaxFrags + k];
        for (int b = 0; b < nBins; ++b) lost += wt[c] * scatter[idx[c] * nBins + b];
    }
    for (int k = 0; k < nFrag; ++k) cs.shift[k] = shifts[k];
    // Where cracks meet, the faces overlap: never more than 70% lost.
    cs.direct = 1.0f - pminf(lost, 0.7f);
    return cs;
}

struct CamOptics
{
    uint   active PP_INIT(0u);
    float  ra PP_INIT(0.0f);       // blur ellipse semi-axes, px: along / across the axis
    float  rb PP_INIT(0.0f);
    uint   axial PP_INIT(0u);      // along tidalAxis, else radial about the centre
    float2 axis PP_INIT(float2(1.0f, 0.0f));
    int    taps PP_INIT(0);
    uint   rs PP_INIT(0u);         // rolling shutter
    float  rot[9] PP_INIT({1, 0, 0, 0, 1, 0, 0, 0, 1});
    float  focal PP_INIT(1.0f);    // px
    float  readout PP_INIT(0.0f);  // readout time, frames
    float  expo PP_INIT(1.0f);
};

// The defocused, astigmatic image around c0 (texel coords), pre-exposure units.
PP_FN float3 CamGather(PostImg src, int w, int h, float2 c0, PP_IN(CamOptics) o)
{
    if (o.taps <= 0) return BloomBilinear(src, w, h, c0, 1.0f);
    float2 U = o.axis;
    if (o.axial == 0u)
    {
        const float2 d = c0 - float2(0.5f * float(w - 1), 0.5f * float(h - 1));
        const float  l = plength(d);
        U = l > 1.0f ? d / l : float2(1.0f, 0.0f);
    }
    const float2 V = float2(-U.y, U.x);
    float3 sum = F3(0.0f);
    for (int i = 0; i < o.taps; ++i)
    {   // Vogel disk: a uniform pupil (defocus is a disk, not a gaussian)
        const float r  = psqrt((float(i) + 0.5f) / float(o.taps));
        const float th = float(i) * 2.39996323f;
        sum += BloomBilinear(src, w, h, c0 + U * (o.ra * r * pcos(th)) + V * (o.rb * r * psin(th)), 1.0f);
    }
    return sum / float(o.taps);
}

// The image the failing optics form at sensor pixel (px,py), pre-exposure linear.
PP_FN float3 CamOpticsPixel(PostImg src, int w, int h, int px, int py, PP_IN(CamOptics) o,
                            uint hasCrack, PP_IN(CamCrackSample) crack)
{
    float2 p = float2(float(px), float(py));
    if (o.rs != 0u)
    {   // Where this row's content was at mid-exposure: p - v * dt.
        const float xc = float(px) + 0.5f - 0.5f * float(w);
        const float yc = 0.5f * float(h) - (float(py) + 0.5f);
        const float ex = o.rot[0] * xc + o.rot[1] * yc + o.rot[2] * o.focal;
        const float ey = o.rot[3] * xc + o.rot[4] * yc + o.rot[5] * o.focal;
        const float ez = o.rot[6] * xc + o.rot[7] * yc + o.rot[8] * o.focal;
        if (ez > 1e-3f)
        {
            const float2 prev = float2(0.5f * float(w) + o.focal * ex / ez - 0.5f,
                                       0.5f * float(h) - o.focal * ey / ez - 0.5f);
            const float dt = ((float(py) + 0.5f) / float(h) - 0.5f) * o.readout;
            p -= (p - prev) * dt;
        }
    }

    if (hasCrack == 0u || crack.n <= 0)
        return CamGather(src, w, h, p, o);
    float3 c = F3(0.0f);
    for (int k = 0; k < crack.n; ++k)
        if (crack.w[k] > 0.0f)
            c += crack.w[k] * CamGather(src, w, h, p + crack.shift[k], o);
    return c * crack.direct;
}

struct CamBlock
{
    int   x0 PP_INIT(0);
    int   y0 PP_INIT(0);
    int   x1 PP_INIT(0);
    int   y1 PP_INIT(0);
    int   kind PP_INIT(0);        // 0 black, 1 stuck code, 2 garbage words, 3 displaced read, 4 gain step
    int   dx PP_INIT(0);          // displaced read offset
    int   dy PP_INIT(0);
    float level PP_INIT(0.0f);    // stuck code (display) or gain
    uint  seed PP_INIT(0u);
    uint  latched PP_INIT(0u);    // a register upset held until the watchdog reset
};

struct CamFrame
{
    uint     active PP_INIT(0u);
    uint     reset  PP_INIT(0u);  // watchdog reset: this frame is a dark frame
    float    t PP_INIT(0.0f);
    float    q PP_INIT(0.0f);
    float    dmg PP_INIT(0.0f);
    float    expo PP_INIT(1.0f);
    float    sat PP_INIT(1e30f);  // full well, exposed units
    float    dark PP_INIT(0.0f);  // median dark level, exposed units
    float    ne PP_INIT(20000.0f); // electrons per exposed unit
    float    flick PP_INIT(1.0f); // frame gain (supply sag)
    float    bandPhase PP_INIT(0.0f);
    float    bandPer PP_INIT(14.0f);
    float    barY PP_INIT(0.0f);
    float    barW PP_INIT(1.0f);
    float    barS PP_INIT(0.0f);
    float    hotFrac PP_INIT(0.0f);
    float    deadFrac PP_INIT(0.0f);
    float    stuckFrac PP_INIT(0.0f);
    float    colFrac PP_INIT(0.0f);
    float    rowRate PP_INIT(0.0f);
    float    partRate PP_INIT(0.0f);
    int      bank PP_INIT(32);    // columns per ADC bank
    uint     fs PP_INIT(0u);
    int      nBlocks PP_INIT(0);
    CamBlock blk[kCamMaxBlocks];
    float    bloomLen PP_INIT(0.0f); // blooming spill length, px
    uint     hasSmear PP_INIT(0u);   // the blooming spill image is valid
};

// The raw sensor value at (px,py), exposed linear.
PP_FN float3 CamSensorPixel(PostImg hdr, int w, int h, int px, int py,
                            PostImg bloomMip0, int mipW, int mipH,
                            PostImg flareBuf, int flareW, int flareH,
                            PostImg smear, PP_IN(PostParams) s, PP_IN(CamFrame) f)
{
    const uint ux = uint(px), uy = uint(py);
    float3 c = F3(0.0f);
    if (f.reset == 0u)
    {
        c = CompositeOpticalPixel(hdr, w, h, px, py, bloomMip0, mipW, mipH, flareBuf, flareW, flareH, s);
        if (s.stressRadiation > 0.0f)
            c += RadiationHitsPixel(px, py, w, h, s);
        if (f.hasSmear != 0u)
            c += XYZ(ImgLoad(smear, px, py, w));
    }

    const uint  hp   = StressHash(ux, uy, kStressSensorSeed, 0xCA1u);
    const float u    = StressU01(hp);
    float       rate = pexp(0.4f * StressGauss(StressHash(hp, 2u, 0u, 0u)));
    if (u < f.hotFrac)
    {
        const float r2 = StressU01(StressHash(hp, 3u, 0u, 0u));
        rate = 10.0f * ppow(100.0f, r2 * r2);
    }
    const float dark = (f.dark + (u < f.hotFrac ? 0.0003f : 0.0f)) * rate;
    c += F3(dark);

    {
        const float band = (StressValueNoise1D(float(py) / f.bandPer - f.bandPhase, f.fs ^ 0xBA4Du) - 0.5f) * 2.0f;
        const float jit  = (StressU01(StressHash(uy, f.fs, 5u, 9u)) - 0.5f) * 2.0f;
        const float bd   = (float(py) - f.barY) / f.barW;
        const float bar  = f.barS * pexp(-bd * bd) * 0.36f * f.t;
        c *= pfmax(f.flick * (1.0f + 0.14f * f.t * band + 0.07f * f.t * jit + bar), 0.0f);
        const float fpn = (StressU01(StressHash(uy, kStressSensorSeed, 3u, 3u)) - 0.5f) * 0.006f * f.t;
        c += F3(fpn + 0.003f * f.t * StressGauss(StressHash(uy, f.fs, 0x20Eu, 0u)));
    }

    if (f.t > 0.0f || s.sensorNoiseEnable != 0u)
        for (int ch = 0; ch < 3; ++ch)
        {
            const float sd = psqrt(pfmax(c[ch], 0.0f) / f.ne + 9.0f / (f.ne * f.ne));
            c[ch] += sd * StressGauss(StressHash(ux, uy, f.fs ^ 0x5E75u, uint(ch)));
        }

    c = pclamp(c, F3(0.0f), F3(f.sat));

    if (u >= f.hotFrac && u < f.hotFrac + f.deadFrac) return F3(0.0f);
    if (u >= f.hotFrac + f.deadFrac && u < f.hotFrac + f.deadFrac + f.stuckFrac)
    {
        const int ch = int(StressU01(StressHash(hp, 5u, 0u, 0u)) * 3.0f);
        c = F3(0.0f); c[ch] = f.sat;
    }
    const uint hcol = StressHash(ux, kStressSensorSeed, 0xC01u, 0u);
    if (StressU01(hcol) < f.colFrac)
    {
        const float k  = StressU01(StressHash(hcol, 1u, 0u, 0u));
        const float ys = StressU01(StressHash(hcol, 2u, 0u, 0u)) < 0.5f
                       ? 0.0f : StressU01(StressHash(hcol, 3u, 0u, 0u)) * float(h);
        if (float(py) >= ys)
        {
            if (k < 0.40f)      c = F3(0.0f);
            else if (k < 0.70f) c += F3(0.02f + 0.10f * StressU01(StressHash(hcol, 4u, 0u, 0u)));
            else                c *= 0.45f;
        }
    }
    return c;
}

// One output pixel of the Camera style (display-referred).
PP_FN float3 CameraCompositePixel(PostImg hdr, int w, int h, int px, int py,
                                  PostImg bloomMip0, int mipW, int mipH,
                                  PostImg flareBuf, int flareW, int flareH,
                                  PostImg smear, PP_IN(PostParams) s, PP_IN(CamFrame) f)
{
    int   sx = px, sy = py;
    int   mode = -1;             // -1 read normally; 0 black; 1 level; 2 white; 3 garbage
    float level = 0.0f, gain = 1.0f;
    uint  gseed = 0u;

    const uint re = StressLineEvent(py, f.rowRate, 4, f.fs, 0xA0u);
    if (re != 0u)
    {
        const float k = StressU01(StressHash(re, 1u, 0u, 0u));
        if (k < 0.45f)      mode = 0;
        else if (k < 0.70f) { mode = 1; level = StressU01(StressHash(re, 2u, 0u, 0u)) * 0.6f + 0.1f; }
        else if (k < 0.82f) mode = 2;
        else
        {
            const int bit = 1 + int(StressU01(StressHash(re, 3u, 0u, 0u)) * 6.0f);
            sy = py ^ (int(1) << bit);
            if (sy >= h) sy = py - (int(1) << bit);
            sy = pclamp(sy, 0, h - 1);
        }
    }
    const uint ce = StressLineEvent(py, f.partRate, 2, f.fs, 0xB0u);
    if (ce != 0u)
    {
        const int nb = pmax(1, w / f.bank);
        const int x0 = (StressU01(StressHash(ce, 3u, 0u, 0u)) < 0.4f)
                     ? 0 : int(StressU01(StressHash(ce, 4u, 0u, 0u)) * float(nb)) * f.bank;
        if (px >= x0)
        {
            const float k = StressU01(StressHash(ce, 1u, 0u, 0u));
            if (k < 0.5f)      mode = 0;
            else if (k < 0.8f) { mode = 1; level = StressU01(StressHash(ce, 2u, 0u, 0u)) * 0.6f + 0.1f; }
            else               mode = 2;
        }
    }
    for (int b = 0; b < f.nBlocks; ++b)
    {
        const CamBlock k = f.blk[b];
        if (px < k.x0 || px >= k.x1 || py < k.y0 || py >= k.y1) continue;
        if (k.kind == 0)      mode = 0;
        else if (k.kind == 1) { mode = 1; level = k.level; }
        else if (k.kind == 2) { mode = 3; gseed = k.seed; }
        else if (k.kind == 3) { sx = ((px + k.dx) % w + w) % w; sy = pclamp(py + k.dy, 0, h - 1); }
        else                  gain = k.level;
    }

    float3 c;
    if (mode == 0)      c = F3(0.0f);
    else if (mode == 1) c = F3(level);
    else if (mode == 2) c = float3(0.95f, 0.92f, 1.0f);
    else if (mode == 3)
    {
        const uint hg = StressHash(uint(px / 8), uint(py / 2), gseed, 2u);
        c = float3(StressU01(hg), StressU01(StressHash(hg)), StressU01(StressHash(hg ^ 0x55u)));
        c *= c;
    }
    else
    {
        float3 lin = CamSensorPixel(hdr, w, h, sx, sy, bloomMip0, mipW, mipH, flareBuf, flareW, flareH, smear, s, f) * gain;
        c = GammaEncode(ApplyTonemap(lin, s.tonemap), s.gamma);
    }
    return pclamp(c, 0.0f, 1.0f);
}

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

// The VHS record/playback chain (plan P6): its own file, same rules.
#include "Post/PostVhs.hlsli"

#endif // POST_SHARED_HLSLI
