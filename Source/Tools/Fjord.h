#pragma once

#include <glm/gtc/noise.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

namespace bhr::preview {

// Separate profiles for the intact cliff and the debris collecting below it.
// A crossing between the two is a vertical surface, not a heightfield ramp.
struct Fjord
{
    using V = glm::dvec3;
    struct Bank { double edge, cone, incline; };
    std::vector<Bank> banks;

    double phase = 0;
    struct Bed { double coordinate, weakness, broken; };

    // A scalar field in the rock volume. Its gradient is the bedding normal.
    // Neither the terrain normal nor the viewing direction determines the dip.
    Bed Bedding(V p) const
    {
        const V q = p * 0.009 + V(phase, 17.3, 6.2);
        const double folded = 0.56 * p.y + 0.39 * p.x - 0.21 * p.z
                            + 19 * glm::simplex(q) + 1.35 * glm::simplex(q * 2.85);
        const double weak = glm::smoothstep(-0.24, 0.48, glm::simplex(V(folded * 0.135, phase, 1.35)));
        const double joints = glm::smoothstep(-0.27, 0.51, glm::simplex(q * 2.13 + V(7, 2, 5)));
        return {folded, weak, weak * (0.22 + 0.78 * joints)};
    }

    void Build(uint64_t seed, int size)
    {
        phase = double(seed % 1009) / 37.;
        banks.resize(2 * (size + 1));
        for (int z = 0; z <= size; ++z)
            for (int side = 0; side < 2; ++side)
            {
                const double bankSeed = double(seed % 719) + 53 * side;
                auto noise = [&](double scale) { return glm::simplex(glm::dvec2(z / scale, bankSeed)); };
                const double edge = 76 + 21 * noise(205) + 7 * noise(73) + 1.7 * noise(28);
                // Accumulate a proxy for material lost from the exposed section.
                double loss = 0;
                for (int h = 10; h < 90; h += 4)
                    loss += Bedding(V(side ? edge : -edge, h, z)).broken;
                const double cone = 5 + 0.95 * loss + 4 * noise(114) + 2 * noise(47);
                banks[2 * z + side] = {edge, cone, glm::smoothstep(-0.4, 0.56, noise(126))};
            }
    }

    Bank At(double x, double z) const
    {
        const int i = int(std::clamp(z, 0., double(banks.size() / 2 - 2)));
        const int k = 2 * i + (x > 0);
        const auto& a = banks[k];
        const auto& b = banks[k + 2];
        const double t = std::clamp(z - i, 0., 1.);
        return {std::lerp(a.edge, b.edge, t), std::lerp(a.cone, b.cone, t), std::lerp(a.incline, b.incline, t)};
    }

    static double SmoothMax(double a, double b, double width)
    {
        const double u = std::max(0., 1 - std::abs(a - b) / width);
        return std::max(a, b) + 0.25 * width * u * u;
    }

    // Negative inside solid rock. Intersect the eroded bed with a curved
    // valley wall, then blend the foot of the face into a talus slope.
    double Field(V p, double bed) const
    {
        const auto bank = At(p.x, p.z);
        const double d = std::abs(p.x) - bank.edge;
        const double tilt = bank.incline * 0.64;
        const double apron = p.y - bank.cone - 0.61 * d
            + 0.38 * std::sin(p.z * 0.54 + d * 0.25) + 0.21 * std::sin(p.z * 1.34 - d * 0.82);
        double wall = tilt * (p.y - 10) - d;
        const double rock = SmoothMax(p.y - bed, -SmoothMax(-apron, -wall, 5.), 6.);
        if (std::abs(rock) > 9) return rock;
        const auto layer = Bedding(p);
        const double abrasion = glm::smoothstep(2., 16., p.y) * (1 - glm::smoothstep(78., 112., p.y));
        const double damage = layer.broken * abrasion;
        const double recess = damage * (1.12 + 0.45 * glm::simplex(p * 0.25)
                              + 0.15 * glm::simplex(p * 0.69)) + 0.37 * layer.weakness * abrasion;
        if (std::abs(wall) < 12)
        {
            const double blend = 1 - glm::smoothstep(6., 12., std::abs(wall));
            const V q(p.z * 0.051, p.y * 0.048, p.x * 0.025);
            wall += blend * (1.65 * glm::simplex(q * 0.72) + 0.23 * glm::simplex(q * 2.07)
                            + 0.044 * glm::simplex(q * 5.23));
        }
        const double intact = SmoothMax(p.y - bed, -SmoothMax(-apron, -wall, 5.), 6.);
        return intact + recess * glm::smoothstep(-6., 2., d) * (1 - glm::smoothstep(5., 9., std::abs(rock)));
    }

