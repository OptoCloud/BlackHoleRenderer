// The per-frame host builders declared in PostFrameBuilders.h. They use the shared hashes
// and predicates of the per-pixel source, so this file includes PostKernels.h.
#include "PostProcessCore/PostFrameBuilders.h"
#include "PostProcessCore/PostKernels.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bhr::post {

PostParams MakePostParams(const PostProcessSettings& s)
{
    PostParams p{};
    p.exposureEV          = s.exposureEV;
    p.tonemap             = static_cast<uint>(s.tonemap);
    p.displayHeadroom     = s.displayHeadroom;
    p.gamma               = s.gamma;
    p.bloomEnable         = s.bloomEnable ? 1u : 0u;
    p.bloomMode           = static_cast<uint>(s.bloomMode);
    p.bloomThreshold      = s.bloomThreshold;
    p.bloomKnee           = s.bloomKnee;
    p.bloomIntensity      = s.bloomIntensity;
    p.bloomScatter        = s.bloomScatter;
    p.flareEnable         = s.flareEnable ? 1u : 0u;
    p.flareIntensity      = s.flareIntensity;
    p.apertureBlades      = s.apertureBlades;
    p.apertureRotation    = s.apertureRotation;
    p.apertureRoundness   = s.apertureRoundness;
    p.apertureCurvature   = s.apertureCurvature;
    p.diffractionEnable   = s.diffractionEnable ? 1u : 0u;
    p.diffractionScale    = s.diffractionScale;
    p.diffractionStrength = s.diffractionStrength;
    p.ghostsEnable        = s.ghostsEnable ? 1u : 0u;
    p.ghostStrength       = s.ghostStrength;
    p.ghostSource         = static_cast<uint>(s.ghostSource);
    p.anamorphicStreak    = s.anamorphicStreak;
    p.streakLength        = s.streakLength;
    p.grainEnable         = s.grainEnable ? 1u : 0u;
    p.grainStrength       = s.grainStrength;
    p.grainClump          = s.grainClump;
    p.grainChroma         = s.grainChroma;
    p.grainSeed           = s.grainSeed;
    p.frameIndex          = s.frameIndex;
    p.lateralCA           = s.lateralCA;
    p.vignette            = s.vignette;
    p.vignetteFovYDeg     = s.vignetteFovYDeg;
    p.sensorNoiseEnable   = s.sensorNoiseEnable ? 1u : 0u;
    p.sensorGain          = s.sensorGain;
    p.sensorReadNoise     = s.sensorReadNoise;
    p.stressRadiation     = s.stressRadiation;
    p.stressTidalCA       = s.stressTidalCA;
    p.stressThermal       = s.stressThermal;
    p.stressLink          = s.stressLink;
    p.glitchStyle         = static_cast<uint>(s.glitchStyle);
    p.tidalAxisEnable     = s.tidalAxisEnable ? 1u : 0u;
    p.tidalAxisAngle      = s.tidalAxisAngle;
    p.stressSeed          = s.stressSeed;
    p.stressDose          = s.stressDose;
    p.stressTidalPeak     = s.stressTidalPeak;
    return p;
}

