#pragma once

#include <glm/gtc/noise.hpp>
#include <algorithm>
#include <array>
#include <cmath>

namespace bhr::preview {

// Local valley cross sections, flowing from the high catchment toward the camera.
// A steady-state proxy: integrate accumulation minus melt down the valley, then
// distribute the surviving ice across a U-shaped section. Units are grid cells.
class Glacier
{
    double bedPhase;
    double Floor(double z) const
    {
        return 0.055 * z + 0.15 * std::max(0., z - 636.) + 3 * std::sin(0.023 * z + bedPhase)
             + 12 * glm::smoothstep(232., 311., z) + 9 * glm::smoothstep(434., 483., z);
    }

    struct Section { double centre, width, thickness, extension; };
    std::array<Section, 1025> sections{};
public:
    explicit Glacier(double phase) : bedPhase(phase)
    {
        double flux = 0;
        for (int z = 1024; z >= 0; --z)
        {
            const double centre = 49 * std::sin(z * 0.009 + phase) + 14 * std::sin(z * 0.017);
            const double width = 63 + 14 * std::sin(z * 0.012 + phase) + 0.025 * z;
            const double balance = std::clamp((z - 635.) / 195., -0.81, 1.);
            flux = std::max(0., flux + balance * width);
            const double ice = 1.85 * std::sqrt(flux / width);
            const double grade = (Floor(z + 9) - Floor(z - 9)) / 18;
            const double narrowing = (std::sin((z + 24) * 0.012 + phase) - std::sin(z * 0.012 + phase));
            const double strain = glm::smoothstep(0.032, 0.244, grade + 0.26 * narrowing);
            sections[z] = {centre, width, ice, strain};
        }
    }

    struct Sample { double bed, thickness, crack, moraine; };
    Sample At(double x, double z, double rough) const
    {
        const int i = std::clamp(int(z), 0, 1023);
        const auto& a = sections[i];
        const auto& b = sections[i + 1];
        const double t = z - i;
        const double u = (x - std::lerp(a.centre, b.centre, t)) / std::lerp(a.width, b.width, t);
        const double edge = std::abs(u);
        const double talus = glm::simplex(glm::dvec2(x * 0.04, z * 0.058));
        const double valley = glm::smoothstep(0.32, 1.78, edge + talus * 0.012);
        const double floor = Floor(z);
        const double flank = valley * (102 + 1.18 * rough + 15 * std::sin(z * 0.016 + x * 0.018))
                           * glm::smoothstep(50., 315., z);
        const double bed = floor + flank + rough * 0.082 + talus * 0.42;
        const double depth = std::lerp(a.thickness, b.thickness, t);
        const double surface = floor + depth * (0.91 - 0.23 * u * u) - 5 * std::max(0., edge - 0.36);
        const double ice = std::max(0., std::min(depth, surface - bed));
        if (ice <= 0) return {bed, 0, 0, 0};
        // Fractures persist downstream until compression closes them. Offset
        // strain bands around bed obstacles and across slower lateral ice.
        const double warp = 23 * glm::simplex(glm::dvec2(x * 0.014, z * 0.009) + bedPhase)
                          + 11 * talus + 17 * u * u;
        auto strain = [&](double upstream) {
            const double pos = std::clamp(z + warp + upstream, 0., 1024.);
            const int k = std::min(1023, int(pos));
            return std::lerp(sections[k].extension, sections[k + 1].extension, pos - k);
        };
        const double extension = std::max({strain(0), 0.81 * strain(24), 0.52 * strain(49)});
        const double shear = glm::smoothstep(0.23, 0.73, edge);
        const double stress = std::clamp(0.27 + 0.72 * extension + 0.48 * shear + 0.16 * talus, 0., 1.);
        // Warp the fracture field along the flow. Transverse openings rotate
        // upstream toward slower margins. A second set splits the icefall.
        const double across = x + 1.55 * glm::simplex(glm::dvec2(x * 0.093, z * 0.058));
        const double along = z - 28 * u * u + 1.8 * talus;
        const auto uv = glm::dvec2(across, along);
        const double transverse = glm::simplex(uv * glm::dvec2(0.016, 0.082));
        const double longitudinal = glm::simplex(uv * glm::dvec2(0.068, 0.019) + 6.);
        const double hairline = glm::simplex(uv * 0.24);
        const double cross = 1 - glm::smoothstep(0.02, 0.31, std::abs(transverse + 0.093 * hairline));
        const double split = 1 - glm::smoothstep(0.02, 0.23, std::abs(longitudinal - 0.09 * hairline));
        const double fracture = std::max(cross, split * stress) * stress;
        const double crack = fracture * glm::smoothstep(0., 4., ice);
        const double block = 1.6 * glm::simplex(uv * 0.095) + 0.7 * hairline;
        const double relief = stress * block - (1.15 + 3.7 * stress) * crack;
        const double broken = std::max(0., ice + glm::smoothstep(0., 6., ice) * relief);
        const double seam = std::abs(u - 0.16 - 0.13 * std::sin(z * 0.013) - 0.025 * talus);
        const double margin = glm::smoothstep(0.51, 0.86, edge + 0.065 * talus);
        const double moraine = margin + (0.45 + 0.23 * talus) * (1 - glm::smoothstep(0.006, 0.043, seam));
        return {bed, broken, crack * glm::smoothstep(0., 1., broken), std::min(1., moraine)};
    }
};

} // namespace bhr::preview
