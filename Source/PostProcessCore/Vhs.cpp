#include "PostProcessCore/Vhs.h"
#include "PostProcessCore/PostKernels.h"

#include "Utils/ThreadPool.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace bhr::post {

namespace {

constexpr double kPi = 3.14159265358979323846;

// --------------------------------------------------------------------------
// Analog circuits as biquads (bilinear transform, corners prewarped).
// --------------------------------------------------------------------------
struct Bq { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };

VhsBq ToBq(const Bq& q)
{
    return VhsBq{static_cast<float>(q.b0), static_cast<float>(q.b1), static_cast<float>(q.b2),
                 static_cast<float>(q.a1), static_cast<float>(q.a2)};
}

Bq LowPass2(double fc, double fs, double q)
{
    const double K = std::tan(kPi * fc / fs), n = 1.0 / (1.0 + K / q + K * K);
    Bq b;
    b.b0 = K * K * n; b.b1 = 2.0 * b.b0; b.b2 = b.b0;
    b.a1 = 2.0 * (K * K - 1.0) * n; b.a2 = (1.0 - K / q + K * K) * n;
    return b;
}

Bq HighPass2(double fc, double fs, double q)
{
    const double K = std::tan(kPi * fc / fs), n = 1.0 / (1.0 + K / q + K * K);
    Bq b;
    b.b0 = n; b.b1 = -2.0 * n; b.b2 = n;
    b.a1 = 2.0 * (K * K - 1.0) * n; b.a2 = (1.0 - K / q + K * K) * n;
    return b;
}

Bq HighPass1(double fc, double fs)
{
    const double K = std::tan(kPi * fc / fs);
    Bq b;
    b.b0 = 1.0 / (1.0 + K); b.b1 = -b.b0; b.a1 = (K - 1.0) / (K + 1.0);
    return b;
}

// First-order shelf (1 + s tz) / (1 + s tp): tz > tp boosts the highs by tz / tp.
Bq Shelf(double tz, double tp, double fs)
{
    const double c = 2.0 * fs, d = 1.0 + c * tp;
    Bq b;
    b.b0 = (1.0 + c * tz) / d; b.b1 = (1.0 - c * tz) / d; b.a1 = (1.0 - c * tp) / d;
    return b;
}

Bq Peaking(double f0, double fs, double dB, double q)
{
    const double A = std::pow(10.0, dB / 40.0), w0 = 2.0 * kPi * f0 / fs, al = std::sin(w0) / (2.0 * q);
    const double a0 = 1.0 + al / A;
    Bq b;
    b.b0 = (1.0 + al * A) / a0; b.b1 = -2.0 * std::cos(w0) / a0; b.b2 = (1.0 - al * A) / a0;
    b.a1 = -2.0 * std::cos(w0) / a0; b.a2 = (1.0 - al / A) / a0;
    return b;
}

double Mag(const Bq& q, double f, double fs)
{
    const std::complex<double> z1 = std::polar(1.0, -2.0 * kPi * f / fs), z2 = z1 * z1;
    return std::abs((q.b0 + q.b1 * z1 + q.b2 * z2) / (1.0 + q.a1 * z1 + q.a2 * z2));
}

// Group delay at frequency f, samples.
double Delay(const Bq& q, double f, double fs)
{
    auto ph = [&](double x) {
        const std::complex<double> z1 = std::polar(1.0, -2.0 * kPi * x / fs), z2 = z1 * z1;
        return std::arg((q.b0 + q.b1 * z1 + q.b2 * z2) / (1.0 + q.a1 * z1 + q.a2 * z2));
    };
    const double df = 1e3, f0 = std::max(f, df);
    double d = ph(f0 + df) - ph(f0 - df);
    d -= 2.0 * kPi * std::floor((d + kPi) / (2.0 * kPi));
    return -d / (2.0 * kPi * 2.0 * df) * fs;
}

// 4th-order Butterworth as two sections.
constexpr double kQ4a = 0.54119610, kQ4b = 1.30656296;

double Sinc(double x) { return std::fabs(x) < 1e-9 ? 1.0 : std::sin(x) / x; }

// A zero-phase FIR (2 kVhsTapsHalf + 1 taps, Hann window) for the magnitude response H(f),
// by frequency sampling. Writes kVhsTapsHalf + 1 coefficients (centre first).
template<class Fn>
void DesignFir(Fn&& H, double fs, float* out)
{
    constexpr int M = 512;
    for (int n = 0; n <= kVhsTapsHalf; ++n)
    {
        double acc = 0.0;
        for (int m = 0; m < M; ++m)
        {
            const double f = static_cast<double>(std::min(m, M - m)) * fs / M;
            acc += H(f) * std::cos(2.0 * kPi * m * n / M);
        }
        const double win = 0.5 * (1.0 + std::cos(kPi * n / (kVhsTapsHalf + 1)));
        out[n] = static_cast<float>(acc / M * win);
    }
    for (int n = kVhsTapsHalf + 1; n < kVhsTapsStride; ++n) out[n] = 0.0f;
}

struct Format
{
    // actStart: 0H to the end of blanking (sync, breezeway, burst, back porch); the active
    // line then ends a front porch (1.5 us) before the next 0H.
    double fH, lpf, actStart, actWidth, syncEnd, burstStart, burstCycles, fsc;
    int    N, halfLines, nAct, lAct0;
    double setup, syncIre, burstAmp, burstEmph;
    double fSync, fPerIre, fcuPerLine, rot0, rot1, eqHz, demodLpHz;
    double rfHpHz;   // playback band split: FM above, colour-under below (vhs-decode: 1.2 / 1.32 MHz)
    double vSyncLine; // field line where vertical sync starts (the head switch counts back from it):
                      // NTSC after 3 lines of pre-equalising pulses, PAL at line 0
    int    comb;
    double writeSpeed, pitchSP;   // m/s, um
};

Format FormatOf(PostProcessSettings::VhsFormat f)
{
    if (f == PostProcessSettings::VhsFormat::PAL)
        // PAL VHS: 3.8 / 4.8 MHz FM, colour-under (40 + 1/8) fH, CH-2 rotated -90 deg per line,
        // 2H comb, no setup, no burst emphasis.
        return Format{15625.0, 312.5, 10.5e-6, 52.0e-6, 4.7e-6, 5.6e-6, 10.0, 4433618.75,
                      2270, 625, 288, 23,
                      0.0, -300.0 / 7.0, 150.0 / 7.0, 1.0,
                      3.8e6, 1.0e6 / (100.0 + 300.0 / 7.0), 40.125, 0.0, -0.25, 5.4e6, 3.3e6,
                      1.32e6, 0.0,
                      2, 4.85, 49.0};
    // NTSC VHS: 3.4 / 4.4 MHz FM, colour-under 40 fH, +-90 deg per line by head, 1H comb,
    // 7.5 IRE setup, burst recorded +6 dB.
    return Format{15734.2657, 262.5, 9.4e-6, 52.6e-6, 4.7e-6, 5.3e-6, 9.0, 3579545.45,
                  1820, 525, 240, 20,
                  7.5, -40.0, 20.0, 2.0,
                  3.4e6, 1.0e6 / 140.0, 40.0, 0.25, -0.25, 5.0e6, 3.4e6,
                  1.2e6, 3.0,
                  1, 5.80, 58.0};
}

} // namespace

