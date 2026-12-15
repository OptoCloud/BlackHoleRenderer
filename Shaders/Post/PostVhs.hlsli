// Post/PostVhs.hlsli - the VHS record/playback chain, simulated as signals, once for
// C++ (CpuPostProcessBackend, the reference) and HLSL (Post/PostVhs.hlsl, the GPU chain).
// Included by PostShared.hlsli; same common-subset rules (PostCompat.hlsli). Pure ASCII.
//
// RULE: no artifact is drawn. Every visible defect comes from a simulated
// cause; What is simulated, in order:
//   1. camera -> Y/C: the display image (R'G'B') becomes Y (IRE, with sync, setup, blanking)
//      and baseband chroma U + iV (burst on the back porch; PAL V switch). The interlaced
//      raster samples the image through a vertical aperture (camera / telecine vertical MTF).
//   2. record electronics, per line: luma LPF, non-linear emphasis, linear pre-emphasis
//      shelf, white/dark clip, FM modulator (phase continuous along the whole track),
//      HPF that clears the colour-under band; chroma band limit, burst emphasis (NTSC),
//      heterodyne to the colour-under carrier with the per-head phase rotation, locked to
//      the input's H sync; FM + colour-under through the saturating tape write.
//   3. tape and heads: per sample, the head response (gap loss, Wallace spacing loss with
//      the head's wear and oxide/debris defects at that tape position), the neighbour
//      tracks read through the azimuth loss, the playback head's lateral position
//      (tracking) setting how much of each track it covers, tape and head noise.
//   4. playback: the time base of both decks (drum jitter, eccentricity, tension skew,
//      head mounting offsets) as a warped read of the track; the head switch near the
//      bottom of the field moves the read to the next track and the other head; RF
//      filters and peaking EQ, limiter + quadrature FM demodulator (clicks emerge at low
//      C/N), post-demod LPF, de-emphasis (linear and non-linear), dropout compensator
//      (envelope detector + 1H substitution), detail enhancer; colour-under extraction,
//      up-conversion with an AFC locked to the played-back H sync and an APC/ACC on the
//      burst, 1H (NTSC) / 2H (PAL) comb that cancels the adjacent-track crosstalk.
//   5. generations: each dub re-records the previous playback output (time base errors,
//      noise and all) with its own decks and tape.
//   6. display: the TV's H PLL (or a line TBC) finds each line start from the sync; the
//      lines are sampled there, the PAL TV averages chroma over two lines, Y/C -> R'G'B',
//      the interlaced frame is resampled to the image.
//
// Work layout: one float buffer of kVhsPlanes planes, each 2 fields x L rows x N samples
// (rows = field lines lFirst .. lFirst + L - 1, contiguous so a filter can run on past the
// end of a line into the next), then kVhsLineArrays per-row scalars. Stages run as one of
// five thread shapes (sample, line, field, column, pixel); the CPU backend loops the same
// functions on its thread pool, the GPU dispatches them. Everything is a pure function of
// (settings, frame index, seed): a frame graded alone equals that frame in a sequence.

#ifndef POST_VHS_HLSLI
#define POST_VHS_HLSLI

// --------------------------------------------------------------------------
// Constants
// --------------------------------------------------------------------------
PP_CONST int kVhsTapsHalf      = 15;   // head response FIR: 2 * 15 + 1 taps, symmetric
PP_CONST int kVhsTapsStride    = 16;   // coefficients stored per table level
PP_CONST int kVhsSpacingLevels = 12;   // head response at spacing levels 0 .. dMax (sqrt spaced)
PP_CONST int kVhsAzimuthLevels = 8;    // neighbour pickup at overlap widths 0 .. head width
PP_CONST int kVhsHilbertTaps   = 12;   // Hilbert FIR: odd offsets 1, 3, .., 23
PP_CONST int kVhsPreroll       = 192;  // samples of the previous line that warm a line's filters
PP_CONST int kVhsSyncSearch    = 64;   // H sync edge search window, +- samples around 0H

// Planes (floats each: planeSize).
PP_CONST int kVhsSrcA = 0;   // Y, U, V: record input / playback output, ping-pong A
PP_CONST int kVhsSrcB = 3;   // ping-pong B
PP_CONST int kVhsEmph = 6;   // record: emphasised, clipped luma | playback: filtered RF
PP_CONST int kVhsChU  = 7;   // record: band-limited chroma | playback: up-converted chroma
PP_CONST int kVhsChV  = 8;
PP_CONST int kVhsRec  = 9;   // the recorded RF (tape magnetisation), record time base
PP_CONST int kVhsHO   = 10;  // own track through the playing head | playback: demod (IRE)
PP_CONST int kVhsHN   = 11;  // neighbour tracks through the head | playback: RF amplitude
PP_CONST int kVhsRf   = 12;  // read RF, playback time base | playback: DOC luma
PP_CONST int kVhsCu   = 13;  // colour-under band of the read RF
PP_CONST int kVhsY    = 14;  // demodulated, de-emphasised luma (IRE)
PP_CONST int kVhsDo   = 15;  // dropout compensator active (0 / 1)
PP_CONST int kVhsPlanes = 16;

