#pragma once

// VR/PanelMath.h - where a ray meets an in-headset panel. Pure double-precision math, header
// only, no runtime and no ImGui; tested on the CPU (Tests/TestVrPanel.cpp).
//
// A panel is a rectangle (flat) or a cylinder patch in its own frame: the origin is the centre,
// +X is right, +Y up and the front face looks towards +Z (the OpenVR overlay convention). The
// texture runs u right and v down from the top-left. A cylinder bends away from the viewer the
// way OpenVR's curvature does: its axis is vertical and on the viewer's side of the panel at
// z = +r, with r = width / (2 pi curvature), so the panel centre stays at the origin. Which side
// the runtime bends to and the direction of v are unchecked on a headset (see docs/VR.md).

#include "Utils/Math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace bhr::vrpanel {

using DVec2 = glm::dvec2;

struct Shape
{
    double widthM = 1.0;              // arc width for a cylinder
    double heightOverWidth = 1.0;     // from the texture's pixel size
    double curvature = 0.0;           // width / (2 pi r); below kFlatBelow the panel is flat
};

inline constexpr double kFlatBelow = 1e-3;
// Rounding slack on the patch's edge: a ray aimed exactly at a corner is a hit.
inline constexpr double kEdgeSlack = 1e-12;
inline constexpr double kTwoPi = 6.283185307179586476925286766559;

struct Ray
{
    DVec3 origin{0.0};
    DVec3 dir{0.0, 0.0, -1.0};        // unit length
};

struct Hit
{
    DVec2  uv{0.5};                   // inside [0, 1] x [0, 1]
    double distance = 0.0;            // along the ray, in the ray's units (the ray is unit length)
};

[[nodiscard]] inline double Height(const Shape& s) { return s.widthM * s.heightOverWidth; }
[[nodiscard]] inline bool   IsFlat(const Shape& s) { return s.curvature < kFlatBelow; }
[[nodiscard]] inline double Radius(const Shape& s) { return s.widthM / (kTwoPi * s.curvature); }

// A tracking-space ray in the panel's frame. The panel pose is rigid (rotation and translation),
// so the inverse is the transpose.
[[nodiscard]] inline Ray ToPanelSpace(const Ray& tracking, const DMat4& trackingFromPanel)
{
    const glm::dmat3 rt = glm::transpose(glm::dmat3(trackingFromPanel));
    Ray r;
    r.origin = rt * (tracking.origin - DVec3(trackingFromPanel[3]));
    r.dir    = rt * tracking.dir;
    return r;
}