VhsFrame BuildVhsFrame(const PostProcessSettings& s, int w, int h)
{
    VhsFrame F{};
    const Format fm = FormatOf(s.vhsFormat);
    const double fs = fm.N * fm.fH;
    const double wear = std::clamp(static_cast<double>(s.vhsWear), 0.0, 4.0);
    const double ns = fs * 1e-9;   // samples per ns

    // Raster: rows from the end of the previous field (after its head switch) to one past
    // the last active line.
    const int lFirst = -6;
    const int lLast  = fm.lAct0 + fm.nAct;
    F.N = fm.N;
    F.L = lLast - lFirst + 1;
    F.lFirst = lFirst;
    F.lAct0 = fm.lAct0;
    F.nAct = fm.nAct;
    // The switch point (6.5 +- 1.5 H) is specified before the leading edge of the next
    // field's vertical sync, not before the field's first line.
    F.lSwitch = std::clamp(static_cast<int>(std::lround(fm.lpf + fm.vSyncLine - std::clamp(static_cast<double>(s.vhsHeadSwitch), 0.0, 40.0))),
                           fm.lAct0 + fm.nAct / 2, lLast + 1);
    F.w = std::max(w, 1);
    F.h = std::max(h, 1);
    F.planeSize = static_cast<uint32_t>(2 * F.L * F.N);
    F.lineBase = static_cast<uint32_t>(kVhsPlanes) * F.planeSize;
    F.format = static_cast<uint32_t>(s.vhsFormat);
    F.gens = static_cast<uint32_t>(std::clamp(s.vhsGenerations, 1, 5));
    F.tbc = s.vhsDisplay == PostProcessSettings::VhsDisplay::LineTBC ? 1u : 0u;
    F.frameIndex = s.frameIndex;
    F.seed = StressHash(s.vhsSeed * 0x9E3779B1u + 0x7F4A7C15u);
    F.halfLines = static_cast<uint32_t>(fm.halfLines);
    F.fs = static_cast<float>(fs);
    F.linesPerField = static_cast<float>(fm.lpf);
    F.actStart = static_cast<float>(fm.actStart * fs);
    F.actWidth = static_cast<float>(fm.actWidth * fs);
    F.syncEnd = static_cast<float>(fm.syncEnd * fs);
    F.burstStart = static_cast<float>(fm.burstStart * fs);
    F.burstEnd = static_cast<float>((fm.burstStart + fm.burstCycles / fm.fsc) * fs);

    F.setup = static_cast<float>(fm.setup);
    F.syncIre = static_cast<float>(fm.syncIre);
    F.burstAmp = static_cast<float>(fm.burstAmp);
    F.burstEmph = static_cast<float>(fm.burstEmph);
    F.palSwitch = s.vhsFormat == PostProcessSettings::VhsFormat::PAL ? 1u : 0u;
    F.encGain = static_cast<float>(100.0 - fm.setup);
    // The image arrives encoded with the grade's gamma (<= 0: none, linear). The chain
    // models video R'G'B' at gamma 2.2; 2.2f / 2.2f is exactly 1, so the CLI default path
    // does no conversion and stays bit-identical.
    F.inExp = (s.gamma > 0.0f ? s.gamma : 1.0f) / 2.2f;

    // ---- record electronics ----
    const bool slow = s.vhsSpeed != PostProcessSettings::VhsSpeed::SP;
    F.recLuma0 = ToBq(LowPass2(3.0e6, fs, kQ4a));
    F.recLuma1 = ToBq(LowPass2(3.0e6, fs, kQ4b));
    F.nlHp = ToBq(HighPass1(600e3, fs));
    F.nlEnvA = static_cast<float>(std::exp(-1.0 / (1.0e-6 * fs)));
    F.nlAmount = slow ? 1.0f : 0.6f;          // LP/EP record more non-linear emphasis
    F.nlKnee = 6.0f;
    // Emphasis time constant 1.3 us (1.25 .. 1.35 us), 14 dB shelf (x5).
    const double tz = 1.3e-6, tp = tz / 5.0;
    F.preEmph = ToBq(Shelf(tz, tp, fs));
    F.deEmph  = ToBq(Shelf(tp, tz, fs));
    const double span = 100.0 - fm.syncIre;
    F.whiteClip = static_cast<float>(100.0 + 0.65 * span);   // unconfirmed (design: white clip)
    F.darkClip  = static_cast<float>(fm.syncIre - 0.4 * span); // 40 % of sync-to-white below the tip
    F.fSync = static_cast<float>(fm.fSync);
    F.fPerIre = static_cast<float>(fm.fPerIre);
    F.recChroma0 = ToBq(LowPass2(450e3, fs, kQ4a));
    F.recChroma1 = ToBq(LowPass2(450e3, fs, kQ4b));
    F.fmHp = ToBq(HighPass2(1.0e6, fs, 0.70710678));
    F.fcuPerLine = static_cast<float>(fm.fcuPerLine);
    F.rot0 = static_cast<float>(fm.rot0);
    F.rot1 = static_cast<float>(fm.rot1);
    F.cuGain = 0.006f;          // 40 IRE of chroma ~ -12 dB under the FM carrier (unconfirmed)
    F.writeK = 1.0f;

    // ---- tape and heads ----
    const double pitch = fm.pitchSP * (s.vhsSpeed == PostProcessSettings::VhsSpeed::EP ? 1.0 / 3.0 : (slow ? 0.5 : 1.0));
    const double headW = slow ? std::max(pitch, 26.0) : pitch;   // LP/EP: a four-head deck's narrow heads
    const double v = fm.writeSpeed * 1e6;                          // um/s
    F.umPerSample = static_cast<float>(v / fs);
    F.pitch = static_cast<float>(pitch);
    F.headW = static_cast<float>(headW);
    F.wRef = static_cast<float>(fm.pitchSP);
    const double dNom = 0.03 + 0.10 * wear;                        // head wear: pole recession
    F.dHead0 = static_cast<float>(dNom);
    F.dHead1 = static_cast<float>(dNom + 0.01 + 2.0 * std::clamp(static_cast<double>(s.vhsHeadClog), 0.0, 1.0));
    F.dMax = 3.0f;
    F.defectDensity = static_cast<float>(0.02 + 4.0 * wear * wear);
    const double gap = 0.25;                                       // head gap, um (unconfirmed)
    auto gapLoss = [&](double f) { return std::fabs(Sinc(kPi * gap * f / v)); };
    for (int k = 0; k < kVhsSpacingLevels; ++k)
    {
        const double t = static_cast<double>(k) / (kVhsSpacingLevels - 1);
        const double d = F.dMax * t * t;
        DesignFir([&](double f) { return std::exp(-2.0 * kPi * d * f / v) * gapLoss(f); }, fs, &F.spacing[k * kVhsTapsStride]);
    }
    const double tanAz = std::tan(12.0 * kPi / 180.0);   // +-6 deg heads: 12 deg between tracks
    for (int k = 0; k < kVhsSpacingLevels; ++k)
    {
        const double t = static_cast<double>(k) / (kVhsSpacingLevels - 1);
        const double d = F.dMax * t * t;
        for (int m = 0; m < kVhsAzimuthLevels; ++m)
        {
            const double ow = headW * m / (kVhsAzimuthLevels - 1);
            DesignFir([&](double f) {
                return ow / fm.pitchSP * std::fabs(Sinc(kPi * ow * tanAz * f / v)) * std::exp(-2.0 * kPi * d * f / v) * gapLoss(f);
            }, fs, &F.neighbour[(k * kVhsAzimuthLevels + m) * kVhsTapsStride]);
        }
    }

    // ---- servo / time base ----
    const float jit = std::max(s.vhsJitter, 0.0f);
    F.jitHf = static_cast<float>(40.0 * (1.0 + 1.5 * wear) * jit * ns);
    F.jitLf = static_cast<float>(200.0 * (1.0 + wear) * jit * ns);
    F.ecc   = static_cast<float>(300.0 * jit * ns);
    F.skew  = static_cast<float>((0.8e-5 + 2.0e-5 * wear) * s.vhsTension);
    F.headOffPlay = static_cast<float>(40.0 * ns);
    F.headOffRec  = static_cast<float>(-25.0 * ns);
    F.jitRecScale = 0.6f;
    F.trackOffset = static_cast<float>(s.vhsTracking * pitch);
    F.trackCurv = static_cast<float>(1.5 + 5.0 * wear);
    F.trackFlutter = 0.8f;
    F.speedMismatch = 0.0f;

    // ---- noise ----
    const float nz = std::max(s.vhsNoise, 0.0f);
    // Calibrated (Tests/TestVhs.cpp, Vhs.Snr) to the luma S/N of real decks: about 45 dB for
    // a fresh SP tape, 40 dB worn, LP / EP a few dB worse (narrower tracks).
    F.tapeNoise = static_cast<float>(0.012 * (1.0 + 0.35 * wear) * nz);
    F.headNoise = static_cast<float>(0.014 * nz);

    // ---- playback electronics ----
    // The FM path's high-pass is 4th order: a 2nd-order one at 0.9 MHz left the colour-under
    // only 7 dB down, and it beat with the carrier into a luma pattern in saturated colour
    // (Tests/TestVhs.cpp SaturatedColourDoesNotBeatIntoLuma).
    const Bq rfHp0 = HighPass2(fm.rfHpHz, fs, kQ4a), rfHp1 = HighPass2(fm.rfHpHz, fs, kQ4b);
    const Bq rfLp = LowPass2(7.0e6, fs, 0.70710678), rfEq = Peaking(fm.eqHz, fs, 6.0, 0.7);
    F.rfHp0 = ToBq(rfHp0);
    F.rfHp1 = ToBq(rfHp1);
    F.rfLp = ToBq(rfLp);
    F.rfEq = ToBq(rfEq);
    F.cuLp0 = ToBq(LowPass2(1.2e6, fs, kQ4a));
    F.cuLp1 = ToBq(LowPass2(1.2e6, fs, kQ4b));
    for (int k = 0; k < kVhsHilbertTaps; ++k)
    {
        const int n = 2 * k + 1;
        const double x = kPi * n / (2 * kVhsHilbertTaps);
        const double win = 0.42 + 0.5 * std::cos(x) + 0.08 * std::cos(2.0 * x);
        F.hilbert[k] = static_cast<float>(2.0 / (kPi * n) * win);
    }
    F.demodLp0 = ToBq(LowPass2(fm.demodLpHz, fs, kQ4a));
    F.demodLp1 = ToBq(LowPass2(fm.demodLpHz, fs, kQ4b));
    F.envA = static_cast<float>(std::exp(-1.0 / (0.3e-6 * fs)));
    // Dropout compensator thresholds relative to the nominal carrier envelope of this speed
    // (a fresh head on a full track at mid grey).
    {
        const double fc = fm.fSync + (50.0 - fm.syncIre) * fm.fPerIre;
        const double head = std::exp(-2.0 * kPi * 0.03 * fc / v) * gapLoss(fc) * (std::min(pitch, headW) / fm.pitchSP);
        const double nominal = 0.83 * head * Mag(rfHp0, fc, fs) * Mag(rfHp1, fc, fs) * Mag(rfLp, fc, fs) * Mag(rfEq, fc, fs);
        F.docOn  = static_cast<float>(0.22 * nominal);
        F.docOff = static_cast<float>(0.35 * nominal);
    }
    F.upLp0 = ToBq(LowPass2(500e3, fs, kQ4a));
    F.upLp1 = ToBq(LowPass2(500e3, fs, kQ4b));
    F.afcK = 0.8f;
    F.apcK = 0.08f;
    F.accK = 0.05f;
    // Colour killer: burst below this level (12 % of the burst a fresh head plays back from a
    // full track of this speed), or no longer coherent from line to line (noise only).
    F.killer = static_cast<float>(0.12 * F.cuGain * fm.burstAmp * fm.burstEmph * std::min(pitch, headW) / fm.pitchSP);
    F.combLines = fm.comb;
    F.sharp = std::max(s.vhsSharpness, 0.0f);
    F.sharpD = std::max(1, static_cast<int>(std::lround(fs / (2.0 * 2.6e6))));
    F.coring = 0.8f;
    // The deck's luma delay line: chroma (record band limit at baseband, colour-under LPF at
    // the colour-under carrier, up-conversion LPF) lags luma (record LPF, FM through the RF
    // filters at the carrier, post-demod LPF; the emphasis shelves cancel).
    {
        const double fcu = fm.fcuPerLine * fm.fH, fc = fm.fSync + (50.0 - fm.syncIre) * fm.fPerIre;
        const double chroma = Delay(LowPass2(450e3, fs, kQ4a), 0, fs) + Delay(LowPass2(450e3, fs, kQ4b), 0, fs)
                            + Delay(LowPass2(1.2e6, fs, kQ4a), fcu, fs) + Delay(LowPass2(1.2e6, fs, kQ4b), fcu, fs)
                            + Delay(LowPass2(500e3, fs, kQ4a), 0, fs) + Delay(LowPass2(500e3, fs, kQ4b), 0, fs);
        const double luma = Delay(LowPass2(3.0e6, fs, kQ4a), 0, fs) + Delay(LowPass2(3.0e6, fs, kQ4b), 0, fs)
                          + Delay(HighPass2(1.0e6, fs, 0.70710678), fc, fs)
                          + Delay(rfHp0, fc, fs) + Delay(rfHp1, fc, fs) + Delay(rfLp, fc, fs) + Delay(rfEq, fc, fs) + 0.5
                          + Delay(LowPass2(fm.demodLpHz, fs, kQ4a), 0, fs) + Delay(LowPass2(fm.demodLpHz, fs, kQ4b), 0, fs);
        F.chromaLag = static_cast<float>(std::lround(std::max(chroma - luma, 0.0)));
        F.lumaLat = static_cast<float>(std::lround(luma));
    }
    F.pllA = 0.12f;
    F.pllB = 0.005f;
    return F;
}