// Per-row arrays (2 L floats each) after the planes.
PP_CONST int kVhsLSum  = 0;   // record: FM cycles in the line (fraction)
PP_CONST int kVhsPh0   = 1;   // record: FM phase at the line start
PP_CONST int kVhsHsIn  = 2;   // record: input H sync edge (samples from 0H)
PP_CONST int kVhsAfcIn = 3;   // record: colour-under AFC (input line timing)
PP_CONST int kVhsOff0  = 4;   // playback read offset at the line start, samples
PP_CONST int kVhsOff1  = 5;   // and at its end
PP_CONST int kVhsTrk0  = 6;   // playing head off the track centre at the line start, um
PP_CONST int kVhsTrk1  = 7;
PP_CONST int kVhsHs    = 8;   // playback H sync edge (kVhsNoSync: not found)
PP_CONST int kVhsAfc   = 9;   // playback colour-under AFC
PP_CONST int kVhsDisp  = 10;  // display line start (TV H PLL or line TBC)
PP_CONST int kVhsBu    = 11;  // burst, de-rotated colour-under (mean over the gate)
PP_CONST int kVhsBv    = 12;
PP_CONST int kVhsCg    = 13;  // ACC gain (0: colour killer)
PP_CONST int kVhsCr    = 14;  // APC correction (unit complex)
PP_CONST int kVhsCi    = 15;
PP_CONST int kVhsLineArrays = 16;

PP_CONST float kVhsNoSync = -1.0e6f;

// Stages, in run order (the GPU shader switches on these).
PP_CONST uint kVhsStSource   = 0u;   // sample  image -> Y/C (first generation only)
PP_CONST uint kVhsStRecord   = 1u;   // line    record luma/chroma electronics
PP_CONST uint kVhsStRecLoops = 2u;   // field   FM phase along the track, record AFC, servo
PP_CONST uint kVhsStSynth    = 3u;   // line    FM + colour-under -> tape
PP_CONST uint kVhsStHead     = 4u;   // sample  head response, defects, neighbour pickup
PP_CONST uint kVhsStRead     = 5u;   // sample  time-base warped read + noise
PP_CONST uint kVhsStRfFilter = 6u;   // line    RF filters, colour-under extraction
PP_CONST uint kVhsStDemod    = 7u;   // sample  limiter + quadrature FM demodulator
PP_CONST uint kVhsStLuma     = 8u;   // line    post-demod LPF, de-emphasis, envelope, sync
PP_CONST uint kVhsStLoops    = 9u;   // field   AFC, display H PLL
PP_CONST uint kVhsStChroma   = 10u;  // line    colour-under up-conversion, burst
PP_CONST uint kVhsStLoops2   = 11u;  // field   APC, ACC, killer
PP_CONST uint kVhsStDoc      = 12u;  // column  dropout compensator (1H substitution)
PP_CONST uint kVhsStOut      = 13u;  // sample  detail enhancer, comb, playback output
PP_CONST uint kVhsStDisplay  = 14u;  // pixel   display decode -> image
PP_CONST uint kVhsStageCount = 15u;

// --------------------------------------------------------------------------
// Per-frame block (host-built by BuildVhsFrame, uploaded as one structured buffer element).
// 4-byte scalars and arrays only, so C++ and the DX structured layout agree.
// --------------------------------------------------------------------------
struct VhsBq   // one biquad section (Direct Form I), a0 = 1
{
    float b0;
    float b1;
    float b2;
    float a1;
    float a2;
};

