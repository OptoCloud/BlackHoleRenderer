// VHS record/playback chain: Post/PostVhs.hlsli through its CPU runner (Vhs.cpp).
// What a real deck does, measured on the output: the FM carrier of a level, the luma and
// chroma bandwidths, chroma aligned with luma, the head switch near the bottom, the dropout
// compensator, the signal-to-noise ratios of SP / LP / EP and of wear and dubs, colour
// fidelity of a fresh tape, determinism (a frame graded alone equals that frame in a
// sequence), and the settings' JSON. BHR_VHS_DIAG=1 prints the measured numbers.
#include "PostProcessBackend/CpuPostProcessBackend.h"
#include "PostProcessCore/PostSettingsJson.h"
#include "PostProcessCore/Vhs.h"
#include "PostProcessCore/PostKernels.h"

#include <fmt/format.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <vector>

using namespace bhr;
using namespace bhr::post;

namespace {

constexpr double kPi = 3.14159265358979323846;

bool Diag() { return std::getenv("BHR_VHS_DIAG") != nullptr; }

std::vector<Half4> Image(int w, int h, const std::function<Vec3(int, int)>& fn)
{
    std::vector<Half4> img(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) img[static_cast<size_t>(y) * w + x] = geo::ToHalf4(fn(x, y), 1.0f);
    return img;
}

std::vector<Half4> Flat(int w, int h, Vec3 c) { return Image(w, h, [&](int, int) { return c; }); }

Vec3 Rgb(const Half4& h) { return Vec3(geo::HalfBitsToFloat(h.x), geo::HalfBitsToFloat(h.y), geo::HalfBitsToFloat(h.z)); }
float Luma(const Vec3& c) { return 0.299f * c.x + 0.587f * c.y + 0.114f * c.z; }

// A clean deck: no noise, no time base error, no defects (wear 0 still has the nominal head
// spacing), so a measurement sees the electronics alone.
PostProcessSettings Clean()
{
    PostProcessSettings s;
    s.vhsEnable = true;
    s.vhsWear = 1e-6f;
    s.vhsNoise = 0.0f;
    s.vhsJitter = 0.0f;
    s.vhsTension = 0.0f;
    s.vhsSharpness = 0.0f;
    s.frameIndex = 3;
    return s;
}

struct Played
{
    VhsFrame           F{};
    std::vector<Half4> out;
    std::vector<float> V;
};

Played Grade(const PostProcessSettings& s, const std::vector<Half4>& in, int w, int h)
{
    Played r;
    r.F = BuildVhsFrame(s, w, h);
    r.out.resize(in.size());
    RunVhsCpu(r.F, in.data(), r.out.data(), r.V);
    return r;
}

// Amplitude of the cycles-per-width frequency k in an output row band (luma, or a channel).
double Tone(const Played& r, int w, int y0, int y1, double k, const std::function<double(const Vec3&)>& ch)
{
    double re = 0.0, im = 0.0;
    int n = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = w / 8; x < w - w / 8; ++x)
        {
            const double v = ch(Rgb(r.out[static_cast<size_t>(y) * w + x]));
            const double a = 2.0 * kPi * k * (x + 0.5) / w;
            re += v * std::cos(a); im += v * std::sin(a); ++n;
        }
    return 2.0 * std::sqrt(re * re + im * im) / n;
}

// The x where a row band crosses the middle of a rising edge near x0 (luma or a channel).
double EdgeAt(const Played& r, int w, int y0, int y1, int x0, int span, const std::function<double(const Vec3&)>& ch)
{
    std::vector<double> prof(static_cast<size_t>(w), 0.0);
    for (int y = y0; y < y1; ++y)
        for (int x = 0; x < w; ++x) prof[x] += ch(Rgb(r.out[static_cast<size_t>(y) * w + x])) / (y1 - y0);
    const double lo = prof[std::max(x0 - span, 0)], hi = prof[std::min(x0 + span, w - 1)];
    const double mid = 0.5 * (lo + hi);
    for (int x = std::max(x0 - span, 0); x < std::min(x0 + span, w - 1); ++x)
        if ((prof[x] - mid) * (prof[x + 1] - mid) <= 0.0 && prof[x + 1] != prof[x])
            return x + (mid - prof[x]) / (prof[x + 1] - prof[x]);
    return -1e9;
}

