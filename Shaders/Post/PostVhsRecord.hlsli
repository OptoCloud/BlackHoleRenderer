// Post/PostVhsRecord.hlsli - the VHS chain's helpers (math, buffer access, servo, tape
// defects) and the record side, stages 0-3. Overview: PostVhs.hlsli.
// Part of the shared post-process source (PostShared.hlsli includes every part), compiled
// by C++ and DXC; rules in PostCompat.hlsli. Pure ASCII.

#ifndef POST_VHS_RECORD_HLSLI
#define POST_VHS_RECORD_HLSLI

#include "Post/PostStress.hlsli"
#include "Post/PostVhsFrame.hlsli"

// --------------------------------------------------------------------------
// Small math (pure arithmetic, so the CPU and the GPU agree to rounding)
// --------------------------------------------------------------------------
struct VhsBqS { float x1; float x2; float y1; float y2; };

PP_FN VhsBqS VhsBqInit(PP_IN(VhsBq) q, float x)
{
    // Steady state for a constant input x.
    const float den = 1.0f + q.a1 + q.a2;
    const float y = pfabs(den) > 1e-12f ? x * (q.b0 + q.b1 + q.b2) / den : 0.0f;
    VhsBqS s;
    s.x1 = x; s.x2 = x; s.y1 = y; s.y2 = y;
    return s;
}

PP_FN float VhsBqRun(PP_IN(VhsBq) q, PP_INOUT(VhsBqS) s, float x)
{
    const float y = q.b0 * x + q.b1 * s.x1 + q.b2 * s.x2 - q.a1 * s.y1 - q.a2 * s.y2;
    s.x2 = s.x1; s.x1 = x;
    s.y2 = s.y1; s.y1 = y;
    return y;
}

// sin(2 pi x), x in cycles.
PP_FN float VhsSinCycles(float x)
{
    float r = x - pfloor(x);            // [0, 1)
    if (r >= 0.5f) r -= 1.0f;            // [-0.5, 0.5)
    if (r > 0.25f) r = 0.5f - r;
    else if (r < -0.25f) r = -0.5f - r;  // [-0.25, 0.25]
    const float t = 6.28318530718f * r;
    const float t2 = t * t;
    return t * (1.0f + t2 * (-1.0f / 6.0f + t2 * (1.0f / 120.0f + t2 * (-1.0f / 5040.0f + t2 * (1.0f / 362880.0f)))));
}
PP_FN float VhsCosCycles(float x) { return VhsSinCycles(x + 0.25f); }

PP_FN float VhsAtan2(float y, float x)
{
    const float ax = pfabs(x), ay = pfabs(y);
    const float mx = pfmax(ax, ay), mn = pfmin(ax, ay);
    if (!(mx > 0.0f)) return 0.0f;
    const float a = mn / mx;
    const float s = a * a;
    float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
    if (ay > ax) r = 1.57079637f - r;
    if (x < 0.0f) r = 3.14159274f - r;
    return y < 0.0f ? -r : r;
}

// Tape write saturation (Pade tanh, clamped).
PP_FN float VhsTanh(float x)
{
    const float c = pclamp(x, -3.0f, 3.0f);
    return c * (27.0f + c * c) / (27.0f + 9.0f * c * c);
}

// Approximately Gaussian, unit variance (sum of four uniforms).
PP_FN float VhsGauss(uint h)
{
    const uint h1 = StressHash(h), h2 = StressHash(h1), h3 = StressHash(h2);
    return (StressU01(h) + StressU01(h1) + StressU01(h2) + StressU01(h3) - 2.0f) * 1.7320508f;
}

// Smooth zero-mean noise (Catmull-Rom through knots in [-1, 1]) at knot coordinate k + t.
PP_FN float VhsKnot(int k, uint seed) { return 2.0f * StressU01(StressHash(uint(k), seed, 0x7E0u, 0x5u)) - 1.0f; }
PP_FN float VhsNoiseKnots(int k, float t, uint seed)
{
    const float k0 = VhsKnot(k - 1, seed), k1 = VhsKnot(k, seed), k2 = VhsKnot(k + 1, seed), k3 = VhsKnot(k + 2, seed);
    return 0.5f * (2.0f * k1 + (k2 - k0) * t + (2.0f * k0 - 5.0f * k1 + 4.0f * k2 - k3) * t * t
                   + (3.0f * k1 - k0 - 3.0f * k2 + k3) * t * t * t);
}