struct VhsFrame
{
    // Raster and work buffer
    int   N;              // samples per line (8 fsc)
    int   L;              // simulated rows per field
    int   lFirst;         // field line of row 0 (negative: the tail of the previous field)
    int   lAct0;          // first active field line
    int   nAct;           // active lines per field
    int   lSwitch;        // head switch: field lines >= lSwitch are read from the next track
    int   w;              // image size
    int   h;
    uint  planeSize;      // floats per plane (2 L N)
    uint  lineBase;       // offset of the per-row arrays
    uint  format;         // 0 NTSC, 1 PAL
    uint  gens;           // tape generations (1 = the original)
    uint  tbc;            // display: 0 TV H PLL, 1 line TBC
    uint  frameIndex;
    uint  seed;
    uint  halfLines;      // half lines per field (525 NTSC, 625 PAL)
    float fs;             // sample rate, Hz
    float linesPerField;  // 262.5 / 312.5
    float actStart;       // active video window, samples from 0H
    float actWidth;
    float syncEnd;        // end of the sync tip
    float burstStart;     // burst gate
    float burstEnd;
    // Levels, IRE
    float setup;          // black (NTSC 7.5)
    float syncIre;        // sync tip
    float burstAmp;       // burst amplitude
    float burstEmph;      // record burst emphasis (NTSC x2)
    uint  palSwitch;      // PAL V switch
    // Record electronics
    VhsBq recLuma0;       // luma LPF (4th order)
    VhsBq recLuma1;
    VhsBq nlHp;           // non-linear emphasis: HF band
    float nlEnvA;         // its envelope follower
    float nlAmount;       // max extra HF gain for small detail
    float nlKnee;         // IRE
    VhsBq preEmph;        // linear pre-emphasis shelf (x5 above ~600 kHz)
    float whiteClip;
    float darkClip;
    float fSync;          // FM carrier at the sync tip, Hz
    float fPerIre;        // deviation, Hz per IRE
    VhsBq recChroma0;     // chroma band limit (the record chroma BPF, at baseband)
    VhsBq recChroma1;
    VhsBq fmHp;           // clears the colour-under band under the FM signal
    float fcuPerLine;     // colour-under cycles per line (40, PAL 40.125)
    float rot0;           // colour-under phase rotation per line, cycles: head 0
    float rot1;           // head 1
    float cuGain;         // colour-under level per IRE of chroma (FM carrier = 1)
    float writeK;         // tape write saturation drive
    // Tape and heads
    float umPerSample;    // along-track length of one sample, um
    float pitch;          // track pitch, um
    float headW;          // playing head width, um
    float wRef;           // width that gives amplitude 1 (the SP track)
    float dHead0;         // head-to-tape spacing, um (wear, clog): head 0
    float dHead1;
    float dMax;           // spacing table range, um
    float defectDensity;  // oxide / debris defects per mm^2 of tape
    float spacing[192];   // kVhsSpacingLevels x kVhsTapsStride: own track response
    float neighbour[1536]; // kVhsSpacingLevels x kVhsAzimuthLevels x kVhsTapsStride: neighbour
                           // pickup (overlap width, azimuth loss) through the head's spacing
    // Servo and time base (samples; tracking in um)
    float jitHf;          // drum speed jitter, knots every 8 lines
    float jitLf;          // slow drum wander, knots every 40 lines
    float ecc;            // drum eccentricity, once per revolution
    float skew;           // record / play tension mismatch: timing error per sample of track
    float headOffPlay;    // head 1 mounting error of the playing deck
    float headOffRec;     // and of the recording deck
    float jitRecScale;    // record deck jitter relative to the playing deck
    float trackOffset;    // tracking control, um
    float trackCurv;      // track curvature mismatch (record vs play guides), um
    float trackFlutter;   // capstan flutter, um
    float speedMismatch;  // tape speed mismatch, pitches per field
    // Noise (RF, relative to the recorded carrier)
    float tapeNoise;
    float headNoise;
    // Playback electronics
    VhsBq rfHp0;          // playback FM high-pass, 4th order (two sections)
    VhsBq rfHp1;
    VhsBq rfLp;
    VhsBq rfEq;           // playback EQ peaking (head HF loss)
    VhsBq cuLp0;          // colour-under extraction
    VhsBq cuLp1;
    float hilbert[12];    // quadrature FIR, odd offsets
    VhsBq demodLp0;       // post-demodulation LPF
    VhsBq demodLp1;
    VhsBq deEmph;         // linear de-emphasis shelf
    float envA;           // RF envelope detector
    float docOn;          // dropout compensator on below this envelope
    float docOff;         // and off above this
    VhsBq upLp0;          // chroma after up-conversion
    VhsBq upLp1;
    float afcK;           // colour-under AFC loop gain per line
    float apcK;           // burst phase loop
    float accK;           // burst amplitude loop
    float killer;         // colour killer below this burst level (colour-under units)
    int   combLines;      // playback comb: 1 (NTSC) or 2 (PAL)
    float sharp;          // detail enhancer gain
    int   sharpD;         // its transversal tap distance, samples
    float coring;         // its coring, IRE
    float pllA;           // TV H PLL: phase gain
    float pllB;           // and frequency gain
    float encGain;        // IRE per unit of R'G'B' (100 - setup)
    float chromaLag;      // chroma path delay minus luma path delay, whole samples (the
                          // deck's luma delay line matches it; the burst gate is timed with it)
    float lumaLat;        // luma path delay, whole samples: the output is written this much
                          // earlier, so the next generation's time origin is its sync again
    float inExp;          // the chain works on video R'G'B' (gamma 2.2): it reads image^inExp
                          // and writes back result^(1/inExp). inExp = (the grade's gamma) / 2.2,
                          // so 1 (skipped) for an encoded image and 1/2.2 for a linear one.
};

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

