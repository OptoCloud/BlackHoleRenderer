#include "PostProcessCore/LensFlareModel.h"
#include "PostProcessCore/PostKernels.h"
#include "PostProcessCore/Fft.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace bhr::post {

namespace {

constexpr float kPi  = 3.14159265358979323846f;
constexpr float kTau = 6.28318530717958647692f;
// Ripple depth of the blade edges (fraction of the radius), see ApertureCoverage.
constexpr float kApertureEdgeRoughness = 0.012f;

// Forward 2D FFT of the complex pupil field (row-major n*n), returning |F|^2,
// fftshifted so the DC term (the bright core) sits at the grid center.
void Fft2DPowerShifted(std::vector<Cplx> grid, int n, std::vector<float>& outMag2)
{
    auto serial = [](size_t count, auto&& fn) { for (size_t i = 0; i < count; ++i) fn(i); };
    Fft2D(grid, static_cast<size_t>(n), static_cast<size_t>(n), -1, serial);
    outMag2.assign(static_cast<size_t>(n) * n, 0.0f);
    const int h = n / 2;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
        {
            const Cplx& c = grid[static_cast<size_t>(y) * n + x];
            outMag2[static_cast<size_t>((y + h) % n) * n + (x + h) % n] = std::norm(c);
        }
}

// --------------------------------------------------------------------------
// Aperture iris coverage in [0,1] for the FFT raster: same geometry as
// PostProcessCore's ApertureCoord (regular N-gon, bulged blades, lerp to circle),
// but with a ONE-PIXEL antialiased edge. A wide soft edge is an apodization: it
// low-passes the aperture and kills exactly the far streaks we are after.
// `bladeJitter` perturbs each blade's apothem by a few percent - real diaphragms
// are never perfectly regular, which is why real starburst rays differ in
// length and brightness instead of forming a perfect snowflake.
// --------------------------------------------------------------------------
float ApertureCoverage(float dx, float dy, float radius, int blades, float rot,
                       float roundness, float curvature, float bladeJitter, float edgeRoughness)
{
    float r = std::sqrt(dx * dx + dy * dy);
    if (radius <= 1e-6f) return 0.0f;
    float edge = radius;
    if (blades >= 3)
    {
        const float seg  = kTau / static_cast<float>(blades);
        const float half = std::cos(0.5f * seg);
        float       ang  = std::atan2(dy, dx) - rot;
        float       k    = std::floor(ang / seg + 0.5f);
        float       a    = ang - seg * k;
        float       ca   = std::cos(a);
        int         bi   = ((static_cast<int>(k) % blades) + blades) % blades;
        // Deterministic per-blade offset in [-1,1].
        float       jit  = std::sin(static_cast<float>(bi) * 12.9898f + 4.1414f) * 43758.5453f;
        jit = (jit - std::floor(jit)) * 2.0f - 1.0f;
        float       polyR = (ca > 1e-4f) ? (half / ca) * radius : radius;
        polyR *= 1.0f + bladeJitter * jit;
        polyR += std::clamp(curvature, 0.0f, 1.0f) * (radius - polyR);
        edge   = polyR + (radius - polyR) * std::clamp(roundness, 0.0f, 1.0f);
        // Blade-edge roughness: a real stamped blade is not a straight line. A few
        // incommensurate ripples along each edge (a = position along it) spread the
        // edge's diffraction ray sideways, so a ray fans out instead of staying a line.
        const float t = a / (0.5f * seg) + static_cast<float>(bi) * 1.618f;
        const float wav = 0.55f * std::sin(t * 23.0f + 1.3f) + 0.30f * std::sin(t * 57.0f + 4.1f)
                        + 0.15f * std::sin(t * 131.0f + 2.2f);
        edge *= 1.0f + edgeRoughness * wav;
    }
    return std::clamp(edge - r + 0.5f, 0.0f, 1.0f);
}

// --------------------------------------------------------------------------
// Spectral helpers.
// --------------------------------------------------------------------------
// Smooth camera-like spectral sensitivities (one Gaussian lobe per channel, plus
// the red channel's short-wave secondary lobe). Smooth curves matter here: the
// PSF's colour comes from integrating these against a radially scaled pattern,
// and any kink in the curve shows up as a hard coloured ring.
Vec3 SpectralRGB(float lambda)
{
    auto lobe = [](float x, float mu, float sigma) {
        float t = (x - mu) / sigma;
        return std::exp(-0.5f * t * t);
    };
    return Vec3(lobe(lambda, 605.0f, 42.0f) + 0.12f * lobe(lambda, 442.0f, 18.0f),
                lobe(lambda, 545.0f, 40.0f),
                lobe(lambda, 455.0f, 30.0f));
}

// Single-layer quarter-wave AR-coating reflectance at one wavelength. n_c is the
// coating index (MgF2 ~ 1.38), n_g the glass, designed at lambda0. This is what
// gives ghosts their characteristic purple/green tints (residual coating color).
float CoatingReflectance(float lambda, float lambda0, float n_c, float n_g)
{
    const float n0 = 1.0f;
    float r1 = (n0 - n_c) / (n0 + n_c);
    float r2 = (n_c - n_g) / (n_c + n_g);
    // Quarter-wave optical thickness at lambda0 -> phase delta = (pi/2)(lambda0/lambda).
    float delta = 0.5f * kPi * (lambda0 / lambda);
    float cosd  = std::cos(2.0f * delta);
    // |(r1 + r2 e^{-2i delta}) / (1 + r1 r2 e^{-2i delta})|^2
    float num = r1 * r1 + r2 * r2 + 2.0f * r1 * r2 * cosd;
    float den = 1.0f + r1 * r1 * r2 * r2 + 2.0f * r1 * r2 * cosd;
    return num / std::max(den, 1e-6f);
}

Vec3 CoatingTint(float lambda0, float n_g)
{
    const float n_c = 1.38f;
    Vec3 t(CoatingReflectance(650.0f, lambda0, n_c, n_g),
           CoatingReflectance(550.0f, lambda0, n_c, n_g),
           CoatingReflectance(450.0f, lambda0, n_c, n_g));
    float m = std::max(t.x, std::max(t.y, t.z));
    return (m > 1e-6f) ? t / m : Vec3(1.0f);
}

// --------------------------------------------------------------------------
// Built-in parametric lens (aperture-driven design — no external prescription).
// Each surface: radius of curvature R (mm, 0 = flat), thickness to the next
// surface (mm), and the refractive index of the medium AFTER the surface (1 air).
// A representative compound lens; absolute values only set the ghost spread,
// which is renormalized below, so the look is driven by the aperture controls.
// --------------------------------------------------------------------------
struct Surface { float R; float t; float n; };

const Surface kLens[] = {
    {  30.0f,  8.0f, 1.62f },
    { -52.0f,  3.0f, 1.00f },
    {  24.0f,  9.0f, 1.60f },
    { -38.0f,  5.0f, 1.00f },   // aperture region
    {  62.0f,  6.0f, 1.58f },
    { -34.0f, 42.0f, 1.00f },   // last surface -> sensor
};
constexpr int kNumSurfaces = static_cast<int>(sizeof(kLens) / sizeof(kLens[0]));

// 2x2 ray-transfer matrix acting on (y, V) with V = n*u (optical invariant form,
// so all matrices are unit-determinant and translations carry the 1/n).
struct Mat2 { float a, b, c, d; };
inline Mat2 Mul(const Mat2& m2, const Mat2& m1)  // apply m1 first
{
    return { m2.a * m1.a + m2.b * m1.c, m2.a * m1.b + m2.b * m1.d,
             m2.c * m1.a + m2.d * m1.c, m2.c * m1.b + m2.d * m1.d };
}
inline Mat2 Translate(float t, float n) { return { 1.0f, t / n, 0.0f, 1.0f }; }
inline Mat2 Refract(float R, float n1, float n2)
{
    float c = (R != 0.0f) ? -(n2 - n1) / R : 0.0f;
    return { 1.0f, 0.0f, c, 1.0f };
}
inline Mat2 Reflect(float R, float n)   // mirror power 2n/R
{
    float c = (R != 0.0f) ? -2.0f * n / R : 0.0f;
    return { 1.0f, 0.0f, c, 1.0f };
}
inline float MediumBefore(int k) { return (k == 0) ? 1.0f : kLens[k - 1].n; }

// Direct (no-reflection) entrance->sensor matrix, for normalizing ghost offsets.
Mat2 DirectMatrix()
{
    Mat2 m{ 1, 0, 0, 1 };
    m = Mul(Refract(kLens[0].R, 1.0f, kLens[0].n), m);
    for (int k = 1; k < kNumSurfaces; ++k)
    {
        m = Mul(Translate(kLens[k - 1].t, kLens[k - 1].n), m);
        m = Mul(Refract(kLens[k].R, MediumBefore(k), kLens[k].n), m);
    }
    m = Mul(Translate(kLens[kNumSurfaces - 1].t, kLens[kNumSurfaces - 1].n), m); // to sensor
    return m;
}

// Unfolded ghost matrix for the reflective pair (i,j), i<j: forward to surface j,
// reflect, backward to surface i, reflect, forward to the sensor. Reflections are
// "unfolded" into the cascade so every translation is a positive gap.
Mat2 GhostMatrix(int i, int j)
{
    Mat2 m{ 1, 0, 0, 1 };
    // Forward: entrance -> surface j (refract 0..j-1), reflect at j.
    m = Mul(Refract(kLens[0].R, 1.0f, kLens[0].n), m);
    for (int k = 1; k < j; ++k)
    {
        m = Mul(Translate(kLens[k - 1].t, kLens[k - 1].n), m);
        m = Mul(Refract(kLens[k].R, MediumBefore(k), kLens[k].n), m);
    }
    m = Mul(Translate(kLens[j - 1].t, kLens[j - 1].n), m);
    m = Mul(Reflect(kLens[j].R, MediumBefore(j)), m);

    // Backward: surface j -> surface i (reversed refraction), reflect at i.
    for (int k = j - 1; k >= i; --k)
    {
        m = Mul(Translate(kLens[k].t, kLens[k].n), m);   // gap (k, k+1)
        if (k > i)
            m = Mul(Refract(kLens[k].R, kLens[k].n, MediumBefore(k)), m); // reversed
        else
            m = Mul(Reflect(kLens[i].R, MediumBefore(i)), m);
    }

    // Forward again: surface i -> sensor (refract i+1..last), translate to sensor.
    for (int k = i + 1; k < kNumSurfaces; ++k)
    {
        m = Mul(Translate(kLens[k - 1].t, kLens[k - 1].n), m);
        m = Mul(Refract(kLens[k].R, MediumBefore(k), kLens[k].n), m);
    }
    m = Mul(Translate(kLens[kNumSurfaces - 1].t, kLens[kNumSurfaces - 1].n), m);
    return m;
}

uint64_t HashFloat(uint64_t h, float v)
{
    const auto bits = std::bit_cast<uint32_t>(v);
    return (h ^ bits) * 1099511628211ull;
}

} // namespace