// Noise over absolute tape time with a knot every `period` half lines. Time = fieldAbs fields
// plus field line lf, split into exact integers so long sequences keep full precision.
PP_FN float VhsNoiseT(PP_BUF(VhsFrame) F, uint fieldAbs, float lf, uint period, uint seed)
{
    const uint base = fieldAbs * F[0].halfLines;
    const uint q = base / period;
    const float local = float(base - q * period) + 2.0f * lf;
    const float kf = pfloor(local / float(period));
    return VhsNoiseKnots(int(q) + int(kf), local / float(period) - kf, seed);
}

// Phase (cycles) of a once-per-`fields` rotation at field line lf.
PP_FN float VhsRotation(PP_BUF(VhsFrame) F, uint fieldAbs, float lf, uint fields)
{
    const float hl = float(F[0].halfLines);
    return (float(fieldAbs % fields) * hl + 2.0f * lf) / (float(fields) * hl);
}

PP_FN float VhsOverlap(float a0, float a1, float b0, float b1)
{
    return pmaxf(0.0f, pminf(a1, b1) - pmaxf(a0, b0));
}

// --------------------------------------------------------------------------
// Buffer access
// --------------------------------------------------------------------------
PP_FN uint VhsAt(PP_BUF(VhsFrame) F, int plane, int pos)   // pos: R N + i
{
    return uint(plane) * F[0].planeSize + uint(pos);
}
// Clamped to the field of row R (filters run on past line ends, never into the other field).
PP_FN int VhsClampPos(PP_BUF(VhsFrame) F, int R, int pos)
{
    const int field0 = (R / F[0].L) * F[0].L * F[0].N;
    return pclamp(pos, field0, field0 + F[0].L * F[0].N - 1);
}
PP_FN float VhsLoad(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int plane, int R, int i)
{
    return V[VhsAt(F, plane, VhsClampPos(F, R, R * F[0].N + i))];
}
PP_FN uint VhsLineAt(PP_BUF(VhsFrame) F, int arr, int R)
{
    return F[0].lineBase + uint(arr * 2 * F[0].L + R);
}
// Catmull-Rom read of a plane at a fractional position within field f.
PP_FN float VhsReadCubic(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int plane, int f, float pos)
{
    const int R0 = f * F[0].L;
    const float fp = pfloor(pos);
    const float t = pos - fp;
    const int p = int(fp);
    const float a = V[VhsAt(F, plane, VhsClampPos(F, R0, p - 1))];
    const float b = V[VhsAt(F, plane, VhsClampPos(F, R0, p))];
    const float c = V[VhsAt(F, plane, VhsClampPos(F, R0, p + 1))];
    const float d = V[VhsAt(F, plane, VhsClampPos(F, R0, p + 2))];
    return 0.5f * (2.0f * b + (c - a) * t + (2.0f * a - 5.0f * b + 4.0f * c - d) * t * t
                   + (3.0f * b - a - 3.0f * c + d) * t * t * t);
}

PP_FN uint VhsFieldAbs(PP_BUF(VhsFrame) F, int f) { return 2u * F[0].frameIndex + uint(f); }
PP_FN uint VhsDeckSeed(PP_BUF(VhsFrame) F, uint gen, uint which) { return StressHash(F[0].seed, gen, which, 0xD3C4u); }

// The playing head of field line l, and the head that recorded it (the same one: the
// record deck switched at the same line).
PP_FN uint VhsHead(uint fieldAbs, int sw) { return (fieldAbs + uint(sw)) & 1u; }
PP_FN float VhsRot(PP_BUF(VhsFrame) F, uint head) { return head == 0u ? F[0].rot0 : F[0].rot1; }
// PAL V switch of field line l (+1 / -1), NTSC +1.
PP_FN float VhsVSign(PP_BUF(VhsFrame) F, int f, int l)
{
    return (F[0].palSwitch != 0u && ((l + f) & 1) != 0) ? -1.0f : 1.0f;
}

