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

// The VHS record/playback chain: its own file, same rules.
#include "Post/PostVhs.hlsli"

#endif // POST_SHARED_HLSLI