bool     LensBloomActive(const PostProcessSettings& s)    { return LensBloomActive(MakePostParams(s)); }
float    BloomMix(const PostProcessSettings& s)           { return BloomMix(MakePostParams(s)); }
bool     PhysicalGlitch(const PostProcessSettings& s)     { return PhysicalGlitch(MakePostParams(s)); }
bool     CameraGlitch(const PostProcessSettings& s)       { return CameraGlitch(MakePostParams(s)); }
bool     CameraStressActive(const PostProcessSettings& s) { return CameraStressActive(MakePostParams(s)); }
uint32_t StressFrameSeed(const PostProcessSettings& s)    { return StressFrameSeed(MakePostParams(s)); }
float    LinkStrength(const PostProcessSettings& s)       { return LinkStrength(MakePostParams(s)); }
float    CamDose(const PostProcessSettings& s)            { return CamDose(MakePostParams(s)); }
float    CamTidalPeak(const PostProcessSettings& s)       { return CamTidalPeak(MakePostParams(s)); }
SensorUpset SensorUpsetAt(const PostProcessSettings& s)
{
    SensorUpset u;
    const float r = s.stressRadiation;
    if (!(r > 0.0f) || !PhysicalGlitch(s)) return u;
    const float rate = kUpsetsPerFrameAtFull * r * r;
    for (int back = 0; back <= kUpsetMaxHold && static_cast<uint32_t>(back) <= s.frameIndex; ++back)
    {
        const uint32_t j = s.frameIndex - static_cast<uint32_t>(back);
        uint32_t hh = StressHash(s.stressSeed, j, 0x5E0u, 0x1u);
        if (StressU01(hh) >= rate) continue;
        // The newest upset decides: it holds `hold` frames, then the reset frame
        // clears it and everything before it.
        hh = StressHash(hh);
        const int hold = 6 + static_cast<int>(StressU01(hh) * static_cast<float>(kUpsetMaxHold - 6));
        if (back > hold) return u;
        if (back == hold) { u.reset = true; return u; }
        hh = StressHash(hh); const float kind = StressU01(hh);
        hh = StressHash(hh); const float a    = StressU01(hh);
        if (kind < 0.45f)
            u.gain = a < 0.5f ? 0.45f + 0.9f * a : 1.0f + 1.6f * (a - 0.5f);   // 0.45..0.9 or 1..1.8
        else if (kind < 0.70f)
            u.offset = 0.002f + 0.010f * a;
        else
        {
            const uint32_t bit = 1u << (6 + static_cast<int>(a * 5.0f));     // bit 6..10 of 12
            hh = StressHash(hh);
            if (StressU01(hh) < 0.7f) u.adcClear = bit; else u.adcSet = bit;
        }
        return u;
    }
    return u;
}

