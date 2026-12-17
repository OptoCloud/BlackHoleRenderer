#include "PostProcessCore/LensFlareModel.h"
#include "PostProcessCore/PostKernels.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace bhr::post {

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