struct Snr { double luma; double chroma; };

// Luma and chroma S/N (dB re 100 IRE luma, re 40 IRE chroma) of a flat grey: rms of Y' and
// of the colour difference over the middle of the picture, in IRE.
Snr MeasureSnr(PostProcessSettings s, Vec3 grey, int w = 320, int h = 240)
{
    s.vhsEnable = true;
    const Played r = Grade(s, Flat(w, h, grey), w, h);
    double sy = 0, syy = 0, su = 0, suu = 0, sv = 0, svv = 0;
    int n = 0;
    for (int y = h / 6; y < 5 * h / 6; ++y)
        for (int x = w / 6; x < 5 * w / 6; ++x)
        {
            const Vec3 c = Rgb(r.out[static_cast<size_t>(y) * w + x]);
            const double Y = Luma(c), U = 0.492 * (c.z - Y), Vv = 0.877 * (c.x - Y);
            sy += Y; syy += Y * Y; su += U; suu += U * U; sv += Vv; svv += Vv * Vv; ++n;
        }
    auto rms = [&](double a, double aa) { return std::sqrt(std::max(aa / n - (a / n) * (a / n), 1e-20)) * r.F.encGain; };
    const double cr = std::hypot(rms(su, suu), rms(sv, svv));
    return Snr{20.0 * std::log10(100.0 / rms(sy, syy)), 20.0 * std::log10(40.0 / cr)};
}

} // namespace

// The FM modulator: a flat level records at sync tip frequency + deviation x (level - sync).
TEST(Vhs, FmCarrierFollowsTheLevel)
{
    for (auto fmt : {PostProcessSettings::VhsFormat::NTSC, PostProcessSettings::VhsFormat::PAL})
    {
        PostProcessSettings s = Clean();
        s.vhsFormat = fmt;
        const int w = 160, h = 120;
        const Played r = Grade(s, Flat(w, h, Vec3(0.5f)), w, h);
        const VhsFrame& F = r.F;
        // Rising zero crossings of the recorded RF over the middle of an active line.
        const int R = F.lAct0 + F.nAct / 2 - F.lFirst;
        const float* rec = &r.V[static_cast<size_t>(kVhsRec) * F.planeSize + static_cast<size_t>(R) * F.N];
        const int i0 = static_cast<int>(F.actStart) + 200, i1 = static_cast<int>(F.actStart + F.actWidth) - 200;
        double first = -1, last = -1;
        int cycles = -1;
        for (int i = i0; i < i1; ++i)
            if (rec[i] < 0.0f && rec[i + 1] >= 0.0f)
            {
                const double x = i + rec[i] / (rec[i] - rec[i + 1]);
                if (first < 0) first = x;
                last = x;
                ++cycles;
            }
        const double f = cycles / (last - first) * F.fs;
        const double ire = F.setup + 0.5 * F.encGain;
        const double expect = F.fSync + (ire - F.syncIre) * F.fPerIre;
        if (Diag()) fmt::print("format {}: carrier {:.4f} MHz, expected {:.4f} MHz\n", static_cast<int>(fmt), f * 1e-6, expect * 1e-6);
        EXPECT_NEAR(f, expect, 0.01 * expect);
    }
}

