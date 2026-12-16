// Post/PostStress.hlsli - camera stress and failure: the hashes, the classic and physical
// styles (radiation hits, sensor, link) per pixel.
// Part of the shared post-process source (PostShared.hlsli includes every part), compiled
// by C++ and DXC; rules in PostCompat.hlsli. Pure ASCII.

#ifndef POST_STRESS_HLSLI
#define POST_STRESS_HLSLI

#include "Post/PostBloom.hlsli"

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

#endif // POST_STRESS_HLSLI