// --------------------------------------------------------------------------
// Stage 4 (sample, record time base): the signal the playing head picks up at this point
// of the track. Own track: gap loss and Wallace spacing loss exp(-2 pi d / lambda) with
// the head's spacing (wear, clog) plus tape defects here. Neighbour tracks (the other
// azimuth): their overlap with the head width times the azimuth loss of that width, read
// through the same spacing (a lifted or clogged head loses its neighbours as well as its
// own track); both neighbours carry the other field's signal at the same place along the
// track.
// --------------------------------------------------------------------------
PP_FN void VhsHeadSample(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int R, int i, uint gen)
{
    const int N = F[0].N, L = F[0].L;
    const int f = R / L, r = R % L;
    const int l = F[0].lFirst + r;
    const int sw = l >= F[0].lSwitch ? 1 : 0;
    const uint fieldAbs = VhsFieldAbs(F, f);
    const uint head = VhsHead(fieldAbs, sw);
    const float t = float(i) / float(N);
    const float y = plerp(V[VhsLineAt(F, kVhsTrk0, R)], V[VhsLineAt(F, kVhsTrk1, R)], t);
    const float u = (VhsTrackLine(F, float(l), sw) * float(N) + float(i)) * F[0].umPerSample;
    const float d = (head == 0u ? F[0].dHead0 : F[0].dHead1) + VhsDefect(F, gen, fieldAbs + uint(sw), u, y);
    // Spacing table level (sqrt spaced), interpolated.
    const float ks = psqrt(pclamp(d / F[0].dMax, 0.0f, 1.0f)) * float(kVhsSpacingLevels - 1);
    const int k0 = pmin(int(ks), kVhsSpacingLevels - 2);
    const float tk = ks - float(k0);
    // Neighbour overlaps.
    const float P = F[0].pitch, W = F[0].headW;
    const float ovR = VhsOverlap(y - 0.5f * W, y + 0.5f * W, 0.5f * P, 1.5f * P);
    const float ovL = VhsOverlap(y - 0.5f * W, y + 0.5f * W, -1.5f * P, -0.5f * P);
    const float kr = pclamp(ovR / W, 0.0f, 1.0f) * float(kVhsAzimuthLevels - 1);
    const float kl = pclamp(ovL / W, 0.0f, 1.0f) * float(kVhsAzimuthLevels - 1);
    const int r0 = pmin(int(kr), kVhsAzimuthLevels - 2), q0 = pmin(int(kl), kVhsAzimuthLevels - 2);
    const float tr = kr - float(r0), tq = kl - float(q0);
    // Neighbour table rows (spacing level k, overlap level m) -> first tap.
    const int nk0 = k0 * kVhsAzimuthLevels * kVhsTapsStride, nk1 = nk0 + kVhsAzimuthLevels * kVhsTapsStride;
    const int pos = R * N + i;
    const int other = (1 - f) * L + r;
    const int posN = other * N + i;
    float own = 0.0f, nb = 0.0f;
    for (int j = -kVhsTapsHalf; j <= kVhsTapsHalf; ++j)
    {
        const int a = j < 0 ? -j : j;
        const float cs = plerp(F[0].spacing[k0 * kVhsTapsStride + a], F[0].spacing[(k0 + 1) * kVhsTapsStride + a], tk);
        const int r0a = r0 * kVhsTapsStride + a, q0a = q0 * kVhsTapsStride + a;
        const float c0 = plerp(F[0].neighbour[nk0 + r0a], F[0].neighbour[nk0 + r0a + kVhsTapsStride], tr)
                       + plerp(F[0].neighbour[nk0 + q0a], F[0].neighbour[nk0 + q0a + kVhsTapsStride], tq);
        const float c1 = plerp(F[0].neighbour[nk1 + r0a], F[0].neighbour[nk1 + r0a + kVhsTapsStride], tr)
                       + plerp(F[0].neighbour[nk1 + q0a], F[0].neighbour[nk1 + q0a + kVhsTapsStride], tq);
        const float ca = plerp(c0, c1, tk);
        own += cs * V[VhsAt(F, kVhsRec, VhsClampPos(F, R, pos + j))];
        nb  += ca * V[VhsAt(F, kVhsRec, VhsClampPos(F, other, posN + j))];
    }
    V[VhsAt(F, kVhsHO, pos)] = own;
    V[VhsAt(F, kVhsHN, pos)] = nb;
}

// --------------------------------------------------------------------------
// Stage 5 (sample, playback time base): the head reads the track where the two decks'
// time bases put it (a warped read), scaled by how much of its own track it covers, plus
// the neighbours (the tape noise is on the tracks: stage 3) and head / preamp noise.
// --------------------------------------------------------------------------
PP_FN void VhsReadSample(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int R, int i, uint gen)
{
    const int N = F[0].N, L = F[0].L;
    const int f = R / L, r = R % L;
    const int l = F[0].lFirst + r;
    const int sw = l >= F[0].lSwitch ? 1 : 0;
    const uint fieldAbs = VhsFieldAbs(F, f);
    const float t = float(i) / float(N);
    const float off = plerp(V[VhsLineAt(F, kVhsOff0, R)], V[VhsLineAt(F, kVhsOff1, R)], t);
    const float y = plerp(V[VhsLineAt(F, kVhsTrk0, R)], V[VhsLineAt(F, kVhsTrk1, R)], t);
    const float spos = float(R * N + i) + off;
    const float P = F[0].pitch, W = F[0].headW;
    // Own track, plus tracks n+-2: they have the head's own azimuth, so they play through the
    // spacing loss alone, and a head wider than the pitch (LP/EP) reaches them once it
    // mistracks by (3P - W) / 2. They hold the same-parity field of the neighbouring frame;
    // the frame is a still, so that is the own field's signal (summed in phase: the
    // aligned-recording limit).
    const float ovO = VhsOverlap(y - 0.5f * W, y + 0.5f * W, -0.5f * P, 0.5f * P)
                    + VhsOverlap(y - 0.5f * W, y + 0.5f * W, 1.5f * P, 2.5f * P)
                    + VhsOverlap(y - 0.5f * W, y + 0.5f * W, -2.5f * P, -1.5f * P);
    float rf = ovO / F[0].wRef * VhsReadCubic(V, F, kVhsHO, f, spos) + VhsReadCubic(V, F, kVhsHN, f, spos);
    rf += F[0].headNoise * VhsGauss(StressHash(VhsDeckSeed(F, gen, 7u), fieldAbs, uint(R * N + i), 0x4EAu));
    V[VhsAt(F, kVhsRf, R * N + i)] = rf;
}

