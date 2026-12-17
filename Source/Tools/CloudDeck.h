#pragma once

#include "Tools/PreviewParallel.h"
#include "Universe/SurfaceNoise.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace bhr::preview {

// Local cloud slab in km. Store density and optical depth toward the sun together.
// Sweep from the sunward side so lighting is computed once per voxel.
class CloudDeck
{
    using V = glm::dvec3;
    using Pair = glm::vec2;
    static constexpr int nx = 512, ny = 48, nz = 560;
    static constexpr double dx = 0.062, dy = 0.020;
    std::vector<Pair> field;
    V offset;

    static double Noise(V p, int count)
    {
        return universe::SurfaceNoise(p, count, 2.09, 0.53, V(3.74));
    }

    static int Index(int x, int y, int z) { return (z * ny + y) * nx + x; }

    Pair Slice(double x, double y, int z) const
    {
        if (x < 0 || x >= nx - 1 || y < 0 || y >= ny - 1 || z >= nz) return Pair(0);
        const int i = Index(int(x), int(y), z);
        const float u = float(x - int(x)), v = float(y - int(y));
        return glm::mix(glm::mix(field[i], field[i + 1], u),
                        glm::mix(field[i + nx], field[i + nx + 1], u), v);
    }

public:
    void Build(V seed, V sun, bool ice, double moisture)
    {
        offset = seed;
        field.resize(nx * ny * nz);
        const double ds = dx / sun.z;
        bhr::preview::PreviewFor(nz,[&](int z) {
            for (int x = 0; x < nx; ++x)
            {
                const V p = seed + V((x - nx / 2) * dx, 0, z * dx);
                const double weather = Noise(p * V(0.19, 1., 0.34), 4) + (ice ? -0.245 : -0.16) + 0.41 * (moisture - 0.55);
                if (weather < -0.72) continue;
                for (int y = 0; y < ny; ++y)
                {
                    const double h = double(y) / (ny - 1);
                    const V q = p + V(h * 0.35, h * 1.3, h * 0.17);
                    const double shape = weather + 0.52 * Noise(q * 0.95, 5) - 1.1 * h * h;
                    const double density = glm::smoothstep(-0.025, 0.32, shape) * glm::smoothstep(0., 0.16, h)
                                         * glm::smoothstep(0., 0.22, 1 - h);
                    field[Index(x, y, z)].x = float(density * 3.5);
                }
            }
        });
        for (int z = nz - 1; z >= 0; --z)
            for (int y = 0; y < ny; ++y)
                for (int x = 0; x < nx; ++x)
                {
                    auto& v = field[Index(x, y, z)];
                    v.y = Slice(x + ds * sun.x / dx, y + ds * sun.y / dy, z + 1).y + float(ds * v.x);
                }
    }

    V Render(V ray, V sky, V high, V low, V ambient) const
    {
        if (field.empty() || ray.y < 0.012) return sky;
        const V p = ray / (ray.y + 0.015);
        const double shear = Noise(offset + p * 0.34, 4);
        const double cirrus = Noise(offset + p * V(0.59, 0.5, 1.3) + V(0, 0, shear * 0.37), 8);
        const double fade = glm::smoothstep(0.014, 0.15, ray.y);
        sky = glm::mix(sky, high, fade * 0.42 * glm::smoothstep(0.02, 0.64, cirrus + 0.26 * Noise(p * 4.8 + offset, 5)));
        const double ds = std::min(0.038, 0.7 * dy / ray.y);
        double transmittance = 1;
        V light(0);
        for (double t = 1.6 / ray.y + ds * 0.5; transmittance > 0.008; t += ds)
        {
            const V pos = ray * t;
            const double x = pos.x / dx + nx / 2, z = pos.z / dx, y = (pos.y - 1.6) / dy;
            if (z >= nz - 1 || y >= ny - 1) break;
            const double core = glm::mix(Slice(x, y, int(z)), Slice(x, y, int(z) + 1), float(z - int(z))).x;
            if (core <= 0) continue;
            const double edge = Noise(pos * 3.33 + offset, 4);
            const double warped = y + 4.8 * edge;
            const Pair v = glm::mix(Slice(x + edge, warped, int(z)), Slice(x + edge, warped, int(z) + 1), float(z - int(z)));
            const double tau = std::sqrt(core * v.x) * std::max(0., 1 + 0.71 * edge) * ds * glm::smoothstep(0., 12., nz * dx - pos.z);
            const double alpha = -std::expm1(-tau);
            // Forward transmission plus successively broader, less attenuated orders.
            const double beam = std::exp(-0.86 * v.y) + 0.24 * std::exp(-0.19 * v.y) + 0.09 * std::exp(-0.055 * v.y);
            const V source = low * beam + ambient * (0.40 + 0.52 * y / ny);
            light += transmittance * alpha * source;
            transmittance *= 1 - alpha;
        }
        return glm::mix(sky, light + transmittance * sky, glm::smoothstep(0.05, 0.19, ray.y));
    }
};

} // namespace bhr::preview