LinkFrame BuildLinkFrame(const PostProcessSettings& s, int w, int h)
{
    LinkFrame f;
    const float L = std::fmin(LinkStrength(s), 2.0f);
    if (!PhysicalGlitch(s) || !(L > 0.0f) || w <= 0 || h <= 0) return f;
    f.active = true;
    const uint32_t fs    = StressFrameSeed(s) ^ 0xC0FFEEu;
    const float    L2    = L * L;
    const float    L15   = L * std::sqrt(L);
    const float    scale = static_cast<float>(h) / 720.0f;

    // Lost lines, sorted by row.
    for (int k = 0; k < kLinkMaxDrops; ++k)
    {
        if (LinkU(fs, 1u, k) >= 0.45f * L2) continue;
        const int   y  = static_cast<int>(LinkU(fs, 2u, k) * static_cast<float>(h));
        const float rn = LinkU(fs, 3u, k);
        const float rm = LinkU(fs, 4u, k);
        int i = f.nDrops++;
        f.dropY[i]    = y;
        f.dropN[i]    = 1 + static_cast<int>(rn * rn * 10.0f * scale);
        f.dropMode[i] = rm < 0.3f ? 0 : (rm < 0.6f ? 1 : 2);
        for (; i > 0 && f.dropY[i - 1] > f.dropY[i]; --i)
        {
            const int ty = f.dropY[i], tn = f.dropN[i], tm = f.dropMode[i];
            f.dropY[i] = f.dropY[i - 1]; f.dropN[i] = f.dropN[i - 1]; f.dropMode[i] = f.dropMode[i - 1];
            f.dropY[i - 1] = ty; f.dropN[i - 1] = tn; f.dropMode[i - 1] = tm;
        }
    }
    if (LinkU(fs, 5u, 0u) < 0.04f * L2)
    {   // lost frame sync: vertical roll
        f.rollV   = 1 + static_cast<int>(LinkU(fs, 5u, 1u) * static_cast<float>(h - 1));
        f.rollBar = std::max(2, static_cast<int>(0.035f * static_cast<float>(h)));
    }
    if (LinkU(fs, 6u, 0u) < 0.10f * L2)
    {   // wrong line length from here on: diagonal shear
        f.shearY = static_cast<int>((0.05f + 0.9f * LinkU(fs, 6u, 1u)) * static_cast<float>(h));
        f.shearX = static_cast<int>(LinkU(fs, 6u, 2u) * static_cast<float>(w));
        f.shearK = (1 + static_cast<int>(LinkU(fs, 6u, 3u) * 3.0f)) * (LinkU(fs, 6u, 4u) < 0.6f ? 1 : -1);
    }
    if (LinkU(fs, 7u, 0u) < 0.12f * L2)
    {   // Bayer phase slip
        f.slipY = static_cast<int>(LinkU(fs, 7u, 1u) * static_cast<float>(h));
        f.slipX = static_cast<int>(LinkU(fs, 7u, 2u) * static_cast<float>(w));
        const float rr = LinkU(fs, 7u, 4u);
        f.slipRows = LinkU(fs, 7u, 3u) < 0.3f ? h : 1 + static_cast<int>(rr * rr * 30.0f * scale);
    }
    f.flipRate = 4.0e-5f * L2;
    f.flipSeed = fs ^ 0xF11Bu;
    f.gmx = static_cast<int>((LinkU(fs, 8u, 0u) - 0.5f) * 12.0f * scale);
    f.gmy = static_cast<int>((LinkU(fs, 8u, 1u) - 0.5f) * 12.0f * scale);

    // Lost slices: drawn per frame j and kept (smearing) until the next keyframe.
    const int mbW = (w + 15) / 16, mbH = (h + 15) / 16, total = mbW * mbH;
    const uint32_t gopStart = s.frameIndex - s.frameIndex % static_cast<uint32_t>(kCodecGop);
    for (int back = 0; back <= kCodecMaxAge && f.nSlices < kLinkMaxSlices; ++back)
    {
        if (static_cast<uint32_t>(back) > s.frameIndex - gopStart) break;
        const uint32_t j  = s.frameIndex - static_cast<uint32_t>(back);
        const uint32_t js = StressHash(s.stressSeed * 0x9E3779B1u + 0x5BD1E995u, j, 0xC0DEu, 0u);
        for (uint32_t e = 0; e < 2u && f.nSlices < kLinkMaxSlices; ++e)
        {
            if (LinkU(js, e, 0u) >= 0.22f * L15) continue;
            LinkSlice& sl = f.slice[f.nSlices++];
            sl.m0 = static_cast<int>(LinkU(js, e, 1u) * static_cast<float>(total));
            const float rn = LinkU(js, e, 2u);
            sl.n  = rn < 0.07f ? total - sl.m0
                               : std::max(1, static_cast<int>((0.3f + 3.5f * rn * rn) * static_cast<float>(mbW)));
            const float rm = LinkU(js, e, 3u);
            sl.mode = rm < 0.35f ? 0 : (rm < 0.55f ? 1 : (rm < 0.8f ? 2 : 3));
            sl.age  = back;
            sl.mvx  = static_cast<int>((LinkU(js, e, 4u) - 0.5f) * 24.0f * scale);
            sl.mvy  = static_cast<int>((LinkU(js, e, 5u) - 0.5f) * 10.0f * scale);
            sl.seed = StressHash(js, e, 0x51Cu, 0u);
        }
    }

    if (LinkU(fs, 9u, 0u) < 0.15f * L15)
    {   // JPEG desync to the end of one MCU row
        f.jpegRow   = static_cast<int>(LinkU(fs, 9u, 1u) * static_cast<float>(mbH));
        f.jpegBx0   = static_cast<int>(LinkU(fs, 9u, 2u) * static_cast<float>(w / 8));
        f.jpegShift = static_cast<int>((LinkU(fs, 9u, 3u) - 0.5f) * 8.0f);
        f.jdY       = (LinkU(fs, 9u, 4u) - 0.5f) * 0.03f;
        f.jdCb      = (LinkU(fs, 9u, 5u) - 0.5f) * 0.04f;
        f.jdCr      = (LinkU(fs, 9u, 6u) - 0.5f) * 0.04f;
        f.jpegSeed  = StressHash(fs, 0x1BE6u, 0u, 0u);
    }
    return f;
}