// --------------------------------------------------------------------------
// Stage 6 (line): playback RF electronics: band-pass (the colour-under and Hi-Fi band
// below, the head's top end above) with the peaking EQ; the colour-under LPF.
// --------------------------------------------------------------------------
PP_FN void VhsRfFilterLine(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int R)
{
    const int N = F[0].N;
    VhsBqS hp0 = VhsBqInit(F[0].rfHp0, 0.0f);
    VhsBqS hp1 = VhsBqInit(F[0].rfHp1, 0.0f);
    VhsBqS lp = VhsBqInit(F[0].rfLp, 0.0f);
    VhsBqS eq = VhsBqInit(F[0].rfEq, 0.0f);
    VhsBqS c0 = VhsBqInit(F[0].cuLp0, 0.0f);
    VhsBqS c1 = VhsBqInit(F[0].cuLp1, 0.0f);
    for (int i = -kVhsPreroll; i < N; ++i)
    {
        const float x = VhsLoad(V, F, kVhsRf, R, i);
        const float fm = VhsBqRun(F[0].rfEq, eq, VhsBqRun(F[0].rfLp, lp, VhsBqRun(F[0].rfHp1, hp1, VhsBqRun(F[0].rfHp0, hp0, x))));
        const float cu = VhsBqRun(F[0].cuLp1, c1, VhsBqRun(F[0].cuLp0, c0, x));
        if (i >= 0)
        {
            V[VhsAt(F, kVhsEmph, R * N + i)] = fm;
            V[VhsAt(F, kVhsCu, R * N + i)] = cu;
        }
    }
}

// --------------------------------------------------------------------------
// Stage 7 (sample): limiter + quadrature FM demodulator. The analytic signal from a
// Hilbert FIR; the instantaneous frequency from the phase step between samples (the
// limiter is the normalisation implicit in the phase). When noise or a dropout brings the
// carrier near the origin the phase slips 2 pi: a click, white or black, with no special
// case anywhere.
// --------------------------------------------------------------------------
PP_FN float2 VhsAnalytic(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int R, int pos)
{
    float q = 0.0f;
    for (int k = 0; k < kVhsHilbertTaps; ++k)
    {
        const int o = 2 * k + 1;
        q += F[0].hilbert[k] * (V[VhsAt(F, kVhsEmph, VhsClampPos(F, R, pos - o))] - V[VhsAt(F, kVhsEmph, VhsClampPos(F, R, pos + o))]);
    }
    return float2(V[VhsAt(F, kVhsEmph, VhsClampPos(F, R, pos))], q);
}

PP_FN void VhsDemodSample(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int R, int i)
{
    const int pos = R * F[0].N + i;
    const float2 z1 = VhsAnalytic(V, F, R, pos);
    const float2 z0 = VhsAnalytic(V, F, R, pos - 1);
    // z1 * conj(z0)
    const float re = z1.x * z0.x + z1.y * z0.y;
    const float im = z1.y * z0.x - z1.x * z0.y;
    const float hz = VhsAtan2(im, re) * (1.0f / 6.28318530718f) * F[0].fs;
    V[VhsAt(F, kVhsHO, pos)] = F[0].syncIre + (hz - F[0].fSync) / F[0].fPerIre;
    V[VhsAt(F, kVhsHN, pos)] = psqrt(z1.x * z1.x + z1.y * z1.y);
}