// --------------------------------------------------------------------------
// Servo: the time base and the tracking (closed form in absolute tape time)
// --------------------------------------------------------------------------
// Lines since the head reading field line lf started its track.
PP_FN float VhsTrackLine(PP_BUF(VhsFrame) F, float lf, int sw)
{
    return sw != 0 ? lf - float(F[0].lSwitch) : lf - float(F[0].lSwitch) + F[0].linesPerField;
}

// One deck's drum time base error, samples.
PP_FN float VhsDrum(PP_BUF(VhsFrame) F, uint seed, uint fieldAbs, float lf)
{
    const float hf = VhsNoiseT(F, fieldAbs, lf, 16u, seed);
    const float lfw = VhsNoiseT(F, fieldAbs, lf, 80u, seed ^ 0x51u);
    const float ph = StressU01(StressHash(seed, 0xECCu, 0u, 0u));
    return F[0].jitHf * hf + F[0].jitLf * lfw + F[0].ecc * VhsSinCycles(VhsRotation(F, fieldAbs, lf, 2u) + ph);
}

// Where the playing head reads at playback time (field line lf, sw = after the switch):
// record-time position minus playback-time position, samples. The playing deck's drum
// error and its head offset advance the read; the recording deck's drum error and head
// offset moved where the signal was written; tension skew stretches the track relative to
// the scan, a ramp that restarts with every head.
PP_FN float VhsReadOffset(PP_BUF(VhsFrame) F, uint gen, uint fieldAbs, float lf, int sw)
{
    const uint head = VhsHead(fieldAbs, sw);
    const float play = VhsDrum(F, VhsDeckSeed(F, gen, 1u), fieldAbs, lf) + (head == 1u ? F[0].headOffPlay : 0.0f);
    const float rec  = F[0].jitRecScale * VhsDrum(F, VhsDeckSeed(F, gen, 2u), fieldAbs, lf) + (head == 1u ? F[0].headOffRec : 0.0f);
    const float skew = F[0].skew * VhsTrackLine(F, lf, sw) * float(F[0].N);
    return play + skew - rec;
}

// The playing head's centre off the centre of the track it is meant to read, um: the
// tracking control, the curvature difference of the record and play tape paths along the
// track, capstan flutter, and a tape speed mismatch that walks the head across the tracks
// (wrapped: two tracks later the same azimuth repeats).
PP_FN float VhsTracking(PP_BUF(VhsFrame) F, uint gen, uint fieldAbs, float lf, int sw)
{
    const float x = pclamp(VhsTrackLine(F, lf, sw) / F[0].linesPerField, 0.0f, 1.0f);
    const uint trackAbs = fieldAbs + uint(sw);
    const uint seed = VhsDeckSeed(F, gen, 3u);
    const float ph = StressU01(StressHash(seed, 0xCA9u, 0u, 0u));
    const float P = F[0].pitch;
    float y = F[0].trackOffset + F[0].trackCurv * ((2.0f * x - 1.0f) * (2.0f * x - 1.0f) - 1.0f / 3.0f)
            + F[0].trackFlutter * VhsSinCycles(VhsRotation(F, fieldAbs, lf, 6u) + ph)
            + F[0].speedMismatch * (float(trackAbs % 4096u) + x) * P;
    y -= 2.0f * P * pfloor((y + P) / (2.0f * P));
    return y;
}