uint64_t LensFlareModelHash(const PostProcessSettings& s)
{
    uint64_t h = 1469598103934665603ull;
    h = HashFloat(h, static_cast<float>(s.apertureBlades));
    h = HashFloat(h, s.apertureRotation);
    h = HashFloat(h, s.apertureRoundness);
    h = HashFloat(h, s.apertureCurvature);
    h = HashFloat(h, s.ghostDispersion);
    h = HashFloat(h, s.diffractionEnable ? 1.0f : 0.0f);
    h = HashFloat(h, s.ghostsEnable ? 1.0f : 0.0f);
    h = HashFloat(h, s.diffractionSoftness);
    h = HashFloat(h, s.lensDustEnable ? s.lensDust : 0.0f);
    h = HashFloat(h, s.lensSmudgeEnable ? s.lensSmudge : 0.0f);
    h = HashFloat(h, static_cast<float>(s.lensDirtSeed));
    return h;
}

void BuildLensFlareModel(const PostProcessSettings& s, LensFlareModel& out)
{
    const int n = kFlarePsfDim;
    out.psfDim = n;
    out.hash   = LensFlareModelHash(s);
    out.valid  = true;

    // ---- Diffraction PSF ------------------------------------------------
    // Fraunhofer diffraction of the iris: |FFT(aperture)|^2 at a reference
    // wavelength, then integrated over the visible spectrum (the pattern scales
    // linearly with wavelength), energy-normalized, core removed, windowed.
    out.psf.assign(static_cast<size_t>(n) * n, Half4{});
    if (s.diffractionEnable)
    {
        // FFT grid is 2x the PSF so the longest wavelength (which samples the
        // reference pattern closer in... and the shortest further OUT, up to
        // ~1.4x the PSF half-width) always stays inside the transform.
        const int   N   = 2 * n;
        const float c0  = N * 0.5f;                 // DC lands at N/2 after fftshift
        const float apR = N * 0.20f;                // big iris -> tight core, long thin rays
        // The pupil: the iris (amplitude) times the front element's dirt. Dust grains
        // are opaque specks; a fingerprint smudge is a field of oily ridges that
        // delays the light passing through it (a phase grating). Both live in the
        // pupil plane, so they act on EVERY source alike through the PSF: dust adds a
        // wide faint haze, ridges throw soft streaks across their own direction.
        std::vector<float> amp(static_cast<size_t>(N) * N, 0.0f), phase(static_cast<size_t>(N) * N, 0.0f);
        for (int y = 0; y < N; ++y)
            for (int x = 0; x < N; ++x)
                amp[static_cast<size_t>(y) * N + x] =
                    ApertureCoverage(x - c0, y - c0, apR, s.apertureBlades, s.apertureRotation,
                                     s.apertureRoundness, s.apertureCurvature, 0.035f, kApertureEdgeRoughness);
        uint32_t rng = 0x9E3779B9u ^ (s.lensDirtSeed * 2654435761u);
        auto rnd = [&]() {                       // [0,1), xorshift
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            return static_cast<float>(rng >> 8) * (1.0f / 16777216.0f);
        };
        auto inPupil = [&](float& px, float& py) {
            const float rr = apR * std::sqrt(rnd()), th = kTau * rnd();
            px = c0 + rr * std::cos(th); py = c0 + rr * std::sin(th);
        };
        const int grains = static_cast<int>(std::lround(std::clamp(s.lensDustEnable ? s.lensDust : 0.0f, 0.0f, 4.0f) * 2000.0f));
        for (int g = 0; g < grains; ++g)
        {
            float gx, gy; inPupil(gx, gy);
            const float gr = 0.6f + 2.4f * rnd() * rnd();          // mostly tiny, a few larger
            const int   ext = static_cast<int>(std::ceil(gr + 1.0f));
            for (int y = static_cast<int>(gy) - ext; y <= static_cast<int>(gy) + ext; ++y)
                for (int x = static_cast<int>(gx) - ext; x <= static_cast<int>(gx) + ext; ++x)
                {
                    if (x < 0 || y < 0 || x >= N || y >= N) continue;
                    const float d = std::hypot(x - gx, y - gy);
                    amp[static_cast<size_t>(y) * N + x] *= std::clamp(d - gr + 0.5f, 0.0f, 1.0f);
                }
        }
        // Many small ridge patches of varying spacing and direction: one regular grating
        // would throw a crisp rainbow copy of every bright source; a real print does not.
        const int smudges = (s.lensSmudgeEnable && s.lensSmudge > 0.0f) ? 10 + static_cast<int>(rnd() * 8.0f) : 0;
        for (int m = 0; m < smudges; ++m)
        {
            float cx, cy; inPupil(cx, cy);
            const float th     = kTau * rnd();
            const float ux = std::cos(th), uy = std::sin(th);            // along the ridges
            const float la     = apR * (0.10f + 0.15f * rnd());          // envelope half-length
            const float lb     = apR * (0.05f + 0.08f * rnd());          // half-width
            const float bend   = la * (2.0f + 4.0f * rnd());             // ridge curvature radius
            const float period = N * (0.006f + 0.004f * rnd());          // ~ 0.5 mm ridges on a 25 mm pupil
            const float ph0    = kTau * rnd();
            const float a      = 1.0f * s.lensSmudge;                    // peak phase, rad
            const float ccx = cx - uy * bend, ccy = cy + ux * bend;      // centre of the ridge arcs
            const int x0 = std::max(0, static_cast<int>(cx - la - lb)), x1 = std::min(N - 1, static_cast<int>(cx + la + lb));
            const int y0 = std::max(0, static_cast<int>(cy - la - lb)), y1 = std::min(N - 1, static_cast<int>(cy + la + lb));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                {
                    const float dx = x - cx, dy = y - cy;
                    const float along = dx * ux + dy * uy, across = -dx * uy + dy * ux;
                    const float env = std::exp(-(along * along) / (la * la) - (across * across) / (lb * lb));
                    if (env < 1e-3f) continue;
                    const float u = std::hypot(x - ccx, y - ccy);
                    // Spacing drifts across the patch (chirp) and the ridges wobble, as in a print.
                    const float chirp = 1.0f + 0.35f * std::sin(1.7f * along / la + ph0) + 0.2f * std::sin(2.9f * across / lb);
                    phase[static_cast<size_t>(y) * N + x] += a * env * std::sin(kTau * u / (period * chirp) + ph0);
                }
        }
        std::vector<Cplx> pupil(static_cast<size_t>(N) * N);
        for (size_t i = 0; i < pupil.size(); ++i)
            pupil[i] = std::polar(amp[i], phase[i]);

        std::vector<float> mag2;
        Fft2DPowerShifted(std::move(pupil), N, mag2);

        auto sampleP = [&](float fx, float fy) -> float {
            if (fx < 0.0f || fy < 0.0f || fx >= N - 1 || fy >= N - 1) return 0.0f;
            int   x0 = static_cast<int>(fx), y0 = static_cast<int>(fy);
            float tx = fx - x0, ty = fy - y0;
            const float* r0 = &mag2[static_cast<size_t>(y0) * N + x0];
            const float* r1 = r0 + N;
            return (r0[0] + (r0[1] - r0[0]) * tx) * (1.0f - ty) + (r1[0] + (r1[1] - r1[0]) * tx) * ty;
        };

        // Spectral integration. For a pixel at radius r, wavelength lambda reads the
        // reference pattern at r * (lambdaRef / lambda): a radial line segment. It
        // is integrated CONTINUOUSLY (step <= 1 FFT px) rather than at a handful of
        // wavelengths - a sparse set beats against the ~2.5 px diffraction rings and
        // produces exactly the moire the previous 7-sample version showed.
        const float lambdaRef = 550.0f;
        const float sMin = lambdaRef / 700.0f, sMax = lambdaRef / 400.0f;
        const float hc   = n * 0.5f;
        std::vector<Vec3> rgb(static_cast<size_t>(n) * n, Vec3(0.0f));
        double total = 0.0;
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
            {
                const float px = x + 0.5f - hc, py = y + 0.5f - hc;
                const float r  = std::sqrt(px * px + py * py);
                const int   steps = std::clamp(static_cast<int>(std::ceil(r * (sMax - sMin))) + 1, 6, 160);
                Vec3 acc(0.0f), wsum(0.0f);
                for (int k = 0; k < steps; ++k)
                {
                    // Uniform in s: the s^2 intensity scaling of the pattern cancels
                    // the d(lambda) = lambdaRef/s^2 ds Jacobian, leaving plain weights.
                    float sc = sMin + (sMax - sMin) * (k + 0.5f) / steps;
                    Vec3  w  = SpectralRGB(lambdaRef / sc);
                    acc  += w * sampleP(c0 + px * sc, c0 + py * sc);
                    wsum += w;
                }
                rgb[static_cast<size_t>(y) * n + x] = acc / wsum;
            }

        // Aberrations, defocus and the sensor's own blur: a real lens does not image
        // the diffraction pattern perfectly, and the error grows away from the axis of
        // the pattern. sigma(r) = 0.6 px + softness * r, built from a few Gaussian
        // levels and interpolated per texel, so a ray is crisp at the source and a
        // soft fan further out instead of a ruled line to the edge.
        if (s.diffractionSoftness > 0.0f)
        {
            constexpr int kLevels = 7;
            const float   sig[kLevels] = {0.6f, 1.2f, 2.4f, 4.8f, 9.6f, 19.2f, 38.4f};
            std::vector<std::vector<Vec3>> lv(kLevels);
            for (int l = 0; l < kLevels; ++l)
            {
                const int R = static_cast<int>(std::ceil(3.0f * sig[l]));
                std::vector<float> k(2 * R + 1);
                float ks = 0.0f;
                for (int i = -R; i <= R; ++i) ks += k[i + R] = std::exp(-0.5f * i * i / (sig[l] * sig[l]));
                for (float& v : k) v /= ks;
                std::vector<Vec3> tmp(rgb.size(), Vec3(0.0f));
                lv[l].assign(rgb.size(), Vec3(0.0f));
                for (int y = 0; y < n; ++y)
                    for (int x = 0; x < n; ++x)
                    {
                        Vec3 a(0.0f);
                        for (int i = -R; i <= R; ++i)
                            if (x + i >= 0 && x + i < n) a += k[i + R] * rgb[static_cast<size_t>(y) * n + x + i];
                        tmp[static_cast<size_t>(y) * n + x] = a;
                    }
                for (int y = 0; y < n; ++y)
                    for (int x = 0; x < n; ++x)
                    {
                        Vec3 a(0.0f);
                        for (int i = -R; i <= R; ++i)
                            if (y + i >= 0 && y + i < n) a += k[i + R] * tmp[static_cast<size_t>(y + i) * n + x];
                        lv[l][static_cast<size_t>(y) * n + x] = a;
                    }
            }
            for (int y = 0; y < n; ++y)
                for (int x = 0; x < n; ++x)
                {
                    const float px = x + 0.5f - hc, py = y + 0.5f - hc;
                    const float sg = 0.6f + s.diffractionSoftness * std::sqrt(px * px + py * py);
                    const float f  = std::clamp(std::log2(sg / sig[0]), 0.0f, static_cast<float>(kLevels - 1) - 1e-3f);
                    const int   l0 = static_cast<int>(f);
                    const size_t i = static_cast<size_t>(y) * n + x;
                    rgb[i] = glm::mix(lv[l0][i], lv[l0 + 1][i], f - static_cast<float>(l0));
                }
        }
        for (const Vec3& v : rgb) total += v.y;

        // Energy-normalize (sum = 1), THEN drop the core and window the rim. The
        // core is the in-focus image of the source, which the frame already holds -
        // adding it again would double the source. The window fades the PSF to zero
        // before its square boundary so no box edge can ever show.
        const float norm     = (total > 0.0) ? static_cast<float>(1.0 / total) : 0.0f;
        const float airy     = 1.22f * N / (2.0f * apR);      // first-null radius, px
        const float coreR    = 2.0f * airy;
        const float storeMax = 60000.0f;                       // stay below half's 65504
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
            {
                const float px = x + 0.5f - hc, py = y + 0.5f - hc;
                const float r  = std::sqrt(px * px + py * py);
                // Squared: the unsuppressed core is ~300x brighter than the first ring,
                // so a plain 1-exp() roll-off still leaves a visible central spike.
                float core = 1.0f - std::exp(-(r * r) / (coreR * coreR));
                core *= core;
                float tw   = std::clamp((1.0f - r / hc) / 0.30f, 0.0f, 1.0f);
                float win  = tw * tw * (3.0f - 2.0f * tw);
                Vec3  v    = rgb[static_cast<size_t>(y) * n + x] * (norm * core * win * kFlarePsfStoreScale);
                v = glm::min(v, Vec3(storeMax));
                out.psf[static_cast<size_t>(y) * n + x] = geo::ToHalf4(v, 1.0f);
            }
    }

    // ---- Ghost table ----------------------------------------------------
    out.ghosts.clear();
    if (s.ghostsEnable)
    {
        const Mat2  direct = DirectMatrix();
        const float bDir   = (std::fabs(direct.b) > 1e-6f) ? direct.b : 1e-6f;

        struct Raw { float axial, mag, intensity; Vec3 tint; };
        std::vector<Raw> raw;
        int pairIndex = 0;
        const int totalPairs = kNumSurfaces * (kNumSurfaces - 1) / 2;
        for (int i = 0; i < kNumSurfaces; ++i)
            for (int j = i + 1; j < kNumSurfaces; ++j)
            {
                Mat2  g = GhostMatrix(i, j);
                float f = g.b / bDir;            // transverse position factor vs. the real image

                // Two-bounce Fresnel reflectance (normal incidence) at i and j.
                auto fresnel = [](int k) {
                    float n1 = MediumBefore(k), n2 = kLens[k].n;
                    float r = (n1 - n2) / (n1 + n2);
                    return r * r;
                };
                float refl = fresnel(i) * fresnel(j);

                // Per-pair AR-coating design wavelength -> tint, spread by dispersion.
                float frac    = (totalPairs > 1) ? static_cast<float>(pairIndex) / (totalPairs - 1) : 0.5f;
                float lambda0 = 550.0f + (frac - 0.5f) * 220.0f * std::clamp(s.ghostDispersion, 0.0f, 2.0f);
                float n_g     = 0.5f * (kLens[i].n + kLens[j].n);
                if (n_g < 1.05f) n_g = 1.55f;   // both faces in air -> use a glassy default
                Vec3  tint    = CoatingTint(lambda0, n_g);

                raw.push_back({ 1.0f - f, std::fabs(g.a), refl, tint });
                ++pairIndex;
            }

        // Normalize the raw paraxial spreads into frame-friendly ranges so the
        // ghost chain fills the screen regardless of the lens' absolute scale.
        float axMin = 1e9f, axMax = -1e9f, magMax = 0.0f, refMax = 0.0f;
        for (const Raw& r : raw)
        {
            axMin  = std::min(axMin, r.axial);
            axMax  = std::max(axMax, r.axial);
            magMax = std::max(magMax, r.mag);
            refMax = std::max(refMax, r.intensity);
        }
        float axRange = std::max(axMax - axMin, 1e-3f);

        // Cheap deterministic per-ghost variation in [0,1).
        auto hash01 = [](int k, float salt) {
            float v = std::sin(static_cast<float>(k) * 78.233f + salt) * 43758.5453f;
            return v - std::floor(v);
        };

        int count = std::min(static_cast<int>(raw.size()), kMaxFlareGhosts);
        for (int k = 0; k < count; ++k)
        {
            const Raw& r = raw[k];
            FlareGhost gh;
            // Axial placement across the source->center line and beyond: real ghost
            // trains run from behind the source, through the center, out the far side.
            gh.axial  = -0.35f + 2.10f * (r.axial - axMin) / axRange;
            // Marginal magnification sets the size. The curve is skewed small: most
            // ghosts of a real lens are little, with a couple of large faint veils.
            float t   = (magMax > 1e-6f) ? r.mag / magMax : 0.5f;
            gh.radius = 0.012f + 0.26f * t * t;
            // Relative two-bounce reflectance. sqrt compresses the (physically huge)
            // spread so more than one or two ghosts survive; the 1/area term in the
            // evaluator then makes the large ones faint on its own.
            gh.intensity = (refMax > 1e-9f) ? std::sqrt(std::min(r.intensity / refMax, 1.0f)) : 0.0f;
            gh.tint      = r.tint;
            // Large ghosts are far from focus: soft edged and evenly filled. Small
            // ones sit near a caustic: crisp, often with a bright rim.
            gh.softness  = 0.06f + 0.55f * t + 0.10f * hash01(k, 1.7f);
            gh.ring      = (1.0f - t) * hash01(k, 5.3f);
            gh.chroma    = 0.015f + 0.05f * hash01(k, 9.1f) * std::clamp(s.ghostDispersion, 0.0f, 2.0f);
            out.ghosts.push_back(gh);
        }
    }
}