// Luma: flat to ~2 MHz, down around 3 MHz (the record LPF, the FM sidebands the heads and
// RF filters keep), nearly gone by 4.5 MHz. Chroma: a few hundred kHz.
TEST(Vhs, LumaAndChromaBandwidth)
{
    const int w = 1280, h = 96;
    PostProcessSettings s = Clean();
    const VhsFrame F = BuildVhsFrame(s, w, h);
    const double actUs = F.actWidth / F.fs * 1e6;
    auto lumaGain = [&](double mhz) {
        const double k = std::round(mhz * actUs);
        const Played r = Grade(s, Image(w, h, [&](int x, int) {
            return Vec3(0.5f + 0.2f * static_cast<float>(std::sin(2.0 * kPi * k * (x + 0.5) / w)));
        }), w, h);
        return Tone(r, w, h / 4, 3 * h / 4, k, [](const Vec3& c) { return Luma(c); }) / 0.2;
    };
    auto chromaGain = [&](double mhz) {
        const double k = std::round(mhz * actUs);
        // Red-cyan stripes of constant luma: only R - Y moves.
        const Played r = Grade(s, Image(w, h, [&](int x, int) {
            const float a = 0.15f * static_cast<float>(std::sin(2.0 * kPi * k * (x + 0.5) / w));
            return Vec3(0.5f + a, 0.5f - a * 0.299f / 0.701f, 0.5f - a * 0.299f / 0.701f);
        }), w, h);
        return Tone(r, w, h / 4, 3 * h / 4, k, [](const Vec3& c) { return c.x - Luma(c); }) / 0.15;
    };
    const double l05 = lumaGain(0.5), l2 = lumaGain(2.0), l3 = lumaGain(3.0), l45 = lumaGain(4.5);
    const double c01 = chromaGain(0.1), c1 = chromaGain(1.0);
    if (Diag()) fmt::print("luma gain 0.5/2/3/4.5 MHz: {:.3f} {:.3f} {:.3f} {:.3f}; chroma 0.1/1 MHz: {:.3f} {:.3f}\n", l05, l2, l3, l45, c01, c1);
    EXPECT_NEAR(l05, 1.0, 0.15);
    EXPECT_GT(l2, 0.6);
    EXPECT_LT(l3, 0.85);
    EXPECT_LT(l45, 0.15);
    EXPECT_GT(c01, 0.6);
    EXPECT_LT(c1, 0.15);
}

// The deck's luma delay line puts chroma on top of luma: a colour edge and its luma edge
// land within a pixel of each other (at 320 px a pixel is 0.16 us).
TEST(Vhs, ChromaAlignedWithLuma)
{
    const int w = 320, h = 120;
    for (auto fmt : {PostProcessSettings::VhsFormat::NTSC, PostProcessSettings::VhsFormat::PAL})
    {
        PostProcessSettings s = Clean();
        s.vhsFormat = fmt;
        const Played r = Grade(s, Image(w, h, [&](int x, int) { return x < w / 2 ? Vec3(0.2f, 0.25f, 0.4f) : Vec3(0.8f, 0.5f, 0.2f); }), w, h);
        const double yEdge = EdgeAt(r, w, h / 4, 3 * h / 4, w / 2, 40, [](const Vec3& c) { return Luma(c); });
        const double cEdge = EdgeAt(r, w, h / 4, 3 * h / 4, w / 2, 40, [](const Vec3& c) { return c.x - Luma(c); });
        if (Diag()) fmt::print("format {}: luma edge {:.2f}, chroma edge {:.2f} (input {})\n", static_cast<int>(fmt), yEdge, cEdge, w / 2);
        EXPECT_NEAR(yEdge, w / 2, 1.5);
        EXPECT_NEAR(cEdge, yEdge, 1.5);
    }
}

// The head switch: the lines read after it come from the next track through the other head,
// whose time base restarts (tension skew ramp, head mounting offsets), so a vertical edge
// steps sideways there and nowhere else.
TEST(Vhs, HeadSwitchStepsNearTheBottom)
{
    const int w = 320, h = 240;
    PostProcessSettings s = Clean();
    s.vhsTension = 6.0f;
    s.vhsHeadSwitch = 20.0f;     // well inside the picture
    const Played r = Grade(s, Image(w, h, [&](int x, int) { return x < w / 2 ? Vec3(0.1f) : Vec3(0.8f); }), w, h);
    const VhsFrame& F = r.F;
    // Output rows of the field lines just above and just below the switch.
    const double rowsPerLine = static_cast<double>(h) / F.nAct;
    const int above = static_cast<int>((F.lSwitch - 8 - F.lAct0) * rowsPerLine);
    const int below = static_cast<int>((F.lSwitch + 2 - F.lAct0) * rowsPerLine);
    const int top = static_cast<int>(40 * rowsPerLine);
    auto edge = [&](int y) { return EdgeAt(r, w, y, y + 4, w / 2, 40, [](const Vec3& c) { return Luma(c); }); };
    const double eTop = edge(top), eAbove = edge(above), eBelow = edge(below);
    if (Diag()) fmt::print("edge: top {:.2f}, above the switch {:.2f}, below {:.2f}\n", eTop, eAbove, eBelow);
    EXPECT_GT(std::fabs(eBelow - eAbove), 1.0);
    // Above the switch the edge drifts smoothly (the skew ramp), no step.
    EXPECT_LT(std::fabs(edge(above - 8) - eAbove), 0.5 * std::fabs(eBelow - eAbove));
}