size_t VhsWorkFloats(const VhsFrame& f)
{
    return static_cast<size_t>(f.lineBase) + static_cast<size_t>(kVhsLineArrays) * 2u * static_cast<size_t>(f.L);
}

void RunVhsStageCpu(const VhsFrame& F, uint32_t stage, uint32_t gen, const Half4* in, Half4* out, float* V)
{
    const VhsFrame* P = &F;
    const int rows = 2 * F.L, N = F.N;
    auto perRow = [&](auto&& fn) { ParallelFor(static_cast<size_t>(rows), [&](size_t r) { fn(static_cast<int>(r)); }); };
    switch (stage)
    {
    case kVhsStSource:
        perRow([&](int R) { for (int i = 0; i < N; ++i) VhsSourceSample(V, P, in, R, i); });
        break;
    case kVhsStRecord:   perRow([&](int R) { VhsRecordLine(V, P, R, gen); }); break;
    case kVhsStRecLoops: ParallelFor(2, [&](size_t f) { VhsRecLoops(V, P, static_cast<int>(f), gen); }); break;
    case kVhsStSynth:    perRow([&](int R) { VhsSynthLine(V, P, R, gen); }); break;
    case kVhsStHead:     perRow([&](int R) { for (int i = 0; i < N; ++i) VhsHeadSample(V, P, R, i, gen); }); break;
    case kVhsStRead:     perRow([&](int R) { for (int i = 0; i < N; ++i) VhsReadSample(V, P, R, i, gen); }); break;
    case kVhsStRfFilter: perRow([&](int R) { VhsRfFilterLine(V, P, R); }); break;
    case kVhsStDemod:    perRow([&](int R) { for (int i = 0; i < N; ++i) VhsDemodSample(V, P, R, i); }); break;
    case kVhsStLuma:     perRow([&](int R) { VhsLumaLine(V, P, R); }); break;
    case kVhsStLoops:    ParallelFor(2, [&](size_t f) { VhsLoops(V, P, static_cast<int>(f), gen); }); break;
    case kVhsStChroma:   perRow([&](int R) { VhsChromaLine(V, P, R); }); break;
    case kVhsStLoops2:   ParallelFor(2, [&](size_t f) { VhsLoops2(V, P, static_cast<int>(f)); }); break;
    case kVhsStDoc:
        ParallelFor(static_cast<size_t>(2 * N), [&](size_t c) { VhsDocColumn(V, P, static_cast<int>(c) / N, static_cast<int>(c) % N); });
        break;
    case kVhsStOut:      perRow([&](int R) { for (int i = 0; i < N; ++i) VhsOutSample(V, P, R, i, gen); }); break;
    case kVhsStDisplay:
        ParallelFor(static_cast<size_t>(F.h), [&](size_t y) {
            for (int x = 0; x < F.w; ++x)
                out[y * static_cast<size_t>(F.w) + static_cast<size_t>(x)] =
                    geo::ToHalf4(VhsDisplayPixel(V, P, x, static_cast<int>(y)), 1.0f);
        });
        break;
    default: break;
    }
}

void RunVhsCpu(const VhsFrame& F, const Half4* in, Half4* out, std::vector<float>& work)
{
    work.assign(VhsWorkFloats(F), 0.0f);
    float* V = work.data();
    RunVhsStageCpu(F, kVhsStSource, 0, in, out, V);
    for (uint32_t g = 0; g < F.gens; ++g)
        for (uint32_t st = kVhsStRecord; st <= kVhsStOut; ++st)
            RunVhsStageCpu(F, st, g, in, out, V);
    RunVhsStageCpu(F, kVhsStDisplay, 0, in, out, V);
}

} // namespace bhr::post
