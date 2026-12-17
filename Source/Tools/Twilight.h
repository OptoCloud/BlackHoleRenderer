#pragma once

#include "Tools/PreviewParallel.h"
#include "Atmosphere/AtmoReference.h"
#include "Tools/EclipseSky.h"
#include "Atmosphere/AtmoMath.h"
#include "Atmosphere/SpectralData.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace bhr::preview {

inline double ScatteringPhase(const atmo::Component& c, size_t band, double mu)
{
    if (c.phase == atmo::PhaseKind::Rayleigh) return atmo::PhaseRayleigh(mu, c.depol);
    if (c.phase == atmo::PhaseKind::HenyeyGreenstein) return atmo::PhaseHG(mu, c.g[band]);
    return atmo::PhaseCornetteShanks(mu, c.g[band]);
}

// Spectral sky table for a fixed observer and sun. Tabulate the atmosphere in
// elevation and relative azimuth, leaving the disc and cloud textures at pixel resolution.
class Twilight
{
    using V = glm::dvec3;
    using Spectrum = std::array<double, atmo::kMaxBins>;
    static constexpr int rows = 112, columns = 36;
    static constexpr double pi = std::numbers::pi;
public:
    struct Colour
    {
        V sky{0}, low{0}, high{0}, disc{0};
    };

private:
    std::vector<Colour> table;
    std::array<V, atmo::kMaxBins> weights;
    V sun;
    EclipseSky shadow;
    double exposure;

    static Colour Mix(const Colour& a, const Colour& b, double t)
    {
        return {glm::mix(a.sky, b.sky, t), glm::mix(a.low, b.low, t),
                glm::mix(a.high, b.high, t), glm::mix(a.disc, b.disc, t)};
    }

    Colour Integrate(const atmo::AtmoMedium& m, V ray, const std::vector<Spectrum>& diffuse) const
    {
        const double mu = glm::dot(ray, sun);
        std::vector<Spectrum> phases(m.components.size());
        for (size_t c = 0; c < m.components.size(); ++c)
        {
            const auto& component = m.components[c];
            for (size_t b = 0; b < m.Bins(); ++b)
            {
                phases[c][b] = ScatteringPhase(component, b, mu) * component.sigmaS[b];
            }
        }
        const double radius = m.radiusKm, z = radius * ray.y;
        auto distance = [&](double h) { return std::sqrt(z * z + h * (2 * radius + h)) - z; };
        Spectrum T{}, depth{}, scattering{}, source{}, extinction{};
        T.fill(1);
        Colour result;
        double start = 0;
        // Split at both cloud decks and stratospheric aerosol boundaries.
        for (double top : {2., 8., 18., 25., m.topKm})
        {
            const double end = distance(top);
            constexpr int steps = 22;
            const double ds = (end - start) / steps;
            for (int j = 0; j < steps; ++j)
            {
                const V p = V(0, radius, 0) + ray * (start + (j + 0.5) * ds);
                const double h = glm::length(p) - radius;
                const auto& ambient = diffuse[std::min(size_t(h * 5), diffuse.size() - 1)];
                const double fraction = shadow.Visible(p - V(0, radius, 0), sun);
                const bool lit = fraction > 0 && atmo::SunDepth(m, p, sun, 0.002, depth.data());
                source.fill(0);
                scattering.fill(0);
                extinction.fill(0);
                for (size_t c = 0; c < m.components.size(); ++c)
                {
                    const auto& component = m.components[c];
                    const double density = m.ProfileValue(component.profile, h);
                    for (size_t b = 0; b < m.Bins(); ++b)
                    {
                        source[b] += density * phases[c][b];
                        scattering[b] += density * component.sigmaS[b];
                        extinction[b] += density * (component.sigmaS[b] + component.sigmaA[b]);
                    }
                }
                for (size_t b = 0; b < m.Bins(); ++b)
                {
                    const double beam = lit ? fraction * std::exp(-depth[b]) : 0;
                    const double tr = std::exp(-extinction[b] * ds);
                    const double integral = extinction[b] > 1e-12 ? (1 - tr) / extinction[b] : ds;
                    result.sky += weights[b] * (T[b] * integral * (beam * source[b] + ambient[b] * scattering[b]));
                    T[b] *= tr;
                }
            }
            if (!shadow.distance && (top == 2 || top == 8))
            {
                const V p = V(0, radius, 0) + ray * end;
                V& cloud = top == 2 ? result.low : result.high;
                cloud = result.sky;
                if (atmo::SunDepth(m, p, sun, 0.0005, depth.data()))
                    for (size_t b = 0; b < m.Bins(); ++b)
                        cloud += weights[b] * (T[b] * std::exp(-depth[b]) * 0.26);
            }
            start = end;
        }
        for (size_t b = 0; b < m.Bins(); ++b) result.disc += weights[b] * T[b];
        return result;
    }