// The default switch point is 6.5 H before the leading edge of vertical sync (VHS spec,
// 6.5 +- 1.5 H). NTSC vertical sync starts after 3 lines of pre-equalising pulses, so the
// switch is at field line 262.5 + 3 - 6.5 = 259 (rounded), one active line above it; PAL
// vertical sync starts at the field's first line: 312.5 - 6.5 = 306.
TEST(Vhs, HeadSwitchIsBeforeVerticalSync)
{
    PostProcessSettings s = Clean();
    s.vhsFormat = PostProcessSettings::VhsFormat::NTSC;
    EXPECT_EQ(BuildVhsFrame(s, 64, 48).lSwitch, 259);
    s.vhsFormat = PostProcessSettings::VhsFormat::PAL;
    EXPECT_EQ(BuildVhsFrame(s, 64, 48).lSwitch, 306);
}

// The dropout compensator: where the envelope detector flags a dropout, the line repeats the
// one above (1H delay line), recirculating through a long dropout.
TEST(Vhs, DropoutCompensatorRepeatsTheLineAbove)
{
    PostProcessSettings s = Clean();
    const VhsFrame F = BuildVhsFrame(s, 64, 48);
    std::vector<float> V(VhsWorkFloats(F), 0.0f);
    auto at = [&](int plane, int R, int i) -> float& { return V[static_cast<size_t>(plane) * F.planeSize + static_cast<size_t>(R) * F.N + i]; };
    const int i = 700;
    for (int R = 0; R < F.L; ++R) at(kVhsY, R, i) = static_cast<float>(R);
    for (int R = 50; R < 53; ++R) at(kVhsDo, R, i) = 1.0f;
    VhsDocColumn(V.data(), &F, 0, i);
    EXPECT_EQ(at(kVhsRf, 49, i), 49.0f);
    for (int R = 50; R < 53; ++R) EXPECT_EQ(at(kVhsRf, R, i), 49.0f) << R;
    EXPECT_EQ(at(kVhsRf, 53, i), 53.0f);
}

// Noise: about 45 dB luma S/N for a fresh SP tape (real decks: 43 to 47 dB), worn heads and
// tape lower it, LP and EP (narrower tracks) lower it, and so does every dub.
TEST(Vhs, SignalToNoise)
{
    auto snr = [](PostProcessSettings::VhsSpeed sp, float wear, int gens) {
        PostProcessSettings s;
        s.vhsSpeed = sp;
        s.vhsWear = wear;
        s.vhsGenerations = gens;
        s.frameIndex = 7;
        return MeasureSnr(s, Vec3(0.5f));
    };
    const Snr sp0 = snr(PostProcessSettings::VhsSpeed::SP, 0.0f, 1), sp1 = snr(PostProcessSettings::VhsSpeed::SP, 1.0f, 1);
    const Snr ep0 = snr(PostProcessSettings::VhsSpeed::EP, 0.0f, 1), dub = snr(PostProcessSettings::VhsSpeed::SP, 0.0f, 3);
    if (Diag())
        fmt::print("luma / chroma S/N: SP fresh {:.1f} / {:.1f}, SP worn {:.1f} / {:.1f}, EP fresh {:.1f} / {:.1f}, SP 3rd generation {:.1f} / {:.1f} dB\n",
                    sp0.luma, sp0.chroma, sp1.luma, sp1.chroma, ep0.luma, ep0.chroma, dub.luma, dub.chroma);
    EXPECT_GT(sp0.luma, 43.0);
    EXPECT_LT(sp0.luma, 52.0);
    EXPECT_GT(sp0.chroma, 30.0);
    EXPECT_LT(sp0.chroma, sp0.luma);           // colour-under is the noisier channel
    EXPECT_LT(sp1.luma, sp0.luma - 4.0);
    EXPECT_LT(ep0.luma, sp0.luma - 4.0);
    EXPECT_LT(ep0.chroma, sp0.chroma - 4.0);
    EXPECT_LT(dub.luma, sp0.luma - 3.0);
}