int ExtractFlareEmitters(const Half4* hdr, int w, int h, const PostProcessSettings& s,
                         FlareEmitter* out, int maxOut)
{
    if (out == nullptr || maxOut <= 0 || w <= 0 || h <= 0) return 0;

    const float expo   = std::exp2(s.exposureEV);
    const int   maxAuto = std::clamp(s.maxAutoSources, 0,
                                     std::min(maxOut, kMaxFlareEmitters));

    // --- Optional auto sources: UNRESOLVED points only (off by default). ---
    // Ghosts and the starburst are the lens response to a point; an extended or
    // elongated source (e.g. the thin bright fold line of a disk near the
    // horizon) must NOT become a point emitter, its true flare is the image
    // convolved with the ghost/PSF (a smear that bloom-like glare covers). The
    // old blob clustering turned such lines into chains of crisp ghosts and
    // starbursts. A candidate here must be:
    //   1. a strict local maximum (3x3) above sourceThreshold (post-exposure);
    //   2. well above its local background (ring median of an 11x11 window), so
    //      a bright patch on a bright surface does not qualify;
    //   3. COMPACT: >= kCompactFraction of the above-background energy in the
    //      9x9 neighbourhood sits inside the 5x5 core (radius ~2 px). A
    //      1-px-wide line keeps only ~5/9 of its energy in the core and a disk
    //      even less, so both are rejected; a point (PSF sigma <~1 px) keeps
    //      >90%.
    // Survivors are ranked by peak luminance and the brightest maxAutoSources
    // kept. Their flux is integrated over the 5x5 core with the soft knee.
    int count = 0;
    if (s.autoSourcesEnable && maxAuto > 0 && w >= 11 && h >= 11)
    {
        constexpr int   kR = 5;                    // window half-size (11x11)
        constexpr float kCompactFraction = 0.85f;
        constexpr float kPeakOverBg      = 0.5f;   // (peak-bg) must exceed this fraction of peak

        std::vector<float> L(static_cast<size_t>(w) * h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                Vec4  px  = LoadHalf4(hdr, x, y, w);
                float lum = (px.x * 0.2126f + px.y * 0.7152f + px.z * 0.0722f) * expo;
                L[static_cast<size_t>(y) * w + x] = std::isfinite(lum) ? lum : 0.0f;
            }
        auto Lat = [&](int x, int y) { return L[static_cast<size_t>(y) * w + x]; };

        struct Cand { float peak; FlareEmitter e; };
        std::vector<Cand> cand;
        float ring[8 * kR];
        const float pixArea = 1.0f / (static_cast<float>(h) * h);   // frame-height^2 units

        for (int y = kR; y < h - kR; ++y)
            for (int x = kR; x < w - kR; ++x)
            {
                const float l = Lat(x, y);
                if (!(l > s.sourceThreshold)) continue;

                bool isMax = true;
                for (int dy = -1; dy <= 1 && isMax; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                    {
                        if (dx == 0 && dy == 0) continue;
                        float n = Lat(x + dx, y + dy);
                        // Ties broken by scan order so a flat plateau yields one max at most.
                        if (n > l || (n == l && (dy < 0 || (dy == 0 && dx < 0)))) { isMax = false; break; }
                    }
                if (!isMax) continue;

                int nr = 0;
                for (int k = -kR; k <= kR; ++k)
                {
                    ring[nr++] = Lat(x + k, y - kR);
                    ring[nr++] = Lat(x + k, y + kR);
                }
                for (int k = -kR + 1; k <= kR - 1; ++k)
                {
                    ring[nr++] = Lat(x - kR, y + k);
                    ring[nr++] = Lat(x + kR, y + k);
                }
                std::nth_element(ring, ring + nr / 2, ring + nr);
                const float bg = ring[nr / 2];
                if (l - bg < kPeakOverBg * l) continue;

                float core = 0.0f, total = 0.0f;
                Vec3  flux(0.0f);
                for (int dy = -(kR - 1); dy <= kR - 1; ++dy)
                    for (int dx = -(kR - 1); dx <= kR - 1; ++dx)
                    {
                        float ex = std::fmax(Lat(x + dx, y + dy) - bg, 0.0f);
                        total += ex;
                        if (std::abs(dx) <= 2 && std::abs(dy) <= 2)
                        {
                            core += ex;
                            float lp = Lat(x + dx, y + dy);
                            if (ex > 0.0f && lp > 0.0f)
                            {
                                Vec4 c4 = LoadHalf4(hdr, x + dx, y + dy, w);
                                flux += Vec3(c4.x, c4.y, c4.z) * (expo * ex / lp);
                            }
                        }
                    }
                if (!(total > 0.0f) || core < kCompactFraction * total) continue;

                // Soft knee: only the excess over the threshold feeds the flare,
                // so a source crossing the threshold fades in instead of popping.
                flux *= (1.0f - s.sourceThreshold / l) * pixArea;
                FlareEmitter e;
                e.uv     = Vec2((x + 0.5f) / w, (y + 0.5f) / h);
                e.color  = flux;
                e.lum    = flux.x * 0.2126f + flux.y * 0.7152f + flux.z * 0.0722f;
                e.radius = 0.0f;                    // unresolved by construction
                cand.push_back({l, e});
            }
        std::sort(cand.begin(), cand.end(),
                  [](const Cand& p, const Cand& q) { return p.peak > q.peak; });
        for (const Cand& c : cand)
        {
            if (count >= maxAuto || count >= maxOut) break;
            out[count++] = c.e;
        }
    }

    // --- Explicit point lights (app auto-detect + manual add / CLI). ---
    // Given as a radiance; a point has no area, so it gets the nominal footprint.
    const int nLights = std::clamp(s.flareLightCount, 0, kMaxFlareLights);
    for (int i = 0; i < nLights && count < maxOut; ++i)
    {
        Vec3 c = s.flareLightColor[i] * (expo * kFlarePointLightArea);
        FlareEmitter e;
        e.uv    = s.flareLightUV[i];
        e.color = c;
        e.lum   = c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f;
        out[count++] = e;
    }
    return count;
}

} // namespace bhr::post
