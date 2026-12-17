#pragma once

#include "Tools/Desert.h"

#include "Tools/Glacier.h"
#include <glm/gtc/noise.hpp>
#include <algorithm>
#include <cmath>
#include <string_view>

namespace bhr::preview {

// Regional landform analogues, all in the same local grid as CoastTerrain.
// The diamond-square field perturbs both channel paths and rock elevations.
struct Region
{
    enum class Kind { Coast, Fjord, Karst, Outback, Canyon, Dunes, Mars, Glacier, Auto };
    Glacier glacier{0};
    double phaseOffset = 0;
    static double HalfWidth(double z)
    {
        return 5.5 + 1.4*std::sin(0.041*z) + 0.7*std::sin(0.092*z)
             + 0.56*glm::simplex(glm::dvec2(z*0.23,0.7));
    }
    double River(double z) const { return -47 * std::sin(0.016*z + phaseOffset) + 3 * std::sin(0.057*z); }
    Kind kind = Kind::Coast;

    explicit Region(std::string_view name)
    {
        if (name == "auto") kind = Kind::Auto;
        if (name == "glacier") kind = Kind::Glacier;
        if (name == "fjord") kind = Kind::Fjord;
        if (name == "karst") kind = Kind::Karst;
        if (name == "outback") kind = Kind::Outback;
        if (name == "canyon") kind = Kind::Canyon;
        if (name == "dunes") kind = Kind::Dunes;
        if (name == "mars") kind = Kind::Mars;
    }

    bool Land() const { return kind != Kind::Coast && kind != Kind::Fjord && kind != Kind::Karst; }
    double Eye() const { return kind == Kind::Auto ? 0 : kind == Kind::Glacier ? 89 : kind == Kind::Canyon ? 96 : Land() ? 16 : 0; }

    double Height(double x, double z, double rough, double coast, double phase) const
    {
        if (kind == Kind::Coast) return coast;
        const double channel = x + 0.32 * rough + 28 * std::sin(z * 0.012 + phase);
        const double side = std::abs(channel);
        const double far = glm::smoothstep(115., 410., z);
        if (kind == Kind::Glacier)
        {
            const auto ice = glacier.At(x, z, rough);
            return ice.bed + ice.thickness;
        }
        if (kind == Kind::Fjord)
        {
            const double valley = glm::smoothstep(12., 146., side);
            return -19 + far * valley * (105 + rough * 1.16 + 19 * std::sin(x * 0.019 + z * 0.034));
        }
        if (kind == Kind::Karst)
        {
            const double base = glm::simplex(glm::dvec2(x / 102 + phase, z / 121))
                + 0.13 * glm::simplex(glm::dvec2(x / 27, z / 24)) + 0.004 * rough;
            // Fracture-guided solution hollows between residual limestone towers.
            const double joint = std::abs(glm::simplex(glm::dvec2(x / 66, z / 117 + phase)));
            const double sink = 1 - glm::smoothstep(0., 0.23, joint);
            const double tower = glm::smoothstep(-0.19, 0.67, base - 0.29 * sink);

            return -5 - 4 * sink + far * glm::smoothstep(16., 48., side) * (tower * (83 + rough * 0.62) + rough * 0.19);
        }
        if (kind == Kind::Dunes)
        {
            const glm::dvec3 wind = glm::normalize(glm::dvec3(0.36,0,1));
            const double drift = Desert::Dune(glm::dvec3(x/640.,phase,z/640.),wind);
            return (22+0.026*rough)*drift*glm::smoothstep(55.,230.,z)+0.016*rough+0.041*z;
        }
        if (kind == Kind::Canyon)
        {
            const double cut = std::abs(x - River(z) + 0.5 * rough);
            // Side gullies drain into the trunk. The harder beds retreat more slowly.
            const double branch = std::abs(std::remainder(z - 0.64 * cut + 0.5 * rough, 148.));
            const double wall = std::max(0., cut + 0.25 * rough -
                58 * (1 - glm::smoothstep(0., 35., branch)) * glm::smoothstep(10., 65., cut));
            double plateau = 0;
            for (double edge : {18., 51., 68., 111., 147.})
                plateau += (21 + 6 * std::sin(edge)) * glm::smoothstep(edge, edge + 16 + 10 * std::cos(edge), wall);
            return far * (plateau + 0.23 * rough + 0.034 * z);
        }
        if (kind == Kind::Mars)
        {
            const double d = std::hypot(x - 30, z - 280) / 105;
            rough += 11 * glm::simplex(glm::dvec2(x * 0.09 + phase, z * 0.017));
            return 0.095 * rough + 0.027 * z + 9 * std::exp(-45 * (d - 1) * (d - 1))
                 - 21 * (1 - glm::smoothstep(0.36, 1., d)) + far * 0.64 * std::max(0., rough);
        }
        const double mesa = glm::simplex(glm::dvec2(x / 220 + phase, z / 230)) + 0.004 * rough;
        const double scree = 12 * glm::smoothstep(-0.37, 0.18, mesa);
        return 0.064 * rough + 0.011 * z + far * (scree + glm::smoothstep(0.15, 0.43, mesa) * (46 + 0.22 * rough));
    }

    glm::dvec3 Albedo(double height, double noise, double slope, glm::dvec3 fallback, double x, double z) const
    {
        using V = glm::dvec3;
        if (kind == Kind::Glacier)
        {
            const auto ice = glacier.At(x, z, 0);
            const double firn = glm::smoothstep(290., 705., z + noise * 119);
            const double fresh = glm::smoothstep(-0.22, 0.62, noise * 0.45 + firn * 0.46);
            const V blue = glm::mix(V(0.24, 0.36, 0.403), V(0.93, 0.96, 1), fresh);
            const double debris = (ice.moraine + 0.28 * (1 - firn) + noise * 0.38) * (1 - 0.61 * firn);
            const V dirty = glm::mix(blue, V(0.098, 0.094, 0.097), glm::clamp(debris, 0., 1.));
            const V rock(0.169, 0.151, 0.135);
            const V wall = glm::mix(rock * (1 + noise * 0.66), V(0.91, 0.94, 1),
                                    glm::smoothstep(88., 128., height + noise * 28 - slope * 114));
            return glm::mix(wall, glm::mix(dirty, V(0.014, 0.061, 0.084), ice.crack), glm::smoothstep(1., 8., ice.thickness + 2 * noise));
        }
        if (kind == Kind::Coast || kind == Kind::Fjord) return fallback;
        if (kind == Kind::Karst)
            return glm::mix(V(0.062, 0.145, 0.038), V(0.33, 0.31, 0.26), glm::smoothstep(0.24, 0.68, slope + noise * 0.38)) * (0.79 + 0.58 * noise);
        if (kind == Kind::Dunes) return V(0.83, 0.44, 0.14) * (1 + 0.12 * noise + 0.055 * std::sin(z * 3.8 + 0.71 * x + noise * 2) * (1 - glm::smoothstep(38., 140., z)));
        if (kind == Kind::Mars) return V(0.54, 0.19, 0.082) * (0.9 + 0.29 * noise);
        if (kind == Kind::Outback) return V(0.48, 0.151, 0.069) * (0.91 + 0.34 * noise + 0.04 * std::sin(height * 2));
        const double strata = std::sin(height * 1.4 + noise * 0.65) + std::sin(height * 0.48);
        return glm::mix(V(0.4, 0.107, 0.044), V(0.62, 0.285, 0.151), glm::smoothstep(0., 1.85, strata))
             * (0.84 + 0.38 * noise);
    }
};

} // namespace bhr::preview