// Extra head-to-tape spacing from tape defects (oxide pits and shedding, debris), um, at
// along-track position u (um from the track start) of track trackAbs, with the head centre
// y um off that track's centre. Defects live on the tape (cells of 400 um along x one pitch
// across), so a defect wider than a track shows in neighbouring fields at the same place,
// and every frame meets new tape.
PP_CONST float kVhsDefectCell = 400.0f;
PP_FN float VhsDefect(PP_BUF(VhsFrame) F, uint gen, uint trackAbs, float u, float y)
{
    const float P = F[0].pitch, W = F[0].headW;
    const float pCell = F[0].defectDensity * kVhsDefectCell * P * 1e-6f;
    if (!(pCell > 0.0f)) return 0.0f;
    const uint tape = VhsDeckSeed(F, gen, 4u);
    const int cu = int(pfloor(u / kVhsDefectCell));
    const int cv = int(pfloor(y / P + 0.5f));
    float d = 0.0f;
    for (int b = -1; b <= 1; ++b)
        for (int a = -1; a <= 1; ++a)
        {
            const int ca = cu + a;
            const uint tb = trackAbs + uint(cv + b);
            uint hh = StressHash(tape, uint(ca), tb, 0xDEFu);
            if (StressU01(hh) >= pCell) continue;
            hh = StressHash(hh); const float r0 = StressU01(hh);
            hh = StressHash(hh); const float r1 = StressU01(hh);
            hh = StressHash(hh); const float r2 = StressU01(hh);
            hh = StressHash(hh); const float r3 = StressU01(hh);
            hh = StressHash(hh); const float r4 = StressU01(hh);
            const float u0  = (float(ca) + r0) * kVhsDefectCell;
            const float len = 4.0f + 380.0f * r1 * r1 * r1;             // mostly short
            const float v0  = float(cv + b) * P + (r2 - 0.5f) * P;     // relative to this track
            const float wid = P * (0.25f + 1.6f * r3 * r3);
            const float dep = 0.15f + 2.5f * r4 * r4;
            const float du  = pfabs(u - u0) - 0.5f * len;
            const float fa  = du <= 0.0f ? 1.0f : pmaxf(0.0f, 1.0f - du / 4.0f);
            const float fv  = VhsOverlap(y - 0.5f * W, y + 0.5f * W, v0 - 0.5f * wid, v0 + 0.5f * wid) / W;
            d += dep * fa * fv;
        }
    return d;
}

// --------------------------------------------------------------------------
// Stage 0 (sample): camera -> Y/C, first generation. Display image R'G'B' -> Y, U, V (IRE).
// --------------------------------------------------------------------------
PP_FN float VhsRamp(float x, float width) { return pclamp(x / width + 0.5f, 0.0f, 1.0f); }

PP_FN float3 VhsTexel(PostImg img, int x, int y, int w, int h, float e)
{
    // One source pixel as video R'G'B' (see VhsFrame::inExp), clamped like a camera's white clip.
    float3 c = pmax(XYZ(ImgLoadClamped(img, x, y, w, h)), F3(0.0f));
    if (e != 1.0f) c = ppow(c, F3(e));
    return pclamp(c, 0.0f, 1.1f);
}
PP_FN float3 VhsImgRow(PostImg img, int w, int h, float xf, int y, float e)
{
    const float fx = pfloor(xf);
    const float t = xf - fx;
    const int x = int(fx);
    const float3 a = VhsTexel(img, x - 1, y, w, h, e);
    const float3 b = VhsTexel(img, x,     y, w, h, e);
    const float3 c = VhsTexel(img, x + 1, y, w, h, e);
    const float3 d = VhsTexel(img, x + 2, y, w, h, e);
    return 0.5f * (2.0f * b + (c - a) * t + (2.0f * a - 5.0f * b + 4.0f * c - d) * (t * t)
                   + (3.0f * b - a - 3.0f * c + d) * (t * t * t));
}
PP_FN float3 VhsImgAt(PostImg img, int w, int h, float xf, float yf, float e)
{
    const float fy = pfloor(yf);
    const float t = yf - fy;
    const int y = int(fy);
    return plerp(VhsImgRow(img, w, h, xf, y, e), VhsImgRow(img, w, h, xf, y + 1, e), t);
}