// --------------------------------------------------------------------------
// Stage 8 (line): post-demodulation LPF, linear de-emphasis, non-linear de-emphasis (the
// expander that undoes the record compressor and so lowers small HF noise), the RF
// envelope detector that keys the dropout compensator (with hysteresis), and the H sync
// edge of the played-back luma.
// --------------------------------------------------------------------------
PP_FN void VhsLumaLine(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int R)
{
    const int N = F[0].N;
    const float x0 = VhsLoad(V, F, kVhsHO, R, -kVhsPreroll);
    VhsBqS d0 = VhsBqInit(F[0].demodLp0, x0);
    VhsBqS d1 = VhsBqInit(F[0].demodLp1, d0.y1);
    VhsBqS de = VhsBqInit(F[0].deEmph, d1.y1);
    VhsBqS nh = VhsBqInit(F[0].nlHp, de.y1);
    float env = 0.0f, envRf = VhsLoad(V, F, kVhsHN, R, -kVhsPreroll);
    float dout = 0.0f, prevY = 0.0f, hs = kVhsNoSync;
    for (int i = -kVhsPreroll; i < N; ++i)
    {
        const float x = VhsLoad(V, F, kVhsHO, R, i);
        const float yd = VhsBqRun(F[0].deEmph, de, VhsBqRun(F[0].demodLp1, d1, VhsBqRun(F[0].demodLp0, d0, x)));
        const float hf = VhsBqRun(F[0].nlHp, nh, yd);
        env = F[0].nlEnvA * env + (1.0f - F[0].nlEnvA) * pfabs(hf);
        const float g = F[0].nlAmount / (1.0f + env / F[0].nlKnee);
        const float y = yd - hf * g / (1.0f + g);
        envRf = F[0].envA * envRf + (1.0f - F[0].envA) * VhsLoad(V, F, kVhsHN, R, i);
        if (dout == 0.0f && envRf < F[0].docOn) dout = 1.0f;
        else if (dout != 0.0f && envRf > F[0].docOff) dout = 0.0f;
        VhsSyncEdge(F, i, prevY, y, hs);
        prevY = y;
        if (i >= 0)
        {
            V[VhsAt(F, kVhsY, R * N + i)] = y;
            V[VhsAt(F, kVhsDo, R * N + i)] = dout;
        }
    }
    V[VhsLineAt(F, kVhsHs, R)] = hs;
}

// --------------------------------------------------------------------------
// Stage 9 (field): the deck's colour-under AFC (fast, follows the played-back H sync) and
// the display's H PLL (a slow second-order flywheel: line-to-line jitter passes into the
// picture, a timing step is followed by a bend over the next lines). The PLL enters the
// field locked to the previous head, so the step where this head took over shows.
// Line TBC: every line starts at its own measured sync.
// --------------------------------------------------------------------------
PP_FN void VhsLoops(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int f, uint gen)
{
    const int L = F[0].L;
    const int R0 = f * L;
    const uint fieldAbs = VhsFieldAbs(F, f);
    // Anchor: the first measured line, moved back by the step between the previous head at
    // its switch and this head at row 0.
    float hs0 = 0.0f;
    for (int r = 0; r < L; ++r)
    {
        const float hs = V[VhsLineAt(F, kVhsHs, R0 + r)];
        if (hs != kVhsNoSync) { hs0 = hs; break; }
    }
    // The sync position moves opposite to the read offset: hs ~ delay - offset.
    const float offOld = VhsReadOffset(F, gen, fieldAbs - 1u, float(F[0].lSwitch), 0);   // previous head at its switch
    float theta = hs0 + (V[VhsLineAt(F, kVhsOff0, R0)] - offOld);
    float omega = 0.0f, afc = hs0, disp = hs0;
    for (int r = 0; r < L; ++r)
    {
        const int R = R0 + r;
        const float hs = V[VhsLineAt(F, kVhsHs, R)];
        const bool ok = hs != kVhsNoSync;
        if (ok) afc += F[0].afcK * (hs - afc);
        const float pred = theta + omega;
        if (ok)
        {
            const float e = hs - pred;
            theta = pred + F[0].pllA * e;
            omega += F[0].pllB * e;
        }
        else theta = pred;
        if (F[0].tbc != 0u) { if (ok) disp = hs; }
        else disp = theta;
        V[VhsLineAt(F, kVhsAfc, R)] = afc;
        V[VhsLineAt(F, kVhsDisp, R)] = disp;
    }
}

// --------------------------------------------------------------------------
// Stage 10 (line): colour-under up-conversion. The converter carrier is built from the
// played-back H sync (the AFC) with the playing head's phase rotation, so the tape's time
// base error largely cancels in the chroma (VHS hue is stable while luma jitters); what
// the AFC cannot follow inside a line stays as hue error. Then the chroma LPF and the
// burst measurement for the APC / ACC.
// --------------------------------------------------------------------------
PP_FN void VhsChromaLine(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int R)
{
    const int N = F[0].N;
    const int f = R / F[0].L;
    const int l = F[0].lFirst + R % F[0].L;
    const uint head = VhsHead(VhsFieldAbs(F, f), l >= F[0].lSwitch ? 1 : 0);
    const float afc = V[VhsLineAt(F, kVhsAfc, R)];
    VhsBqS u0 = VhsBqInit(F[0].upLp0, 0.0f);
    VhsBqS u1 = VhsBqInit(F[0].upLp1, 0.0f);
    VhsBqS v0 = VhsBqInit(F[0].upLp0, 0.0f);
    VhsBqS v1 = VhsBqInit(F[0].upLp1, 0.0f);
    float bu = 0.0f, bv = 0.0f, bn = 0.0f;
    for (int i = -kVhsPreroll; i < N; ++i)
    {
        const float cu = VhsLoad(V, F, kVhsCu, R, i);
        const float th = VhsCuPhase(F, l, float(i), afc, head);
        const float u = VhsBqRun(F[0].upLp1, u1, VhsBqRun(F[0].upLp0, u0, 2.0f * cu * VhsCosCycles(th)));
        const float v = VhsBqRun(F[0].upLp1, v1, VhsBqRun(F[0].upLp0, v0, -2.0f * cu * VhsSinCycles(th)));
        if (i >= 0)
        {
            V[VhsAt(F, kVhsChU, R * N + i)] = u;
            V[VhsAt(F, kVhsChV, R * N + i)] = v;
            const float fi = float(i);
            const float g0 = afc + F[0].chromaLag;
            if (fi >= g0 + F[0].burstStart + 6.0f && fi < g0 + F[0].burstEnd - 6.0f) { bu += u; bv += v; bn += 1.0f; }
        }
    }
    V[VhsLineAt(F, kVhsBu, R)] = bn > 0.0f ? bu / bn : 0.0f;
    V[VhsLineAt(F, kVhsBv, R)] = bn > 0.0f ? bv / bn : 0.0f;
}