// A fresh tape keeps the colour: a flat patch plays back within a few percent (the ACC and
// APC lock the burst; hue and saturation follow).
TEST(Vhs, FreshTapeKeepsColour)
{
    const int w = 160, h = 120;
    for (auto fmt : {PostProcessSettings::VhsFormat::NTSC, PostProcessSettings::VhsFormat::PAL})
        for (const Vec3 c : {Vec3(0.5f, 0.3f, 0.2f), Vec3(0.2f, 0.5f, 0.6f), Vec3(0.7f, 0.7f, 0.2f)})
        {
            PostProcessSettings s = Clean();
            s.vhsFormat = fmt;
            const Played r = Grade(s, Flat(w, h, c), w, h);
            Vec3 m(0.0f);
            int n = 0;
            for (int y = h / 4; y < 3 * h / 4; ++y)
                for (int x = w / 4; x < 3 * w / 4; ++x) { m += Rgb(r.out[static_cast<size_t>(y) * w + x]); ++n; }
            m /= static_cast<float>(n);
            if (Diag()) fmt::print("format {}: in {:.3f} {:.3f} {:.3f} out {:.3f} {:.3f} {:.3f}\n", static_cast<int>(fmt), c.x, c.y, c.z, m.x, m.y, m.z);
            EXPECT_NEAR(m.x, c.x, 0.04f);
            EXPECT_NEAR(m.y, c.y, 0.04f);
            EXPECT_NEAR(m.z, c.z, 0.04f);
        }
}

// Saturated colour does not beat into luma: the playback RF high-pass must keep the
// colour-under (629 kHz NTSC, 627 kHz PAL) out of the FM demodulator, as a real deck's
// band split does (vhs-decode: 1.2 / 1.32 MHz high-pass). A colour-under leak beats with
// the carrier into a luma pattern whose rms the clean deck (no noise) shows directly.
// Bound: a fresh deck's own luma noise (45 dB S/N, ~0.6 IRE rms); a pattern below it is
// hidden by the noise. (The 2nd-order 0.9 MHz high-pass gave 1 to 2 IRE; the tape's own
// intermodulation leaves about 0.2.)
TEST(Vhs, SaturatedColourDoesNotBeatIntoLuma)
{
    const int w = 1280, h = 120;   // wide enough to resolve a beat up to ~10 MHz video
    for (auto fmt : {PostProcessSettings::VhsFormat::NTSC, PostProcessSettings::VhsFormat::PAL})
        for (const Vec3 c : {Vec3(0.2f, 0.2f, 0.2f), Vec3(0.75f, 0.0f, 0.0f), Vec3(0.0f, 0.0f, 0.75f), Vec3(0.75f, 0.0f, 0.75f), Vec3(0.0f, 0.75f, 0.75f)})
        {
            PostProcessSettings s = Clean();
            s.vhsFormat = fmt;
            const Played r = Grade(s, Flat(w, h, c), w, h);
            double sy = 0.0, syy = 0.0;
            int n = 0;
            for (int y = h / 4; y < 3 * h / 4; ++y)
                for (int x = w / 4; x < 3 * w / 4; ++x)
                {
                    const double v = 100.0 * Luma(Rgb(r.out[static_cast<size_t>(y) * w + x]));
                    sy += v; syy += v * v; ++n;
                }
            const double rms = std::sqrt(std::max(syy / n - (sy / n) * (sy / n), 0.0));
            if (Diag()) fmt::print("format {} colour {:.2f} {:.2f} {:.2f}: luma rms {:.2f} IRE\n", static_cast<int>(fmt), c.x, c.y, c.z, rms);
            EXPECT_LT(rms, 0.6) << "format " << static_cast<int>(fmt) << " colour " << c.x << " " << c.y << " " << c.z;
        }
}

