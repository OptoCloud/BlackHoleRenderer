// Post/PostVhsFrame.hlsli - the VHS chain's constants, stage ids and per-frame block (VhsFrame,
// built on the host by BuildVhsFrame). The stages are PostVhsRecord.hlsli and PostVhsPlayback.hlsli.
// Part of the shared post-process source (PostShared.hlsli includes every part), compiled
// by C++ and DXC; rules in PostCompat.hlsli. Pure ASCII.

#ifndef POST_VHS_FRAME_HLSLI
#define POST_VHS_FRAME_HLSLI

#include "Post/PostCompat.hlsli"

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

#endif // POST_VHS_FRAME_HLSLI