CamOptics BuildCamOptics(const PostProcessSettings& s, int w, int h)
{
    CamOptics o;
    if (!CameraStressActive(s) || w <= 0 || h <= 0) return o;
    const float H = static_cast<float>(h);
    const float T = std::fmin(s.stressTidalCA, 2.0f);
    o.expo = std::exp2(s.exposureEV);

    // Defocus + astigmatism: the element flexes, focus walks off, and the two focal
    // lines split along the stress axis.
    const float r0 = kCamDefocus * H * T * std::sqrt(T);
    o.ra    = r0 + kCamAstig * H * T * T;
    o.rb    = r0;
    o.axial = s.tidalAxisEnable;
    o.axis  = Vec2(std::cos(s.tidalAxisAngle), -std::sin(s.tidalAxisAngle));
    if (o.ra >= 0.6f)
        o.taps = std::clamp(static_cast<int>(10.0f + 1.2f * o.ra * std::fmax(o.rb, 1.0f)), 10, 72);

    // Rolling shutter: a row is read `readout` frames after the one above; the readout
    // clock slows as the camera overheats.
    if (s.rsEnable && s.rsTanHalfFov > 0.0f)
    {
        o.rs = true;
        for (int i = 0; i < 9; ++i) o.rot[i] = s.rsRot[i];
        o.focal   = 0.5f * H / s.rsTanHalfFov;
        o.readout = s.rsReadout * (1.0f + 2.0f * std::fmin(s.stressThermal, 1.5f));
    }

    o.active = o.taps > 0 || o.rs;
    return o;
}

namespace {

// A bank-aligned upset window from a hash stream (classic rectangle sizes).
CamBlock CamMakeBlock(uint32_t hb, int w, int h, int bank, bool latched)
{
    CamBlock b;
    auto u = [&]() { hb = StressHash(hb); return StressU01(hb); };
    const float W = static_cast<float>(w), H = static_cast<float>(h);
    const float rw = u(), rh = u(), rx = u(), ry = u(), rk = u();
    const int nb  = std::max(1, static_cast<int>((0.06f + 0.40f * rw * rw) * W / static_cast<float>(bank) + 0.5f));
    const int bh  = std::max(8, (static_cast<int>((0.015f + 0.16f * rh * rh) * H) / 8) * 8);
    const int bx  = static_cast<int>(rx * static_cast<float>(std::max(1, w / bank - nb / 2)));
    b.x0 = bx * bank;
    b.x1 = std::min(w, b.x0 + nb * bank);
    b.y0 = (static_cast<int>(ry * (H - 0.5f * static_cast<float>(bh))) / 8) * 8;
    b.y1 = std::min(h, b.y0 + bh);
    if (latched)
    {   // register upsets: a dead bank window, a stuck code, a flipped address bit, a gain step
        b.kind = rk < 0.30f ? 0 : (rk < 0.50f ? 1 : (rk < 0.85f ? 3 : 4));
    }
    else
    {   // one-frame line-memory / DMA faults: zeroed burst, stuck code, corrupted words
        b.kind = rk < 0.55f ? 0 : (rk < 0.75f ? 1 : 2);
    }
    const float r2 = u();
    b.level = b.kind == 4 ? (r2 < 0.5f ? 0.35f + 0.4f * r2 : 1.6f + 1.4f * r2) : 0.15f + 0.3f * r2;
    if (b.kind == 3)
    {   // the window reads from an address with one bit flipped: banks across or 8-row blocks down
        const int bit = 1 + static_cast<int>(u() * 3.0f);
        if (u() < 0.6f) b.dx = (u() < 0.5f ? -1 : 1) * bank * (1 << bit);
        else            b.dy = (u() < 0.5f ? -1 : 1) * 8 * (1 << (bit + 1));
    }
    b.seed    = StressHash(hb, 0xB10Cu, 0u, 0u);
    b.latched = latched;
    return b;
}

} // namespace