PP_FN void VhsSourceSample(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, PostImg img, int R, int i)
{
    const int f = R / F[0].L;
    const int l = F[0].lFirst + R % F[0].L;
    const float fi = float(i);
    // Sync (50 % of the falling edge at 0H; the next line's edge at the end of this row).
    const float syncEnv = pmaxf(VhsRamp(fi, 4.0f) * VhsRamp(F[0].syncEnd - fi, 4.0f),
                                VhsRamp(fi - float(F[0].N), 4.0f));
    float y = F[0].syncIre * syncEnv;
    // Burst.
    const float burstEnv = VhsRamp(fi - F[0].burstStart, 8.0f) * VhsRamp(F[0].burstEnd - fi, 8.0f);
    const float vs = VhsVSign(F, f, l);
    float u = 0.0f, v = 0.0f;
    if (F[0].palSwitch != 0u) { u = -0.70710678f * F[0].burstAmp * burstEnv; v = vs * 0.70710678f * F[0].burstAmp * burstEnv; }
    else                      { u = -F[0].burstAmp * burstEnv; }
    // Active picture: the interlaced frame line through a [1/4 1/2 1/4] vertical aperture.
    if (l >= F[0].lAct0 && l < F[0].lAct0 + F[0].nAct)
    {
        const float actEnv = VhsRamp(fi - F[0].actStart, 6.0f) * VhsRamp(F[0].actStart + F[0].actWidth - fi, 6.0f);
        if (actEnv > 0.0f)
        {
            const float fl = float(2 * (l - F[0].lAct0) + f);
            const float rowsPerLine = float(F[0].h) / float(2 * F[0].nAct);
            const float yc = (fl + 0.5f) * rowsPerLine - 0.5f;
            const float xc = (fi - F[0].actStart + 0.5f) / F[0].actWidth * float(F[0].w) - 0.5f;
            const float3 rgb = 0.25f * VhsImgAt(img, F[0].w, F[0].h, xc, yc - rowsPerLine, F[0].inExp)
                       + 0.5f  * VhsImgAt(img, F[0].w, F[0].h, xc, yc, F[0].inExp)
                       + 0.25f * VhsImgAt(img, F[0].w, F[0].h, xc, yc + rowsPerLine, F[0].inExp);
            const float Y = 0.299f * rgb.x + 0.587f * rgb.y + 0.114f * rgb.z;
            const float g = F[0].encGain;
            y += actEnv * (F[0].setup + g * Y);
            u += actEnv * g * 0.492f * (rgb.z - Y);
            v += actEnv * g * 0.877f * (rgb.x - Y) * vs;
        }
    }
    const int pos = R * F[0].N + i;
    V[VhsAt(F, kVhsSrcA + 0, pos)] = y;
    V[VhsAt(F, kVhsSrcA + 1, pos)] = u;
    V[VhsAt(F, kVhsSrcA + 2, pos)] = v;
}

// --------------------------------------------------------------------------
// Stage 1 (line): record electronics. Luma: LPF, non-linear emphasis, pre-emphasis shelf,
// clip; the FM cycles of the line (its phase is integrated along the track in stage 2).
// Chroma: band limit, burst emphasis. The input's H sync edge (the record AFC).
// --------------------------------------------------------------------------
PP_FN float VhsFmInc(PP_BUF(VhsFrame) F, float ire)   // cycles per sample
{
    return (F[0].fSync + (ire - F[0].syncIre) * F[0].fPerIre) / F[0].fs;
}

// Streaming H sync edge detector: the falling crossing of half the sync amplitude within
// +- kVhsSyncSearch samples of 0H. found/pos are updated in place.
PP_FN void VhsSyncEdge(PP_BUF(VhsFrame) F, int i, float prev, float cur, PP_INOUT(float) pos)
{
    const float th = 0.5f * F[0].syncIre;
    if (pos == kVhsNoSync && i > -kVhsSyncSearch && i <= kVhsSyncSearch && prev > th && cur <= th)
        pos = float(i - 1) + (prev - th) / (prev - cur);
}

