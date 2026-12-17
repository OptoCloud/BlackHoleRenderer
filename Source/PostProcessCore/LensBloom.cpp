#include "PostProcessCore/LensBloom.h"
#include "PostProcessCore/PostKernels.h"

#include "Utils/ThreadPool.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace bhr::post {

namespace {

template<class Fn>
void Loop(bool parallel, size_t n, Fn&& fn)
{
    if (parallel)
        bhr::ParallelFor(n, fn);
    else
        for (size_t i = 0; i < n; ++i) fn(i);
}

// Forward twiddles exp(-2 pi i j / n), j < n/2.
std::vector<Cplx> Twiddles(size_t n)
{
    std::vector<Cplx> tw(n / 2);
    for (size_t j = 0; j < n / 2; ++j)
    {
        const double a = -6.283185307179586 * static_cast<double>(j) / static_cast<double>(n);
        tw[j] = Cplx(static_cast<float>(std::cos(a)), static_cast<float>(std::sin(a)));
    }
    return tw;
}

// Fft1D (forward, contiguous) with a twiddle table and plain float products.
void TableFft(Cplx* a, size_t n, const std::vector<Cplx>& tw)
{
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const size_t half = len / 2, step = n / len;
        for (size_t i = 0; i < n; i += len)
            for (size_t k = 0; k < half; ++k)
            {
                const Cplx w = tw[k * step], u = a[i + k], q = a[i + k + half];
                const Cplx v(q.real() * w.real() - q.imag() * w.imag(), q.real() * w.imag() + q.imag() * w.real());
                a[i + k]        = u + v;
                a[i + k + half] = u - v;
            }
    }
}

} // namespace

void RealKernelFft(const std::vector<float>& rows, size_t nx, size_t ny, size_t reach,
                   std::vector<Cplx>& out, bool parallel)
{
    out.assign(nx * ny, Cplx(0.0f, 0.0f));
    const std::vector<Cplx> twX = Twiddles(nx), twY = Twiddles(ny);
    const size_t count = 2 * reach + 1, half = nx / 2 + 1;

    // Rows: two real rows a, b as one complex row a + i b; their spectra come apart by
    // symmetry. Only the columns 0 .. nx/2 are kept.
    Loop(parallel, (count + 1) / 2, [&](size_t pair) {
        const size_t ra = 2 * pair, rb = ra + 1 < count ? ra + 1 : ra;
        std::vector<Cplx> z(nx);
        for (size_t x = 0; x < nx; ++x)
            z[x] = Cplx(rows[ra * nx + x], rb != ra ? rows[rb * nx + x] : 0.0f);
        TableFft(z.data(), nx, twX);
        Cplx* a = out.data() + ((ra + ny - reach) % ny) * nx;
        Cplx* b = rb != ra ? out.data() + ((rb + ny - reach) % ny) * nx : nullptr;
        for (size_t k = 0; k < half; ++k)
        {
            const Cplx p = z[k], q = std::conj(z[(nx - k) % nx]);
            a[k] = Cplx(0.5f * (p.real() + q.real()), 0.5f * (p.imag() + q.imag()));
            if (b)
                b[k] = Cplx(0.5f * (p.imag() - q.imag()), 0.5f * (q.real() - p.real()));
        }
    });

    // Columns, a few at a time through a contiguous block (a stride of one row is a cache
    // miss on every step).
    constexpr size_t kBlock = 8;
    Loop(parallel, (half + kBlock - 1) / kBlock, [&](size_t block) {
        const size_t x0 = block * kBlock, w = std::min(kBlock, half - x0);
        std::vector<Cplx> col(w * ny);
        for (size_t y = 0; y < ny; ++y)
            for (size_t c = 0; c < w; ++c) col[c * ny + y] = out[y * nx + x0 + c];
        for (size_t c = 0; c < w; ++c) TableFft(col.data() + c * ny, ny, twY);
        for (size_t y = 0; y < ny; ++y)
            for (size_t c = 0; c < w; ++c) out[y * nx + x0 + c] = col[c * ny + y];
    });

    // The other columns: a real grid's spectrum is conjugate symmetric.
    Loop(parallel, ny, [&](size_t y) {
        const Cplx* from = out.data() + ((ny - y) % ny) * nx;
        Cplx*       to   = out.data() + y * nx;
        for (size_t x = half; x < nx; ++x) to[x] = std::conj(from[nx - x]);
    });
}

LensBloomGrid LensBloomGridSize(const PostProcessSettings& s, int mw, int mh)
{
    // Padding: the PSF reaches diffractionScale frame heights; the halo is cut at
    // 60 core radii. N >= size + reach keeps the circular convolution linear.
    const float reach = std::max(s.diffractionEnable ? s.diffractionScale : 0.0f,
                                 60.0f * std::max(s.bloomHaloRadius, 1e-4f)) * mh;
    LensBloomGrid g;
    g.nx = NextPow2(static_cast<size_t>(mw + reach) + 2);
    g.ny = NextPow2(static_cast<size_t>(mh + reach) + 2);
    return g;
}

