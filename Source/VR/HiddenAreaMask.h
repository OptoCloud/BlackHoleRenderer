#pragma once

// VR/HiddenAreaMask.h - the headset's hidden-area mesh (the pixels of an eye image that the
// lenses never show) as a per-pixel mask, plus a stand-in mesh for the simulated headset.
//
// Mesh: a triangle list (3 vertices per triangle) in texture coordinates of the eye image,
// u right and v down from the top-left corner, [0, 1] each (OpenVR's
// IVRSystem::GetHiddenAreaMesh, k_eHiddenAreaMesh_Standard; its winding varies, so both
// orientations count). The mask covers the eye's view, whatever size it is traced at: the
// tracer maps each traced pixel to the mask by its position in the image.
//
// Header-only and free of Vulkan and OpenVR so the tests can check it.

#include "Utils/Math.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace bhr::hmd {

// 1 where a pixel centre ((x + 0.5) / w, (y + 0.5) / h) lies inside (or on an edge of) a
// triangle of `tris`, else 0. Row-major, w x h. flipV mirrors the mesh vertically first
// (v -> 1 - v), for a runtime whose v points up.
inline std::vector<uint8_t> RasterizeHiddenArea(const std::vector<Vec2>& tris, uint32_t w, uint32_t h,
                                                bool flipV = false)
{
    std::vector<uint8_t> mask(static_cast<size_t>(w) * h, 0);
    if (w == 0 || h == 0)
        return mask;
    for (size_t t = 0; t + 2 < tris.size(); t += 3)
    {
        Vec2 p[3];
        for (int k = 0; k < 3; ++k)
        {
            const Vec2 uv = tris[t + k];
            p[k] = Vec2(uv.x * static_cast<float>(w), (flipV ? 1.0f - uv.y : uv.y) * static_cast<float>(h));
        }
        const double area = (static_cast<double>(p[1].x) - p[0].x) * (static_cast<double>(p[2].y) - p[0].y)
                          - (static_cast<double>(p[1].y) - p[0].y) * (static_cast<double>(p[2].x) - p[0].x);
        if (area == 0.0)
            continue;
        const double sgn = area > 0.0 ? 1.0 : -1.0;
        const float minX = std::min({p[0].x, p[1].x, p[2].x}), maxX = std::max({p[0].x, p[1].x, p[2].x});
        const float minY = std::min({p[0].y, p[1].y, p[2].y}), maxY = std::max({p[0].y, p[1].y, p[2].y});
        const int x0 = std::max(0, static_cast<int>(std::floor(minX - 0.5f)));
        const int x1 = std::min(static_cast<int>(w) - 1, static_cast<int>(std::ceil(maxX - 0.5f)));
        const int y0 = std::max(0, static_cast<int>(std::floor(minY - 0.5f)));
        const int y1 = std::min(static_cast<int>(h) - 1, static_cast<int>(std::ceil(maxY - 0.5f)));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
            {
                const double cx = x + 0.5, cy = y + 0.5;
                bool inside = true;
                for (int e = 0; e < 3 && inside; ++e)
                {
                    const Vec2 a = p[e], b = p[(e + 1) % 3];
                    const double edge = (static_cast<double>(b.x) - a.x) * (cy - a.y) - (static_cast<double>(b.y) - a.y) * (cx - a.x);
                    inside = sgn * edge >= 0.0;
                }
                if (inside)
                    mask[static_cast<size_t>(y) * w + x] = 1;
            }
    }
    return mask;
}

// A stand-in hidden-area mesh for the simulated headset: everything outside an ellipse
// around the eye's optical centre, which sits off the image centre toward the nose (like a
// real lens), plus a nose cut-out in the lower inner corner. Left/right are mirror images.
// Triangles between the ellipse and the image border along rays from the centre; the rays
// include the four corner directions, so no triangle spans a corner.
inline std::vector<Vec2> MakeSimHiddenAreaMesh(int eye)
{
    const float inward = eye == 0 ? 1.0f : -1.0f;          // toward the nose: +u for the left eye
    const Vec2  c(0.5f + 0.04f * inward, 0.5f);
    const float rx = 0.49f, ry = 0.52f;
    std::vector<float> angles;
    constexpr int kSegments = 96;
    for (int i = 0; i < kSegments; ++i)
        angles.push_back(6.28318530718f * static_cast<float>(i) / kSegments);
    for (const Vec2 corner : {Vec2(0, 0), Vec2(1, 0), Vec2(1, 1), Vec2(0, 1)})
    {
        float a = std::atan2(corner.y - c.y, corner.x - c.x);
        if (a < 0.0f) a += 6.28318530718f;
        angles.push_back(a);
    }
    std::sort(angles.begin(), angles.end());

    auto onEllipse = [&](float a) { return Vec2(c.x + rx * std::cos(a), c.y + ry * std::sin(a)); };
    auto onBorder  = [&](float a) {
        const Vec2 d(std::cos(a), std::sin(a));
        float t = 1e9f;
        if (d.x > 1e-7f)  t = std::min(t, (1.0f - c.x) / d.x);
        if (d.x < -1e-7f) t = std::min(t, -c.x / d.x);
        if (d.y > 1e-7f)  t = std::min(t, (1.0f - c.y) / d.y);
        if (d.y < -1e-7f) t = std::min(t, -c.y / d.y);
        return c + d * t;
    };
    // Where the ellipse leaves the image the hidden band has no width: clip the ellipse point
    // to the border so the quad degenerates instead of folding over.
    auto inner = [&](float a) {
        const Vec2 e = onEllipse(a), b = onBorder(a);
        return glm::length(e - c) < glm::length(b - c) ? e : b;
    };

    std::vector<Vec2> tris;
    for (size_t i = 0; i < angles.size(); ++i)
    {
        const float a0 = angles[i], a1 = angles[(i + 1) % angles.size()] + (i + 1 == angles.size() ? 6.28318530718f : 0.0f);
        const Vec2 e0 = inner(a0), e1 = inner(a1), b0 = onBorder(a0), b1 = onBorder(a1);
        tris.insert(tris.end(), {e0, b0, b1});
        tris.insert(tris.end(), {e0, b1, e1});
    }
    // Nose cut-out: a triangle in the lower corner on the nose side (v down: bottom = 1).
    const float nx = eye == 0 ? 1.0f : 0.0f;
    tris.insert(tris.end(), {Vec2(nx, 1.0f), Vec2(nx, 0.78f), Vec2(nx - 0.16f * inward, 1.0f)});
    return tris;
}

} // namespace bhr::hmd