    // Angular blocks at several scales. Facets vary in brightness and darken
    // toward the gaps between stones. Positions stay fixed in the reflection.
    static double Blocks(glm::dvec2 p)
    {
        const auto cell = glm::floor(p);
        double nearest = 10, second = 10, face = 0;
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x)
            {
                const auto c = cell + glm::dvec2(x, y);
                const auto ab = glm::fract(glm::dvec2(glm::dot(c, glm::dvec2(0.1031, 0.3791)),
                                                      glm::dot(c, glm::dvec2(0.1937, 0.0917))));
                const auto jitter = glm::fract((ab + 19.13) * glm::dot(ab, ab + 13.51));
                const auto q = p - c - 0.1 - jitter * 0.8;
                const double d = glm::dot(q, q);
                if (d < nearest)
                {
                    second = nearest;
                    nearest = d;
                    face = 0.55 + jitter.x * 0.68 + (q.y + 0.42 * q.x > 0 ? 0.32 : -0.17);
                }
                else second = std::min(second, d);
            }
        return face * (0.34 + 0.66 * glm::smoothstep(0., 0.16, second - nearest));
    }

    V Rock(V p, V& normal, double grain, bool ice) const
    {
        return Rock(p,normal,grain,ice,At(p.x,p.z));
    }

    V Rock(V p,V& normal,double grain,bool ice,Bank bank) const
    {
        const double up = normal.y;
        const double side = p.x < 0 ? -1. : 1.;
        const double d = std::abs(p.x) - bank.edge;
        const double debris = glm::smoothstep(-5., 0., bank.cone + d * 0.61 - p.y)
                            * (1 - glm::smoothstep(-4., 2., d));
        const auto layer = Bedding(p);
        const double folded = layer.coordinate + 0.23 * grain;
        const double exposed = layer.broken;
        const double band = glm::simplex(V(folded * 0.57, p.z * 0.032, side));
        const double parting = glm::smoothstep(0.33, 0.62, band);
        const double joint = glm::simplex(V(p.z * 0.46 + 0.04 * p.y, p.y * 0.062, side));
        const double fissure = glm::smoothstep(0.48, 0.72, joint);
        const double relief = exposed * (0.14 * band + grain * 0.15) + 0.034 * grain;
        normal = glm::normalize(normal + V(0, relief, 0.061 * joint + 0.032 * grain));
        V stone = glm::mix(V(0.16, 0.18, 0.192), V(0.255, 0.249, 0.24), exposed);
        stone *= (0.94 + 0.15 * grain) * (1 - 0.36 * exposed * parting) * (1 - (0.04 + 0.23 * exposed) * fissure);
        if (debris > 0)
        {
            const glm::dvec2 q(p.z + side * 81, p.y * 1.45);
            const double blocks = 0.68 * Blocks(q * 0.73) + 0.32 * Blocks(q * 2.3);
            stone = glm::mix(stone, V(0.22, 0.211, 0.193) * blocks * (1 + grain * 0.34), debris);
        }
        const double ledge = glm::smoothstep(0.86, 0.97, up) * (1 - debris);
        const double grass = ledge * glm::smoothstep(1., 5., p.y) * (1 - glm::smoothstep(45., 73., p.y));
        if (!ice) stone = glm::mix(stone, V(0.063, 0.109, 0.039) * (1 + 0.5 * grain), grass);
        const double snow = glm::smoothstep(0.52, 0.9, up) * glm::smoothstep(62., 91., p.y + grain * 15 + (ice ? 58 : 0));
        return glm::mix(stone * (0.52 + 0.48 * glm::smoothstep(0., 1.6, p.y)), V(0.89, 0.93, 1), snow);
    }
};

} // namespace bhr::preview