// A clogged head plays snow: the spacing loss exp(-2 pi d / lambda) applies to everything
// the head reads, its own track, the neighbours it overlaps and the tape's noise, so with
// the second head lifted ~2 um its lines carry only its preamp noise, which the FM
// demodulator turns into snow across the luma range. (Before, neighbour pickup and tape
// noise skipped the spacing loss and the clogged head's lines came out black.) EP (26 um
// heads on 19.3 um tracks) always overlaps a neighbour. Measured per output row: the
// correlation of luma with the input's vertical bars, and the spread of luma.
TEST(Vhs, CloggedHeadPlaysSnow)
{
    const int w = 320, h = 480;   // one output row per active line: the heads alternate by row
    const std::vector<Half4> in = Image(w, h, [&](int x, int) { return Vec3(((x / 16) & 1) ? 0.8f : 0.1f); });
    PostProcessSettings s;
    s.vhsEnable = true;
    s.vhsSpeed = PostProcessSettings::VhsSpeed::EP;
    s.vhsHeadClog = 1.0f;
    s.vhsWear = 0.0f;
    s.frameIndex = 5;
    const Played r = Grade(s, in, w, h);
    int lost = 0, kept = 0, rows = 0;
    for (int y = h / 8; y < h - h / 8; ++y)
    {
        double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
        for (int x = 0; x < w; ++x)
        {
            const double a = Luma(Rgb(in[static_cast<size_t>(y) * w + x])), b = Luma(Rgb(r.out[static_cast<size_t>(y) * w + x]));
            sa += a; sb += b; saa += a * a; sbb += b * b; sab += a * b;
        }
        const double cov = sab / w - sa / w * sb / w, va = saa / w - sa / w * sa / w, vb = sbb / w - sb / w * sb / w;
        const double corr = cov / std::sqrt(std::max(va * vb, 1e-30));
        lost += corr < 0.3 && std::sqrt(std::max(vb, 0.0)) > 0.15;   // no picture, wide noise
        kept += corr > 0.8;
        ++rows;
    }
    if (Diag()) fmt::print("clogged EP: {} of {} rows snow, {} kept the picture\n", lost, rows, kept);
    EXPECT_GT(lost, rows / 3);   // the clogged head's rows (about half)
    EXPECT_GT(kept, rows / 3);   // the good head still plays
}

// A wide EP head (26 um on a 19.3 um pitch, P = 19.3) centred on track n+1 (tracking 1.0)
// covers 3.35 um of its own track, 3.35 um of n+2 (its own azimuth again) and all of n+1.
// At tracking 0.826 it covers 6.7 um of its own track and all of n+1: the same RF, so about
// the same noise (measured 1.14x: the track curvature and flutter move the head a few um
// along the field, which changes the two overlaps differently). Without the n+2 pickup the
// first case has half the same-azimuth signal: 1.71x.
TEST(Vhs, MistrackedEpHeadPlaysTheSameAzimuthTrack)
{
    const int w = 320, h = 240;
    const std::vector<Half4> in = Image(w, h, [&](int, int) { return Vec3(0.5f); });
    auto noise = [&](float tracking) {
        PostProcessSettings s;
        s.vhsEnable = true;
        s.vhsSpeed = PostProcessSettings::VhsSpeed::EP;
        s.vhsWear = 0.3f;
        s.vhsJitter = 0.0f;
        s.vhsTension = 0.0f;
        s.vhsTracking = tracking;
        s.frameIndex = 5;
        const Played r = Grade(s, in, w, h);
        double sum = 0.0, sum2 = 0.0;
        int n = 0;
        for (int y = h / 8; y < h - h / 8; ++y)
            for (int x = w / 8; x < w - w / 8; ++x)
            {
                const double l = Luma(Rgb(r.out[static_cast<size_t>(y) * w + x]));
                sum += l; sum2 += l * l; ++n;
            }
        return std::sqrt(std::max(sum2 / n - (sum / n) * (sum / n), 0.0));
    };
    const double near = noise(0.826f), onN1 = noise(1.0f);
    if (Diag()) fmt::print("EP luma noise: tracking 0.826 {:.4f}, on n+1 {:.4f}\n", near, onN1);
    EXPECT_LT(onN1, 1.3 * near);
}