CamFrame BuildCamFrame(const PostProcessSettings& s, int w, int h)
{
    CamFrame f;
    if (!CameraStressActive(s) || w <= 0 || h <= 0) return f;
    f.active = true;
    const float H = static_cast<float>(h), scale = H / 720.0f;
    f.t    = std::fmin(s.stressThermal, 2.0f);
    f.q    = std::fmin(std::fmax(s.stressRadiation, s.stressThermal), 2.0f);
    f.dmg  = CamDamage(CamDose(s));
    f.expo = std::exp2(s.exposureEV);
    f.fs   = StressFrameSeed(s) ^ 0xCA3E7Au;
    f.bank = std::max(8, static_cast<int>(32.0f * scale + 0.5f));
    const float t = f.t, q = f.q;
    const uint32_t cam = StressHash(s.stressSeed, 0xCA3u, 0u, 0u);   // fixed per camera
    const float frame = static_cast<float>(s.frameIndex);

    // Wells, dark current, noise.
    f.sat  = kCamWellCool * std::exp2(-kCamWellStops * t);
    f.dark = kCamDarkAtFull * (std::exp2(6.0f * t) - 1.0f) / 63.0f * (1.0f + 0.10f * CamDose(s));
    f.ne   = 20000.0f / (1.0f + 8.0f * t);
    f.bloomLen = (3.0f + 40.0f * t) * scale;

    // Readout gain errors: supply sag (flicker, smooth in time but fast), ripple bands
    // drifting down the frame, and a hum bar rolling through it.
    f.flick = 1.0f + 0.22f * t * (StressValueNoise1D(frame * 0.7f, cam ^ 0xF11Cu) - 0.5f) * 2.0f;
    f.bandPer   = (10.0f + 8.0f * StressU01(StressHash(cam, 1u, 0u, 0u))) * scale;
    f.bandPhase = frame * (0.35f + 0.3f * StressU01(StressHash(cam, 2u, 0u, 0u)));
    f.barW = (0.06f + 0.08f * StressU01(StressHash(cam, 3u, 0u, 0u))) * H;
    const float barSpeed = 0.012f + 0.010f * StressU01(StressHash(cam, 4u, 0u, 0u));   // frame heights per frame
    const float barPh = StressU01(StressHash(cam, 5u, 0u, 0u)) + barSpeed * frame;
    f.barY = (barPh - std::floor(barPh)) * (H + 2.0f * f.barW) - f.barW;
    f.barS = StressU01(StressHash(cam, 6u, 0u, 0u)) < 0.5f ? -1.0f : 1.0f;

    // Permanent damage.
    f.hotFrac   = 1e-4f + 3.0e-3f * f.dmg;
    f.deadFrac  = 3.0e-4f * f.dmg;
    f.stuckFrac = 2.0e-4f * f.dmg;
    f.colFrac   = 0.006f * f.dmg * f.dmg;

    // One-frame readout faults.
    f.rowRate  = 0.012f * q * q;
    f.partRate = 0.004f * q * q;
    for (int b = 0; b < 3 && f.nBlocks < kCamMaxBlocks; ++b)
    {
        const uint32_t hb = StressHash(f.fs, static_cast<uint32_t>(b), 0xD0u, 0u);
        if (StressU01(hb) >= 0.40f * q * std::sqrt(q)) continue;
        f.blk[f.nBlocks++] = CamMakeBlock(hb, w, h, f.bank, false);
    }

    // Latched register upsets since the last watchdog tick; a tick with any upset
    // pending resets the camera (a dark frame) and clears them.
    const float r = std::fmin(s.stressRadiation, 2.0f);
    const float latchRate = 0.06f * r * r;
    if (latchRate > 0.0f)
    {
        const uint32_t phase = StressHash(s.stressSeed, 0x7D06u, 0u, 0u) % static_cast<uint32_t>(kCamWatchdog);
        const uint32_t fi    = s.frameIndex;
        const uint32_t since = (fi + phase) % static_cast<uint32_t>(kCamWatchdog);   // frames since the last tick
        auto latchedAt = [&](uint32_t j) { return StressHash(s.stressSeed, j, 0x1A7Cu, 0u); };
        if (since == 0u)
        {
            for (uint32_t back = 1; back <= static_cast<uint32_t>(kCamWatchdog) && back <= fi; ++back)
                if (StressU01(latchedAt(fi - back)) < latchRate) { f.reset = true; break; }
        }
        else
        {
            for (uint32_t back = 0; back < since && back <= fi && f.nBlocks < kCamMaxBlocks; ++back)
            {
                const uint32_t hl = latchedAt(fi - back);
                if (StressU01(hl) < latchRate)
                    f.blk[f.nBlocks++] = CamMakeBlock(hl, w, h, f.bank, true);
            }
        }
    }
    return f;
}

} // namespace bhr::post
