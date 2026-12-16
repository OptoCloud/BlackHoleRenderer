#include "PostProcessCore/LensBloom.h"
#include "PostProcessCore/PostKernels.h"

#include "Utils/ThreadPool.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bhr::post {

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
        uint64_t b; std::memcpy(&b, &v, sizeof(b));
        h = (h ^ b) * 1099511628211ull;
    };
    mix(s.diffractionEnable ? 1.0 : 0.0); mix(s.diffractionScale); mix(s.diffractionStrength);
    mix(s.bloomIntensity); mix(s.bloomHaloRadius); mix(double(nx)); mix(double(ny)); mix(double(mipH));
    return h;
}

void BuildLensKernel(const PostProcessSettings& s, size_t nx, size_t ny, int mipH,
                     LensFlareModel& model, std::array<std::vector<Cplx>, 3>& out)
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

    for (int ch = 0; ch < 3; ++ch)
    {
        std::vector<Cplx>& k = out[ch];
        k.assign(nx * ny, Cplx(0.0f, 0.0f));
        for (int dy = -reach; dy <= reach; ++dy)
            for (int dx = -reach; dx <= reach; ++dx)
            {
                float v = haloScale * halo[static_cast<size_t>(dy + reach) * (2 * reach + 1) + (dx + reach)];
                if (psfWeight > 0.0f)
                {
                    const Vec2 d(static_cast<float>(dx) / fh, static_cast<float>(dy) / fh);
                    const Vec2 puv = d / (2.0f * s.diffractionScale) + Vec2(0.5f);
                    v += psfWeight * SamplePsf(model.psf.data(), model.psfDim, puv)[ch];
                }
                // Kernel origin at (0,0), negative offsets wrap to the far end.
                const size_t x = static_cast<size_t>((dx + static_cast<int>(nx)) % static_cast<int>(nx));
                const size_t y = static_cast<size_t>((dy + static_cast<int>(ny)) % static_cast<int>(ny));
                k[y * nx + x] = Cplx(v, 0.0f);
            }
        Fft2D(k, nx, ny, -1, [](size_t n, auto&& fn) { bhr::ParallelFor(n, fn); });
    }
}

} // namespace bhr::post