PP_FN void VhsRecordLine(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int R, uint gen)
{
    const int src = (gen & 1u) != 0u ? kVhsSrcB : kVhsSrcA;
    const int N = F[0].N;
    VhsBqS l0 = VhsBqInit(F[0].recLuma0, VhsLoad(V, F, src, R, -kVhsPreroll));
    VhsBqS l1 = VhsBqInit(F[0].recLuma1, l0.y1);
    VhsBqS nh = VhsBqInit(F[0].nlHp, l1.y1);
    VhsBqS pe = VhsBqInit(F[0].preEmph, l1.y1);
    VhsBqS cu0 = VhsBqInit(F[0].recChroma0, VhsLoad(V, F, src + 1, R, -kVhsPreroll));
    VhsBqS cu1 = VhsBqInit(F[0].recChroma1, cu0.y1);
    VhsBqS cv0 = VhsBqInit(F[0].recChroma0, VhsLoad(V, F, src + 2, R, -kVhsPreroll));
    VhsBqS cv1 = VhsBqInit(F[0].recChroma1, cv0.y1);
    float env = 0.0f, sum = 0.0f, prevY = 0.0f, hs = kVhsNoSync;
    for (int i = -kVhsPreroll; i < N; ++i)
    {
        const float yin = VhsLoad(V, F, src, R, i);
        VhsSyncEdge(F, i, prevY, yin, hs);
        prevY = yin;
        // Luma: LPF, non-linear emphasis (small HF detail boosted more than large edges),
        // linear pre-emphasis, clip (the emphasised overshoots are cut: irreversible).
        const float yl = VhsBqRun(F[0].recLuma1, l1, VhsBqRun(F[0].recLuma0, l0, yin));
        const float hf = VhsBqRun(F[0].nlHp, nh, yl);
        env = F[0].nlEnvA * env + (1.0f - F[0].nlEnvA) * pfabs(hf);
        const float yn = yl + F[0].nlAmount * hf / (1.0f + env / F[0].nlKnee);
        const float ye = pclamp(VhsBqRun(F[0].preEmph, pe, yn), F[0].darkClip, F[0].whiteClip);
        // Chroma band limit; NTSC records the burst 6 dB up.
        const float fi = float(i);
        const float h0 = hs == kVhsNoSync ? 0.0f : hs;
        const float gate = (fi >= h0 + F[0].burstStart - 8.0f && fi < h0 + F[0].burstEnd + 8.0f) ? F[0].burstEmph : 1.0f;
        const float u = VhsBqRun(F[0].recChroma1, cu1, VhsBqRun(F[0].recChroma0, cu0, VhsLoad(V, F, src + 1, R, i))) * gate;
        const float v = VhsBqRun(F[0].recChroma1, cv1, VhsBqRun(F[0].recChroma0, cv0, VhsLoad(V, F, src + 2, R, i))) * gate;
        if (i >= 0)
        {
            const int pos = R * N + i;
            V[VhsAt(F, kVhsEmph, pos)] = ye;
            V[VhsAt(F, kVhsChU, pos)] = u;
            V[VhsAt(F, kVhsChV, pos)] = v;
            sum += VhsFmInc(F, ye);
            sum -= pfloor(sum);
        }
    }
    V[VhsLineAt(F, kVhsLSum, R)] = sum;
    V[VhsLineAt(F, kVhsHsIn, R)] = hs;
}

// --------------------------------------------------------------------------
// Stage 2 (field): the FM modulator runs free along the whole track (phase continuous:
// prefix sum of the line cycle counts), the record AFC follows the input's line timing,
// and the servo state of every row (read offsets, tracking) for the playback stages.
// --------------------------------------------------------------------------
PP_FN void VhsRecLoops(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int f, uint gen)
{
    const int L = F[0].L;
    const uint fieldAbs = VhsFieldAbs(F, f);
    float ph = StressU01(StressHash(VhsDeckSeed(F, gen, 5u), fieldAbs, 0u, 0u));
    float afc = 0.0f;
    bool started = false;
    for (int r = 0; r < L; ++r)
    {
        const int R = f * L + r;
        V[VhsLineAt(F, kVhsPh0, R)] = ph;
        ph += V[VhsLineAt(F, kVhsLSum, R)];
        ph -= pfloor(ph);
        const float hs = V[VhsLineAt(F, kVhsHsIn, R)];
        if (hs != kVhsNoSync)
        {
            if (!started) { afc = hs; started = true; }
            else afc += F[0].afcK * (hs - afc);
        }
        V[VhsLineAt(F, kVhsAfcIn, R)] = afc;
        const int l = F[0].lFirst + r;
        const int sw = l >= F[0].lSwitch ? 1 : 0;
        V[VhsLineAt(F, kVhsOff0, R)] = VhsReadOffset(F, gen, fieldAbs, float(l), sw);
        V[VhsLineAt(F, kVhsOff1, R)] = VhsReadOffset(F, gen, fieldAbs, float(l + 1), sw);
        V[VhsLineAt(F, kVhsTrk0, R)] = VhsTracking(F, gen, fieldAbs, float(l), sw);
        V[VhsLineAt(F, kVhsTrk1, R)] = VhsTracking(F, gen, fieldAbs, float(l + 1), sw);
    }
}

