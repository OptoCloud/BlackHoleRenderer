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

#include "Post/PostVhsFrame.hlsli"

#include "Post/PostVhsRecord.hlsli"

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
