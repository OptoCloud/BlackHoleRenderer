#pragma once

#include "Atmosphere/AtmoMath.h"
#include "Atmosphere/AtmoReference.h"
#include "Universe/PlanetSystem.h"

#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace bhr::preview {

// Central totality. Observer-relative distances in km. The sun is at infinity
// for parallax, but has finite angular extent. The moon has both.
struct EclipseSky
{
    using V = glm::dvec3;
    using Spectrum = std::array<double, atmo::kMaxBins>;
    double solarAngle = 0, moonRadius = 0, distance = 0;

    double Visible(V offset, V sun) const
    {
        if (distance == 0) return 1;
        const V toMoon = distance * sun - offset;
        const double length = glm::length(toMoon);
        const double separation = std::asin(std::min(1., glm::length(glm::cross(toMoon, sun)) / length));
        return universe::VisibleDisc(solarAngle, std::asin(moonRadius / length), separation);
    }

    // Estimate incident first-order radiance along the observer's vertical.
    // Integrate over solid angle, concentrating samples near the horizon.
    // Treat its angular mean as the source of a second, isotropic scatter.
    std::vector<Spectrum> Indirect(const atmo::AtmoMedium& m, V sun) const
    {
        constexpr int elevations = 14, bearings = 12, steps = 40;
        constexpr double pi = std::numbers::pi;
        const int count = int(m.topKm * 5);
        std::vector<Spectrum> result(count);
        const V origin(0, m.radiusKm, 0);
        for (int layer = 0; layer < count; layer += 5)
        {
            const V eye = origin + V(0, layer * 0.2 + 0.1, 0);
            for (int i = -elevations; i < elevations; ++i)
            {
                const double u = (i + 0.5) / elevations;
                const double y = u * std::abs(u);
                const double weight = std::abs(u) / (elevations * bearings);
                const double horizontal = std::sqrt(1 - y * y);
                for (int j = 0; j < bearings; ++j)
                {
                    const double az = (j + 0.5) * pi / bearings;
                    const V ray(horizontal * std::sin(az), y, horizontal * std::cos(az));
                    const auto path = atmo::MakeRay(m, eye, ray);
                    if (!path.inside || path.s1 <= 0) continue;
                    const double mu = glm::dot(ray, sun);
                    Spectrum through{}, tau{}, extinction{}, source{};
                    through.fill(1);
                    for (int k = 0; k < steps; ++k)
                    {
                        const double ds = path.s1 * (2 * k + 1) / (steps * steps);
                        const V p = eye + ray * (path.s1 * k * k / (steps * steps) + ds * 0.5);
                        const double h = glm::length(p) - m.radiusKm;
                        const double fraction = Visible(p - origin, sun);
                        const bool lit = fraction > 0 && atmo::SunDepth(m, p, sun, 0.003, tau.data());
                        m.Extinction(h, extinction.data());
                        if (lit)
                        {
                            source.fill(0);
                            for (const auto& c : m.components)
                            {
                                const double density = m.ProfileValue(c.profile, h);
                                for (size_t b = 0; b < m.Bins(); ++b)
                                {
                                    const double phase = c.phase == atmo::PhaseKind::Rayleigh ? atmo::PhaseRayleigh(mu, c.depol)
                                        : c.phase == atmo::PhaseKind::HenyeyGreenstein ? atmo::PhaseHG(mu, c.g[b])
                                        : atmo::PhaseCornetteShanks(mu, c.g[b]);
                                    source[b] += density * c.sigmaS[b] * phase;
                                }
                            }
                        }
                        for (size_t b = 0; b < m.Bins(); ++b)
                        {
                            const double halfT = std::exp(-0.5 * ds * extinction[b]);
                            if (lit) result[layer][b] += through[b] * halfT * source[b] * ds * fraction * weight * std::exp(-tau[b]);
                            through[b] *= halfT * halfT;
                        }
                    }
                }
            }
        }
        for (int i = 0; i < count; ++i)
        {
            const int a = i - i % 5, b = a + 5 < count ? a + 5 : a;
            for (size_t k = 0; k < m.Bins(); ++k)
                result[i][k] = std::lerp(result[a][k], result[b][k], (i - a) / 5.);
        }
        return result;
    }
};

} // namespace bhr::preview