uint64_t LensKernelHash(const PostProcessSettings& s, size_t nx, size_t ny, int mipH)
{
    uint64_t h = LensFlareModelHash(s);
    auto mix = [&](double v) {
        const auto b = std::bit_cast<uint64_t>(v);
        h = (h ^ b) * 1099511628211ull;
    };
    mix(s.diffractionEnable ? 1.0 : 0.0); mix(s.diffractionScale); mix(s.diffractionStrength);
    mix(s.bloomIntensity); mix(s.bloomHaloRadius); mix(double(nx)); mix(double(ny)); mix(double(mipH));
    return h;
}

void BuildLensKernel(const PostProcessSettings& s, size_t nx, size_t ny, int mipH,
                     LensFlareModel& model, std::array<std::vector<Cplx>, 3>& out, bool parallel)
{
    const float fh = static_cast<float>(mipH);      // grid texels per frame height

    // The diffraction pattern, from the same model the flare uses.
    if (s.diffractionEnable && (!model.valid || model.hash != LensFlareModelHash(s)))
        BuildLensFlareModel(s, model);
    const bool diffraction = s.diffractionEnable && !model.psf.empty() && s.diffractionScale > 1e-4f;

    // Stored PSF texel -> fraction of a pixel's flux landing in one grid texel:
    // undo the store scale, then rescale from PSF texel area to grid texel area.
    // Physical gain (kLensBloomDiffractionGain = 1): over the whole image the flare's
    // artistic kFlareDiffractionGain would wash every bright surface out.
    const float psfTexel = 2.0f * s.diffractionScale / static_cast<float>(model.psfDim);
    const float gridTexel = 1.0f / fh;
    const float psfWeight = diffraction
        ? kLensBloomDiffractionGain * s.diffractionStrength / kFlarePsfStoreScale
              * (gridTexel * gridTexel) / (psfTexel * psfTexel)
        : 0.0f;
    // Kernel support: the PSF's half-span, or the halo's reach when that is wider.
    const float  haloR  = std::max(s.bloomHaloRadius, 1e-4f) * fh;           // grid texels
    const float  reachF = std::max(diffraction ? s.diffractionScale * fh : 0.0f, 60.0f * haloR);
    const int    reach  = static_cast<int>(std::min<size_t>(static_cast<size_t>(reachF), std::min(nx, ny) / 2 - 1));

    // Veiling-glare halo: (1 + (r/r0)^2)^-1.5, energy-normalized to bloomIntensity
    // over the support (the center texel is left out: that light stays in the image).
    std::vector<float> halo(static_cast<size_t>(2 * reach + 1) * (2 * reach + 1), 0.0f);
    double haloSum = 0.0;
    for (int dy = -reach; dy <= reach; ++dy)
        for (int dx = -reach; dx <= reach; ++dx)
        {
            const float r2 = static_cast<float>(dx * dx + dy * dy);
            if (r2 == 0.0f || r2 > static_cast<float>(reach) * reach) continue;
            const float q = 1.0f + r2 / (haloR * haloR);
            const float v = 1.0f / (q * std::sqrt(q));
            halo[static_cast<size_t>(dy + reach) * (2 * reach + 1) + (dx + reach)] = v;
            haloSum += v;
        }
    const float haloScale = haloSum > 0.0 ? static_cast<float>(s.bloomIntensity / haloSum) : 0.0f;

    // The spatial kernel, the rows -reach..reach of each channel (kernel origin at column 0,
    // negative offsets wrap to the far end). reach < min(nx, ny) / 2.
    const size_t rowCount = static_cast<size_t>(2 * reach + 1);
    std::array<std::vector<float>, 3> rows;
    for (std::vector<float>& r : rows) r.assign(rowCount * nx, 0.0f);
    Loop(parallel, rowCount, [&](size_t row) {
        const int dy = static_cast<int>(row) - reach;
        for (int dx = -reach; dx <= reach; ++dx)
        {
            const float base = haloScale * halo[row * rowCount + static_cast<size_t>(dx + reach)];
            std::array<float, 3> v = {base, base, base};
            if (psfWeight > 0.0f)
            {
                const Vec2 d(static_cast<float>(dx) / fh, static_cast<float>(dy) / fh);
                const Vec2 puv = d / (2.0f * s.diffractionScale) + Vec2(0.5f);
                const auto psf = SamplePsf(model.psf.data(), model.psfDim, puv);
                for (int ch = 0; ch < 3; ++ch) v[ch] += psfWeight * psf[ch];
            }
            const size_t x = static_cast<size_t>((dx + static_cast<int>(nx)) % static_cast<int>(nx));
            for (int ch = 0; ch < 3; ++ch) rows[ch][row * nx + x] = v[ch];
        }
    });

    for (int ch = 0; ch < 3; ++ch)
        RealKernelFft(rows[ch], nx, ny, static_cast<size_t>(reach), out[ch], parallel);
}

} // namespace bhr::post