// --------------------------------------------------------------------------
// Stage 11 (field): APC (burst phase, slow loop), ACC (burst amplitude) and the colour
// killer (burst lost in noise or a dropout).
// --------------------------------------------------------------------------
PP_CONST float kVhsBurstSettle = 0.88f;
PP_FN void VhsLoops2(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int f)
{
    const int L = F[0].L;
    const int R0 = f * L;
    float bx = V[VhsLineAt(F, kVhsBu, R0)], by = V[VhsLineAt(F, kVhsBv, R0)];
    float mag = psqrt(bx * bx + by * by);
    for (int r = 0; r < L; ++r)
    {
        const int R = R0 + r;
        // The burst is measured after the comb (as the deck's APC sees it): the crosstalk
        // from the neighbour tracks alternates in phase and cancels.
        const int Rc = r >= F[0].combLines ? R - F[0].combLines : R;
        const float x = 0.5f * (V[VhsLineAt(F, kVhsBu, R)] + V[VhsLineAt(F, kVhsBu, Rc)]);
        const float y = 0.5f * (V[VhsLineAt(F, kVhsBv, R)] + V[VhsLineAt(F, kVhsBv, Rc)]);
        bx += F[0].apcK * (x - bx);
        by += F[0].apcK * (y - by);
        mag += F[0].accK * (psqrt(x * x + y * y) - mag);
        const float pm = psqrt(bx * bx + by * by);
        // ACC reference: the burst as it arrives through the chroma filters (it is short, so
        // they have not settled over the gate), set at the factory so a colour bar plays back
        // at its recorded saturation.
        float gain = mag > 1e-9f ? kVhsBurstSettle * F[0].burstAmp * F[0].burstEmph / mag : 0.0f;
        gain = pminf(gain, 8.0f / F[0].cuGain);
        if (mag < F[0].killer || pm < 0.35f * mag) gain = 0.0f;
        // Rotate the mean burst onto -U.
        V[VhsLineAt(F, kVhsCg, R)] = gain;
        V[VhsLineAt(F, kVhsCr, R)] = pm > 1e-12f ? -bx / pm : 1.0f;
        V[VhsLineAt(F, kVhsCi, R)] = pm > 1e-12f ? by / pm : 0.0f;
    }
}

// --------------------------------------------------------------------------
// Stage 12 (column): dropout compensator. While the envelope detector says the RF is
// gone, the output repeats the 1H-delayed output (the previous line of the same field),
// which recirculates through a long dropout.
// --------------------------------------------------------------------------
PP_FN void VhsDocColumn(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int f, int i)
{
    const int N = F[0].N, L = F[0].L;
    float prev = 0.0f;
    for (int r = 0; r < L; ++r)
    {
        const int pos = (f * L + r) * N + i;
        float y = V[VhsAt(F, kVhsY, pos)];
        if (r > 0 && V[VhsAt(F, kVhsDo, pos)] != 0.0f) y = prev;
        prev = y;
        V[VhsAt(F, kVhsRf, pos)] = y;
    }
}

