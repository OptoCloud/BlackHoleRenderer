#pragma once

#include "Utils/PhysicalConstants.h"
#include "Atmosphere/BinReduce.h"
#include "Atmosphere/Derive.h"
#include "Atmosphere/Presets.h"
#include "Tools/Twilight.h"
#include "Universe/PlanetSystem.h"

#include <array>
#include <string>

namespace bhr::preview {
using V = glm::dvec3;
struct Layer
{
    V extinction{0}, source{0}, scattering{0}, diffuse{0};
};

// Tabulate the radial medium and direct sunlight before tracing the orthographic camera.
struct Air
{
    static constexpr int rows = 512, columns = 512;
    double radius, top;
    atmo::AtmoMedium spectral;
    bool ice, dry, methane;
    std::array<double, 512> corona{};
    std::vector<Layer> layers;
    std::vector<V> sunlight;


    int Row(double h) const
    {
        return std::clamp(int(h * rows / top), 0, rows - 1);
    }

    V Sun(double h, double mu) const
    {
        const double x = std::clamp((mu + 0.25) * (columns - 1) / 1.25, 0.0, double(columns - 1));
        const int i = std::min(int(x), columns - 2);
        const double y = std::clamp(h * rows / top, 0., double(rows - 1));
        const int j = std::min(int(y), rows - 2);
        const int k = j * columns + i;
        return glm::mix(glm::mix(sunlight[k], sunlight[k + 1], x - i),
                        glm::mix(sunlight[k + columns], sunlight[k + columns + 1], x - i), y - j);
    }

    // Two-stream source iteration at the local solar zenith. Direct scattering
    // stays directional in the view integral. Higher orders are isotropic.
    void Diffuse(double mu)
    {
        std::vector<V> next(rows), through(rows);
        for (int i = 0; i < rows; ++i)
            through[i] = glm::exp(-layers[i].extinction * (std::sqrt(3.) * top / rows));
        for (int order = 0; order < 10; ++order)
        {
            std::fill(next.begin(), next.end(), V(0));
            V field(0);
            for (int sign : {-1, 1})
            {
                if (sign > 0)
                    field = (ice ? 0.72 : 0.13) * (field + Sun(0, mu) * (std::max(mu, 0.) / std::numbers::pi));
                for (int j = 0; j < rows; ++j)
                {
                    const int i = sign < 0 ? rows - j - 1 : j;
                    const auto& layer = layers[i];
                    const V albedo = layer.scattering / glm::max(layer.extinction, V(1e-14));
                    const V source = albedo * (Sun(top * (i + 0.5) / rows, mu) / (4 * std::numbers::pi) + layer.diffuse);
                    const V out = glm::mix(source, field, through[i]);
                    next[i] += (out + field) * 0.25;
                    field = out;
                }
            }
            for (int i = 0; i < rows; ++i) layers[i].diffuse = next[i];
        }
    }

    Air(const universe::Satellite& body, const std::string& climate, double phaseCos)
        : radius(body.radiusKm), ice(climate == "arctic"), dry(climate == "mars"),
          methane(climate == "titan"), layers(rows), sunlight(rows * columns, V(0))
    {
        auto desc = atmo::MakePreset(dry ? atmo::Preset::Mars : methane ? atmo::Preset::Titan :
                               climate == "volcanic" ? atmo::Preset::EarthAfterEruption : atmo::Preset::EarthClear);
        if (ice)
        {
            desc.surfaceTempK = 252;
            desc.temperature[0].lapseKPerKm = -3.2;
            desc.relativeHumidity = 0.25;
            desc.aerosol[0] = {atmo::AerosolKind::ContinentalClean, 0.012};
        }
        if (climate == "humid")
        {
            desc.surfaceTempK = 303;
            desc.relativeHumidity = 0.91;
            desc.aerosol[0] = {atmo::AerosolKind::Maritime, 0.032};
        }
        desc.radiusKm = radius;
        desc.surfaceGravity = physical::kGravitySI * body.massKg / (radius * radius * 1e6);
        spectral = DeriveAtmosphere(desc);
        const auto medium = ReduceToBins(spectral);
        top = medium.topKm;
        // Point-source Thomson scattering through an Allen-Baumbach density
        // profile. Relative radiance only. Integrate once per impact parameter.
        for (size_t i = 0; i < corona.size(); ++i)
        {
            const double b = 1 + 15.0 * i / (corona.size() - 1);
            for (int j = 0; j < 192; ++j)
            {
                const double z = (j + 0.5) / 12;
                const double r2 = b * b + z * z;
                const double density = 1.55 / std::pow(r2, 3) + 2.99 / std::pow(r2, 8) + 0.036 / std::pow(r2, 0.75);
                corona[i] += density * (1 + z * z / r2) / r2;
            }
        }
        for (int i = 0; i < rows; ++i)
        {
            const double h = top * (i + 0.5) / rows;
            for (int b = 0; b < 3; ++b)
            {
                layers[i].extinction[b] = medium.ExtinctionBin(h, b);
                for (const auto& c : medium.components)
                {
                    const double sigma = medium.ProfileValue(c.profile, h) * c.sigmaS[b];
                    layers[i].scattering[b] += sigma;
                    layers[i].source[b] += sigma * bhr::preview::ScatteringPhase(c, b, phaseCos);
                }
            }
        }
        for (int i = 0; i < rows; ++i)
        {
            const double r = radius + top * i / rows;
            for (int j = 0; j < columns; ++j)
            {
                const double z = r * (1.25 * j / (columns - 1) - 0.25);
                const double impact2 = r * r - z * z;
                if (z < 0 && impact2 < radius * radius) continue;
                const double ds = (std::sqrt((radius + top) * (radius + top) - impact2) - z) / 64;
                V depth(0);
                for (int k = 0; k < 64; ++k)
                {
                    const double t = z + (k + 0.5) * ds;
                    depth += layers[Row(std::sqrt(impact2 + t * t) - radius)].extinction;
                }
                sunlight[i * columns + j] = glm::exp(-depth * ds);
            }
        }
    }
};

} // namespace bhr::preview