// Deterministic per frame: the same frame twice (separate backends, as a frame graded alone
// and in a sequence) is bit-identical; the next frame has new noise and new fields.
TEST(Vhs, DeterministicPerFrame)
{
    const int w = 160, h = 120;
    const std::vector<Half4> in = Image(w, h, [&](int x, int y) { return Vec3(0.3f + 0.4f * x / w, 0.5f, 0.2f + 0.5f * y / h); });
    auto grade = [&](uint32_t frame) {
        PostProcessSettings s;
        s.vhsEnable = true;
        s.vhsWear = 0.8f;
        s.frameIndex = frame;
        s.bloomEnable = false;
        CpuPostProcessBackend b;
        b.Init(w, h);
        std::memcpy(b.InputBuffer(), in.data(), in.size() * sizeof(Half4));
        b.Grade(s);
        return std::vector<Half4>(b.OutputBuffer(), b.OutputBuffer() + in.size());
    };
    const auto a = grade(41), b = grade(41), c = grade(42);
    EXPECT_EQ(std::memcmp(a.data(), b.data(), a.size() * sizeof(Half4)), 0);
    EXPECT_NE(std::memcmp(a.data(), c.data(), a.size() * sizeof(Half4)), 0);
}

// The chain models video R'G'B' (gamma 2.2) whatever the grade's gamma: the app grades with
// gamma 1 (its swapchain encodes), the CLI with 2.2. A linear image graded at gamma 1, then
// encoded, must match the encoded image graded at gamma 2.2 (same seed, so the same noise).
TEST(Vhs, LinearInputMatchesEncodedInput)
{
    const int w = 320, h = 240;
    auto enc = [&](int x, int y) {
        return Vec3(0.1f + 0.8f * x / w, 0.5f + 0.4f * std::sin(0.05f * y), 0.2f + 0.6f * y / h);
    };
    const std::vector<Half4> encoded = Image(w, h, enc);
    const std::vector<Half4> linear = Image(w, h, [&](int x, int y) {
        const Vec3 c = enc(x, y);
        return Vec3(std::pow(c.x, 2.2f), std::pow(c.y, 2.2f), std::pow(c.z, 2.2f));
    });
    PostProcessSettings s;
    s.vhsEnable = true;
    s.vhsWear = 0.6f;
    s.frameIndex = 7;
    s.gamma = 2.2f;
    const Played a = Grade(s, encoded, w, h);
    s.gamma = 1.0f;
    const Played b = Grade(s, linear, w, h);
    EXPECT_EQ(a.F.inExp, 1.0f);   // the CLI path converts nothing
    double sum = 0.0;
    for (size_t i = 0; i < a.out.size(); ++i)
    {
        const Vec3 ca = Rgb(a.out[i]), cb = Rgb(b.out[i]);
        const Vec3 cbEnc(std::pow(std::max(cb.x, 0.0f), 1.0f / 2.2f), std::pow(std::max(cb.y, 0.0f), 1.0f / 2.2f),
                         std::pow(std::max(cb.z, 0.0f), 1.0f / 2.2f));
        sum += double(glm::dot(ca - cbEnc, ca - cbEnc)) / 3.0;
    }
    // Only the half-float storage of the linear image and of the output differ (relative step
    // 2^-11); the limiter and emphasis spread that to about 1.1e-3 RMS (measured). Encoding
    // after the source interpolation instead of per pixel gives 1e-2, no conversion ~1e-1.
    EXPECT_LT(std::sqrt(sum / double(a.out.size())), 2e-3);
}

// Off is off: the stage leaves the graded image alone unless enabled with some wear.
TEST(Vhs, DisabledIsANoOp)
{
    const int w = 64, h = 48;
    const std::vector<Half4> in = Image(w, h, [&](int x, int) { return Vec3(0.1f + 0.01f * x); });
    PostProcessSettings s;
    s.bloomEnable = false;
    CpuPostProcessBackend a, b;
    for (CpuPostProcessBackend* k : {&a, &b})
    {
        k->Init(w, h);
        std::memcpy(k->InputBuffer(), in.data(), in.size() * sizeof(Half4));
    }
    a.Grade(s);
    s.vhsEnable = false;
    s.vhsWear = 1.0f;
    b.Grade(s);
    EXPECT_EQ(std::memcmp(a.OutputBuffer(), b.OutputBuffer(), in.size() * sizeof(Half4)), 0);
}