// --------------------------------------------------------------------------
// Stage 3 (line): FM + colour-under -> tape. The FM is high-passed (clearing the
// colour-under band), the chroma heterodyned to the colour-under carrier (40 fH, PAL
// 40.125 fH) with its per-head phase rotation, locked to the input line timing; the sum
// saturates the tape (the FM is the bias of the colour-under; intermodulation emerges).
// Tape noise (the medium's own, fixed to the tape position) is part of the track: it is
// read through the same spacing and azimuth losses as the signal, so a clogged or lifted
// head loses the tape noise along with the signal and plays snow (its own preamp noise).
// Its amplitude is set for a head covering a full track: signal ~ covered width, noise ~
// sqrt(width), so narrower tracks (LP / EP) are noisier.
// --------------------------------------------------------------------------
PP_FN float VhsCuPhase(PP_BUF(VhsFrame) F, int l, float i, float afc, uint head)
{
    return F[0].fcuPerLine * float(l) + (i - afc) * F[0].fcuPerLine / float(F[0].N) + VhsRot(F, head) * float(l);
}

PP_CONST int kVhsFmPreroll = 64;
PP_FN void VhsSynthLine(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int R, uint gen)
{
    const int N = F[0].N;
    const int f = R / F[0].L;
    const int l = F[0].lFirst + R % F[0].L;
    const int sw = l >= F[0].lSwitch ? 1 : 0;
    const uint fieldAbs = VhsFieldAbs(F, f);
    const uint head = VhsHead(fieldAbs, sw);
    const float afc = V[VhsLineAt(F, kVhsAfcIn, R)];
    const uint tape = VhsDeckSeed(F, gen, 6u);
    const int tp0 = int(VhsTrackLine(F, float(l), sw) * float(N));
    const float tapeK = F[0].tapeNoise * psqrt(F[0].wRef / F[0].pitch);
    // Phase at the start of the pre-roll: back from this line's start phase.
    float ph = V[VhsLineAt(F, kVhsPh0, R)];
    const int field0 = f * F[0].L * N;
    const int p0 = pmax(R * N - kVhsFmPreroll, field0);
    for (int p = p0; p < R * N; ++p)
        ph -= VhsFmInc(F, V[VhsAt(F, kVhsEmph, p)]);
    ph -= pfloor(ph);
    VhsBqS hp = VhsBqInit(F[0].fmHp, 0.0f);
    for (int p = p0; p < R * N + N; ++p)
    {
        const float inc = VhsFmInc(F, V[VhsAt(F, kVhsEmph, p)]);
        const float fm = VhsBqRun(F[0].fmHp, hp, VhsSinCycles(ph + 0.5f * inc));
        ph += inc;
        ph -= pfloor(ph);
        if (p < R * N) continue;
        const int i = p - R * N;
        const float th = VhsCuPhase(F, l, float(i), afc, head);
        const float cu = F[0].cuGain * (V[VhsAt(F, kVhsChU, p)] * VhsCosCycles(th) - V[VhsAt(F, kVhsChV, p)] * VhsSinCycles(th));
        V[VhsAt(F, kVhsRec, p)] = VhsTanh(F[0].writeK * (fm + cu)) / F[0].writeK
                                + tapeK * VhsGauss(StressHash(tape, fieldAbs + uint(sw), uint(tp0 + i + 65536), 0x7A9u));
    }
}

#endif // POST_VHS_RECORD_HLSLI