// --------------------------------------------------------------------------
// Stage 13 (sample): playback output. Luma through the detail enhancer (a transversal
// peaking filter with coring: the sharpness control). Chroma through the comb (1H NTSC,
// 2H PAL: the adjacent-track crosstalk alternates phase and cancels; the wanted chroma is
// averaged vertically), the APC rotation and ACC gain; the burst de-emphasised again.
// Written as the next generation's input. Output sample o carries luma o + lumaLat (the
// luma delay line, then a constant re-origin so the output's sync sits near 0H again; a
// constant delay is invisible, the line-to-line timing errors stay) and chroma o + lumaLat
// + chromaLag.
// --------------------------------------------------------------------------
PP_FN void VhsOutSample(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int R, int i, uint gen)
{
    const int N = F[0].N, L = F[0].L;
    const int r = R % L;
    const int dst = (gen & 1u) != 0u ? kVhsSrcA : kVhsSrcB;
    const int pos = R * N + i;
    const int iy = i + int(F[0].lumaLat);
    const int ic = iy + int(F[0].chromaLag);
    const float yc = VhsLoad(V, F, kVhsRf, R, iy);
    const float side = 0.5f * (VhsLoad(V, F, kVhsRf, R, iy - F[0].sharpD) + VhsLoad(V, F, kVhsRf, R, iy + F[0].sharpD));
    const float hf = yc - side;
    const float cored = hf > 0.0f ? pmaxf(hf - F[0].coring, 0.0f) : pminf(hf + F[0].coring, 0.0f);
    const float y = yc + F[0].sharp * cored;
    const int Rc = r >= F[0].combLines ? R - F[0].combLines : R;
    const float cu = 0.5f * (VhsLoad(V, F, kVhsChU, R, ic) + VhsLoad(V, F, kVhsChU, Rc, ic));
    const float cv = 0.5f * (VhsLoad(V, F, kVhsChV, R, ic) + VhsLoad(V, F, kVhsChV, Rc, ic));
    const float g = V[VhsLineAt(F, kVhsCg, R)];
    const float cr = V[VhsLineAt(F, kVhsCr, R)], ci = V[VhsLineAt(F, kVhsCi, R)];
    const float fi = float(i);
    const float g0 = V[VhsLineAt(F, kVhsAfc, R)] - F[0].lumaLat;
    const float gate = (fi >= g0 + F[0].burstStart - 8.0f && fi < g0 + F[0].burstEnd + 8.0f) ? 1.0f / F[0].burstEmph : 1.0f;
    V[VhsAt(F, dst + 0, pos)] = y;
    V[VhsAt(F, dst + 1, pos)] = g * gate * (cu * cr - cv * ci);
    V[VhsAt(F, dst + 2, pos)] = g * gate * (cu * ci + cv * cr);
}

// --------------------------------------------------------------------------
// Stage 14 (pixel): the display. Each line is sampled from where the H PLL (or TBC) put
// its start; the PAL TV's delay line averages chroma over two lines (phase errors become
// saturation loss); Y/C -> R'G'B'; the interlaced frame is resampled to the image.
// --------------------------------------------------------------------------
PP_FN float3 VhsDisplayLine(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int fl, float x)
{
    const int f = fl & 1;
    const int l = F[0].lAct0 + (fl >> 1);
    const int R = f * F[0].L + (l - F[0].lFirst);
    const int src = (F[0].gens & 1u) != 0u ? kVhsSrcB : kVhsSrcA;
    // The line start was found in the deck's luma before its output re-origin (lumaLat).
    const float pos = float(R * F[0].N) + F[0].actStart + (x + 0.5f) / float(F[0].w) * F[0].actWidth - 0.5f
                    + V[VhsLineAt(F, kVhsDisp, R)] - F[0].lumaLat;
    const float Y = VhsReadCubic(V, F, src, f, pos);
    float U = VhsReadCubic(V, F, src + 1, f, pos);
    float Vv = VhsReadCubic(V, F, src + 2, f, pos) * VhsVSign(F, f, l);
    if (F[0].palSwitch != 0u)
    {
        const int Rp = R - 1;
        const float posp = float(Rp * F[0].N) + F[0].actStart + (x + 0.5f) / float(F[0].w) * F[0].actWidth - 0.5f
                         + V[VhsLineAt(F, kVhsDisp, Rp)] - F[0].lumaLat;
        U  = 0.5f * (U  + VhsReadCubic(V, F, src + 1, f, posp));
        Vv = 0.5f * (Vv + VhsReadCubic(V, F, src + 2, f, posp) * VhsVSign(F, f, l - 1));
    }
    const float g = F[0].encGain;
    const float Yp = (Y - F[0].setup) / g;
    const float B = Yp + U / (0.492f * g);
    const float Rr = Yp + Vv / (0.877f * g);
    const float G = (Yp - 0.299f * Rr - 0.114f * B) / 0.587f;
    return float3(Rr, G, B);
}

PP_FN float3 VhsDisplayPixel(PP_RWBUF(float) V, PP_BUF(VhsFrame) F, int x, int y)
{
    const int lines = 2 * F[0].nAct;
    const float fl = pclamp((float(y) + 0.5f) * float(lines) / float(F[0].h) - 0.5f, 0.0f, float(lines - 1));
    const int l0 = pmin(int(fl), lines - 2);
    const float t = fl - float(l0);
    const float3 a = VhsDisplayLine(V, F, l0, float(x));
    const float3 b = VhsDisplayLine(V, F, l0 + 1, float(x));
    const float3 c = pclamp(plerp(a, b, t), 0.0f, 1.0f);
    return F[0].inExp != 1.0f ? ppow(c, F3(1.0f / F[0].inExp)) : c;
}

// Thread counts of each stage.
PP_FN uint VhsStageThreads(PP_BUF(VhsFrame) F, uint stage)
{
    const uint rows = uint(2 * F[0].L), N = uint(F[0].N);
    if (stage == kVhsStRecLoops || stage == kVhsStLoops || stage == kVhsStLoops2) return 2u;
    if (stage == kVhsStRecord || stage == kVhsStSynth || stage == kVhsStRfFilter || stage == kVhsStLuma
        || stage == kVhsStChroma) return rows;
    if (stage == kVhsStDoc) return 2u * N;
    if (stage == kVhsStDisplay) return uint(F[0].w) * uint(F[0].h);
    return rows * N;
}

#endif // POST_VHS_HLSLI