TEST(Vhs, SettingsJsonRoundTrip)
{
    PostProcessSettings s;
    s.vhsEnable = true;
    s.vhsWear = 0.7f;
    s.vhsFormat = PostProcessSettings::VhsFormat::PAL;
    s.vhsSpeed = PostProcessSettings::VhsSpeed::LP;
    s.vhsGenerations = 3;
    s.vhsTracking = -0.25f;
    s.vhsTension = 2.0f;
    s.vhsJitter = 1.5f;
    s.vhsHeadSwitch = 9.0f;
    s.vhsSharpness = 0.8f;
    s.vhsHeadClog = 0.2f;
    s.vhsNoise = 1.3f;
    s.vhsDisplay = PostProcessSettings::VhsDisplay::LineTBC;
    s.vhsSeed = 77u;
    PostProcessSettings t;
    PostSettingsFromJson(PostSettingsToJson(s), t);
    EXPECT_EQ(t.vhsEnable, s.vhsEnable);
    EXPECT_FLOAT_EQ(t.vhsWear, s.vhsWear);
    EXPECT_EQ(t.vhsFormat, s.vhsFormat);
    EXPECT_EQ(t.vhsSpeed, s.vhsSpeed);
    EXPECT_EQ(t.vhsGenerations, s.vhsGenerations);
    EXPECT_FLOAT_EQ(t.vhsTracking, s.vhsTracking);
    EXPECT_FLOAT_EQ(t.vhsTension, s.vhsTension);
    EXPECT_FLOAT_EQ(t.vhsJitter, s.vhsJitter);
    EXPECT_FLOAT_EQ(t.vhsHeadSwitch, s.vhsHeadSwitch);
    EXPECT_FLOAT_EQ(t.vhsSharpness, s.vhsSharpness);
    EXPECT_FLOAT_EQ(t.vhsHeadClog, s.vhsHeadClog);
    EXPECT_FLOAT_EQ(t.vhsNoise, s.vhsNoise);
    EXPECT_EQ(t.vhsDisplay, s.vhsDisplay);
    EXPECT_EQ(t.vhsSeed, s.vhsSeed);
    // Out-of-range generations are clamped.
    nlohmann::json j = PostSettingsToJson(s);
    j["vhsGenerations"] = 40;
    PostSettingsFromJson(j, t);
    EXPECT_EQ(t.vhsGenerations, 5);
}

// The colour-under chroma is re-locked every line by the AFC/APC loops (burst phase), so drum
// jitter must not leave a hue that swings from band to band down a flat field. About 5 degrees
// is the commonly quoted visible hue error; the residual here is line noise, well below that.
TEST(Vhs, HueSteadyDownAFlatField)
{
    const int w = 320, h = 240;
    PostProcessSettings s;
    s.vhsEnable = true;
    s.vhsWear = 0.3f;
    s.frameIndex = 500;
    const Played r = Grade(s, Flat(w, h, Vec3(0.6f, 0.45f, 0.25f)), w, h);
    std::vector<double> hue;
    for (int y = h / 10; y < h - h / 10; ++y)
    {
        Vec3 m(0.0f);
        for (int x = w / 4; x < 3 * w / 4; ++x) m += Rgb(r.out[static_cast<size_t>(y) * w + x]);
        m /= static_cast<float>(w / 2);
        const float Y = Luma(m);
        hue.push_back(std::atan2(0.877 * (m.x - Y), 0.492 * (m.z - Y)) * 180.0 / 3.14159265358979);
    }
    double mean = 0.0;
    for (double a : hue) mean += a;
    mean /= static_cast<double>(hue.size());
    double rms = 0.0;
    for (double a : hue) rms += (a - mean) * (a - mean);
    rms = std::sqrt(rms / static_cast<double>(hue.size()));
    if (Diag()) fmt::print("  row hue mean {:.1f} deg, rms {:.2f} deg\n", mean, rms);
    EXPECT_LT(rms, 4.0);
}