    // Spectral, plane-parallel approximation to the diffuse field. The direct
    // beam uses spherical geometry, including the rising shadow of the planet.
    std::vector<Spectrum> Diffuse(const atmo::AtmoMedium& m, double ground) const
    {
        const int count = int(m.topKm * 5);
        std::vector<Spectrum> field(count), next(count), beam(count), albedo(count), tr(count);
        for (int i = 0; i < count; ++i)
        {
            const double h = (i + 0.5) / 5.;
            const bool lit = atmo::SunDepth(m, V(0, m.radiusKm + h, 0), sun, 0.0005, beam[i].data());
            for (size_t b = 0; b < m.Bins(); ++b)
            {
                const double ext = m.ExtinctionBin(h, b);
                tr[i][b] = std::exp(-ext * std::sqrt(3.) * 0.2);
                albedo[i][b] = m.ScatteringBin(h, b) / std::max(1e-14, ext);
                beam[i][b] = lit ? std::exp(-beam[i][b]) : 0;
            }
        }
        for (int order = 0; order < 10; ++order)
        {
            std::fill(next.begin(), next.end(), Spectrum{});
            for (size_t b = 0; b < m.Bins(); ++b)
            {
                double value = 0;
                for (int sign : {-1, 1})
                {
                    if (sign > 0) value = ground * (value + std::max(0., sun.y) * beam[0][b] / pi);
                    for (int j = 0; j < count; ++j)
                    {
                        const int i = sign < 0 ? count - 1 - j : j;
                        const double source = albedo[i][b] * (beam[i][b] / (4 * pi) + field[i][b]);
                        const double out = std::lerp(source, value, tr[i][b]);
                        next[i][b] += (value + out) * 0.25;
                        value = out;
                    }
                }
            }
            field.swap(next);
        }
        return field;
    }

public:
    void Build(const atmo::AtmoMedium& m, V direction, double ground, EclipseSky geometry = {})
    {
        sun = direction;
        shadow = geometry;
        table.resize(rows * columns);
        double norm = 0;
        for (size_t b = 0; b < m.Bins(); ++b)
        {
            const double wavelength = m.wavelengthNm[b];
            const auto observer = atmo::CieObserver(wavelength);
            const auto rgb = atmo::XyzToLinearSrgb(observer);
            weights[b] = V(rgb[0], rgb[1], rgb[2]) * atmo::SolarIrradiance(wavelength);
            norm += observer.y * atmo::SolarIrradiance(wavelength);
        }
        for (auto& w : weights) w /= norm;
        const auto field = shadow.distance ? shadow.Indirect(m, sun) : Diffuse(m, ground);
        const V forward = glm::normalize(V(sun.x, 0, sun.z)), right(forward.z, 0, -forward.x);
        bhr::preview::PreviewFor(rows,[&](int y) {
            const double h = std::pow(double(y) / (rows - 1), 2);
            for (int x = 0; x < columns; ++x)
            {
                const double a = pi * std::pow(double(x) / (columns - 1), 2);
                const V ray = (forward * std::cos(a) + right * std::sin(a)) * std::sqrt(1 - h * h) + V(0, h, 0);
                table[y * columns + x] = Integrate(m, ray, field);
            }
        });
        exposure = std::clamp(0.095 / std::max(1e-6, table[rows / 2 * columns + 10].sky.y), 2., 750.);
        if (shadow.distance)
        {
            // Expose the side view at the horizon. One scale for the full panorama.
            const double horizon = table[int((columns - 1) / std::sqrt(2.))].sky.y;
            exposure = std::min(2e5, 0.24 / std::max(1e-10, horizon));
        }
    }

    double Exposure() const { return exposure; }

    Colour Sample(V ray) const
    {
        const double az = std::abs(std::atan2(ray.x * sun.z - ray.z * sun.x, ray.x * sun.x + ray.z * sun.z));
        const double x = std::sqrt(az / pi) * (columns - 1), y = std::sqrt(std::max(0., ray.y)) * (rows - 1);
        const int i = std::min(int(x), columns - 2), j = std::min(int(y), rows - 2);
        const int k = j * columns + i;
        return Mix({}, Mix(Mix(table[k], table[k + 1], x - i),
                           Mix(table[k + columns], table[k + columns + 1], x - i), y - j), exposure);
    }
};

} // namespace bhr::preview
