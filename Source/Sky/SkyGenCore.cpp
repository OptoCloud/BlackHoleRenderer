#include "Sky/SkyGenCore.h"

#include "Sky/SkyModel.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <thread>

namespace bhr::sky {

namespace {

inline float saturate(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
inline float luma(const Vec3& c) { return c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f; }

// Galactic (lon, sinB) -> world direction, in the SkyModel frame.
inline Vec3 GalacticDir(float lon, float sinB)
{
    const float cb = std::sqrt(std::max(0.0f, 1.0f - sinB * sinB));
    return model::SkyCentre() * (cb * std::cos(lon)) + model::SkyEast() * (cb * std::sin(lon))
         + model::SkyPole() * sinB;
}

} // namespace

std::vector<CatalogStar> GenerateStarCatalog(int count, uint32_t seed)
{
    std::vector<CatalogStar> stars;
    if (count <= 0) return stars;
    stars.reserve(static_cast<size_t>(count));

    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    std::normal_distribution<float>       gauss(0.0f, 1.0f);

    // Apparent-magnitude counts: N(<m) ~ 10^(0.51 m), the observed slope for the
    // naked-eye-to-binocular range. Inverted analytically to sample m.
    const float kSlope = 0.51f;
    const float magMin = -1.5f, magMax = 11.5f;
    auto sampleMag = [&](float lo, float hi) {
        const float a = std::pow(10.0f, kSlope * lo), b = std::pow(10.0f, kSlope * hi);
        return std::log10(a + u01(rng) * (b - a)) / kSlope;
    };

    // Magnitude -> display brightness. A true 10^(-0.4 m) law spans 5 decades over
    // this range: the faint carpet would sit far below visibility while Sirius
    // clipped. The 0.5 exponent compresses that the way film/eye response does,
    // keeping the brightest few genuinely HDR (bloom + flare pick them up).
    auto magToBrightness = [](float m) { return 6.0f * std::pow(10.0f, -0.4f * 0.50f * m); };

    // Visible-sample spectral mix. NOT the volume-complete mix (76% M dwarfs): a
    // magnitude-limited sample is dominated by luminous A/B stars and K giants,
    // which is why the real night sky is blue-white and amber, not red.
    struct SpectralBin { float cumProb, bvMin, bvMax; };
    const SpectralBin bins[] = {
        { 0.08f, -0.30f, 0.00f }, { 0.24f, 0.00f, 0.30f }, { 0.40f, 0.30f, 0.58f },
        { 0.56f, 0.58f, 0.81f },  { 0.84f, 0.81f, 1.40f }, { 1.00f, 1.40f, 1.90f },
    };
    auto colorFromBV = [](float bv) {
        const float teff = 7000.0f / (bv + 0.56f);              // Jensen et al., Eq. 8
        Vec3 c = BlackbodyToRGB(teff);
        c = glm::mix(Vec3(1.0f), c, 0.78f);                     // star colours are subtle
        return c / std::max(luma(c), 1e-3f);                    // unit luminance
    };
    auto sampleBV = [&]() {
        const float spec = u01(rng);
        for (const SpectralBin& b : bins)
            if (spec <= b.cumProb) return b.bvMin + u01(rng) * (b.bvMax - b.bvMin);
        return 0.65f;
    };

    // Dim + redden by the dust column. Nearby (bright) stars sit in front of most
    // of the dust; distant (faint) ones are behind all of it.
    auto emit = [&](const Vec3& dir, float mag, float bv) {
        const float depth = saturate((mag - 2.0f) / 6.0f);
        const Vec3  T     = model::SkyDustTransmission(model::SkyDustTau(dir) * depth);
        CatalogStar s;
        s.dir        = dir;
        s.brightness = magToBrightness(mag);
        s.color      = colorFromBV(bv) * T;
        stars.push_back(s);
    };

    // ---- Clusters (a fixed slice of the budget) ----------------------------
    const int clusterBudget = count / 60;   // clusters are accents, not the show
    {
        // Open clusters: young, blue, loose, in the plane.
        const int nOpen = 46;
        const int perOpen = std::max(1, clusterBudget / 2 / nOpen);
        for (int c = 0; c < nOpen; ++c)
        {
            const float lon = (u01(rng) * 2.0f - 1.0f) * 3.14159f;
            const Vec3  ctr = GalacticDir(lon, gauss(rng) * 0.05f);
            const float rad = 0.003f + 0.014f * u01(rng);
            const int   n   = static_cast<int>(perOpen * (0.4f + 1.2f * u01(rng)));
            for (int i = 0; i < n; ++i)
            {
                Vec3 d = glm::normalize(ctr + Vec3(gauss(rng), gauss(rng), gauss(rng)) * (rad * 0.6f));
                emit(d, sampleMag(4.5f, magMax), -0.20f + 0.55f * u01(rng));
            }
        }
        // Globular clusters: old, yellow, centrally condensed, swarming the bulge.
        const int nGlob = 14;
        const int perGlob = std::max(1, clusterBudget / 2 / nGlob);
        for (int c = 0; c < nGlob; ++c)
        {
            const Vec3  ctr = GalacticDir(gauss(rng) * 0.55f, std::clamp(gauss(rng) * 0.30f, -0.95f, 0.95f));
            const float rad = 0.0025f + 0.004f * u01(rng);
            for (int i = 0; i < perGlob; ++i)
            {
                // Plummer-like radial profile: dense core, long sparse halo.
                const float r = rad / std::sqrt(std::pow(std::max(u01(rng), 1e-4f), -2.0f / 3.0f) - 1.0f + 1e-4f);
                Vec3 off(gauss(rng), gauss(rng), gauss(rng));
                Vec3 d = glm::normalize(ctr + glm::normalize(off) * std::min(r, rad * 8.0f));
                emit(d, sampleMag(9.5f, magMax), 0.70f + 0.50f * u01(rng));
            }
        }
    }

    // ---- Field stars -------------------------------------------------------
    while (static_cast<int>(stars.size()) < count)
    {
        const float mag = sampleMag(magMin, magMax);

        // Bright = nearby = isotropic; faint = distant = confined to the galaxy.
        const float pHalo = glm::mix(0.60f, 0.07f, saturate((mag - 1.0f) / 7.0f));
        Vec3  dir;
        float bv = sampleBV();
        const float pick = u01(rng);
        if (pick < pHalo)
        {
            const float z = 1.0f - 2.0f * u01(rng);
            const float rr = std::sqrt(std::max(0.0f, 1.0f - z * z));
            const float phi = static_cast<float>(TWO_PI) * u01(rng);
            dir = Vec3(rr * std::cos(phi), rr * std::sin(phi), z);
        }
        else if (pick < pHalo + (1.0f - pHalo) * 0.24f)
        {
            // Bulge: old population, warm.
            dir = GalacticDir(gauss(rng) * 0.30f, std::clamp(gauss(rng) * 0.16f, -0.98f, 0.98f));
            bv  = 0.75f + 0.65f * u01(rng);
        }
        else
        {
            // Thin disk: exponential in latitude, denser toward the centre.
            float lon;
            for (;;)
            {
                lon = (u01(rng) * 2.0f - 1.0f) * 3.14159265f;
                const float toward = 0.5f + 0.5f * std::cos(lon);
                if (u01(rng) < 0.22f + 0.78f * toward * toward) break;
            }
            const float h = -0.085f * std::log(std::max(u01(rng), 1e-6f));
            dir = GalacticDir(lon, std::clamp(u01(rng) < 0.5f ? h : -h, -0.98f, 0.98f));
        }
        emit(dir, mag, bv);
    }
    return stars;
}

} // namespace bhr::sky