namespace detail {

inline std::optional<Hit> IntersectFlat(const Ray& ray, const Shape& s, bool clampToEdge)
{
    // Front face: the ray comes from z > 0 and travels towards -z.
    if (!(ray.dir.z < -1e-12) || !(ray.origin.z > 0.0))
        return std::nullopt;
    const double t = -ray.origin.z / ray.dir.z;
    const double x = ray.origin.x + ray.dir.x * t;
    const double y = ray.origin.y + ray.dir.y * t;
    DVec2 uv(x / s.widthM + 0.5, 0.5 - y / Height(s));
    if (!clampToEdge && (uv.x < -kEdgeSlack || uv.x > 1.0 + kEdgeSlack || uv.y < -kEdgeSlack || uv.y > 1.0 + kEdgeSlack))
        return std::nullopt;
    uv = glm::clamp(uv, DVec2(0.0), DVec2(1.0));
    return Hit{uv, t};
}

inline std::optional<Hit> IntersectCylinder(const Ray& ray, const Shape& s, bool clampToEdge)
{
    const double r = Radius(s);
    const double oz = ray.origin.z - r;                       // relative to the axis
    const double a = ray.dir.x * ray.dir.x + ray.dir.z * ray.dir.z;
    if (a < 1e-18)
        return std::nullopt;                                  // parallel to the axis
    const double b = ray.origin.x * ray.dir.x + oz * ray.dir.z;   // half of the usual b
    const double c = ray.origin.x * ray.origin.x + oz * oz - r * r;
    const double disc = b * b - a * c;
    if (disc < 0.0)
        return std::nullopt;
    const double sq = std::sqrt(disc);
    const double halfAngle = 0.5 * s.widthM / r;
    const std::array<double, 2> roots{(-b - sq) / a, (-b + sq) / a};
    for (const double t : roots)
    {
        if (!(t > 0.0))
            continue;
        const double x = ray.origin.x + ray.dir.x * t;
        const double z = ray.origin.z + ray.dir.z * t;
        // Front face is the inside of the cylinder: the ray leaves the axis there.
        if (!(x * ray.dir.x + (z - r) * ray.dir.z > 0.0))
            continue;
        double theta = std::atan2(x, r - z);
        // Only the half of the cylinder on the panel's side (z < r) can be the patch.
        if (!(r - z > 0.0))
            continue;
        if (!clampToEdge && std::abs(theta) > halfAngle * (1.0 + kEdgeSlack))
            continue;
        theta = std::clamp(theta, -halfAngle, halfAngle);
        const double y = ray.origin.y + ray.dir.y * t;
        const double vRaw = 0.5 - y / Height(s);
        if (!clampToEdge && (vRaw < -kEdgeSlack || vRaw > 1.0 + kEdgeSlack))
            continue;
        const double v = std::clamp(vRaw, 0.0, 1.0);
        return Hit{DVec2(theta * r / s.widthM + 0.5, v), t};
    }
    return std::nullopt;
}

} // namespace detail

// Front-face hit of the panel for a ray in the panel's frame. nullopt: parallel, behind, back
// face, or (clampToEdge false) outside the patch. clampToEdge: the nearest edge point instead,
// for a drag that has left the panel; the distance is then the unclamped hit's.
[[nodiscard]] inline std::optional<Hit> Intersect(const Ray& ray, const Shape& s, bool clampToEdge)
{
    return IsFlat(s) ? detail::IntersectFlat(ray, s, clampToEdge) : detail::IntersectCylinder(ray, s, clampToEdge);
}

// Continuous pixel position of a uv, kept inside [0, w) x [0, h).
[[nodiscard]] inline DVec2 UvToPixel(DVec2 uv, uint32_t w, uint32_t h)
{
    const double pw = static_cast<double>(w), ph = static_cast<double>(h);
    const double x = std::clamp(uv.x, 0.0, 1.0) * pw;
    const double y = std::clamp(uv.y, 0.0, 1.0) * ph;
    return DVec2(std::min(x, std::nextafter(pw, 0.0)), std::min(y, std::nextafter(ph, 0.0)));
}

// The point of the panel at a uv, in the panel's frame (the inverse of Intersect).
[[nodiscard]] inline DVec3 UvToPanelPoint(DVec2 uv, const Shape& s)
{
    const double y = (0.5 - uv.y) * Height(s);
    if (IsFlat(s))
        return DVec3((uv.x - 0.5) * s.widthM, y, 0.0);
    const double r = Radius(s);
    const double theta = (uv.x - 0.5) * s.widthM / r;
    return DVec3(r * std::sin(theta), y, r * (1.0 - std::cos(theta)));
}

// The panel's surface frame at a uv: origin on the surface, +Z the front normal, +X along the
// panel's width, in the panel's frame. For a cursor lying on the panel.
[[nodiscard]] inline DMat4 UvToPanelFrame(DVec2 uv, const Shape& s)
{
    DMat4 m(1.0);
    if (!IsFlat(s))
    {
        const double r = Radius(s);
        const double theta = (uv.x - 0.5) * s.widthM / r;
        m = glm::rotate(DMat4(1.0), -theta, DVec3(0.0, 1.0, 0.0));
    }
    m[3] = DVec4(UvToPanelPoint(uv, s), 1.0);
    return m;
}

} // namespace bhr::vrpanel
