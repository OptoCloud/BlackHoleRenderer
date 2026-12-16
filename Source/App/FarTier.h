#pragma once

// App/FarTier.h - when the hole stops mattering to the picture. Pure maths, no GPU or GUI,
// so the thresholds are unit-tested (Tests/TestFarTier.cpp).
//
// p = radians per pixel, d = camera distance, S = radius of everything resolved (strong
// lensing zone, disk, star, object), N = tolerance in pixels, theta_E = sqrt(4M/d) the
// Einstein radius of the hole as a point lens for a sky at infinity.
//   tier 0 (traced)    d < 2 S / (N p)        the structure covers at least N pixels
//   tier 1 (sky only)  2 S / (N p) <= d       the hole is a point lens: only stars within a
//                                             few theta_E of it would move
//   tier 2 (unloaded)  d > 16 M / (N p)^2     theta_E < N p / 2: nothing moves by N/2 px,
//                      or the hole is outside the view by more than S/d + 8 M / (d N p),
//                      the radius inside which the sky is displaced by N/2 px or more.

#include "BlackHole/BlackHoleParams.h"
#include "Utils/Math.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bhr {

struct FarTierInput
{
    double   mass          = 1.0;
    DVec3    rel{0.0};              // camera position relative to the hole
    DVec3    forward{1.0, 0.0, 0.0}; // unit view direction
    double   fovY          = 1.0;   // vertical field of view, radians
    uint32_t heightPx      = 1080;
    double   aspect        = 16.0 / 9.0;
    double   tolerancePx   = 1.0;   // N
    double   featureRadius = 0.0;   // reach of disk / star / object (same units as rel); 0 = none
};

// S: beyond impact parameter b the bending is the weak-field series; its first omitted term,
// ~170 (M/b)^4, is under a quarter pixel for b > M (680 / p)^(1/4). Inside that, and wherever
// there is something to hit (featureRadius), the picture needs the tracer. p in radians per pixel.
[[nodiscard]] inline double FarResolvedRadius(double mass, double radPerPx, double featureRadius)
{
    return std::max(mass * std::pow(680.0 / radPerPx, 0.25), featureRadius);
}

// Tier 1 -> 2, in M: theta_E < N p / 2 beyond it.
[[nodiscard]] inline double FarUnloadDistance(double tolerancePx, double radPerPx)
{
    return 16.0 / ((tolerancePx * radPerPx) * (tolerancePx * radPerPx));
}

struct FarTierState
{
    int    tier       = 0;      // 0 traced, 1 sky only, 2 unloaded
    bool   culled     = false;  // tier 2 because the hole is out of view
    double dist       = 0.0;    // d, in M
    double skyDist    = 0.0;    // tier 0 -> 1, in M
    double unloadDist = 0.0;    // tier 1 -> 2, in M
};

// `prev` gives 5 % of hysteresis so the picture does not flip at a boundary.
inline FarTierState EvalFarTier(const FarTierInput& in, const FarTierState& prev)
{
    const double M = std::max(in.mass, 1e-9);
    const double d = glm::length(in.rel);
    const double N = std::max(in.tolerancePx, 0.1);
    const double p = in.fovY / std::max(in.heightPx, 1u);           // radians per pixel
    const double S = FarResolvedRadius(M, p, in.featureRadius);

    FarTierState out;
    out.dist       = d / M;
    out.skyDist    = 2.0 * S / (N * p) / M;
    out.unloadDist = FarUnloadDistance(N, p);

    // Out of view: the angle from the view axis to the hole, less the half diagonal of the
    // picture, exceeds the radius inside which anything is displaced by N/2 pixels.
    const double halfV = 0.5 * in.fovY, halfH = std::atan(std::tan(halfV) * in.aspect);
    const double halfDiag = std::atan(std::hypot(std::tan(halfV), std::tan(halfH)));
    const double offAxis = d > 0.0 ? std::acos(std::clamp(glm::dot(in.forward, -in.rel / d), -1.0, 1.0)) : 0.0;
    const double affected = d > 0.0 ? S / d + 8.0 * M / (d * N * p) : 10.0;
    const double k = 0.95;
    const bool culled = offAxis - halfDiag > affected * (prev.culled ? k : 1.0 / k);

    int tier = 0;
    if (out.dist > out.skyDist * (prev.tier >= 1 ? k : 1.0))    tier = 1;
    if (out.dist > out.unloadDist * (prev.tier >= 2 ? k : 1.0)) tier = 2;
    out.culled = culled && tier < 2;
    out.tier   = culled ? 2 : tier;
    return out;
}

// Reach of what a body draws around itself (disk, star, object), in scene units; 0 = none.
[[nodiscard]] inline double FarFeatureRadius(const BlackHoleParams& body)
{
    double r = 0.0;
    if (body.diskEnabled) r = std::max(r, static_cast<double>(body.diskOuterRadius));
    if (body.starEnabled) r = std::max(r, (body.starDistanceM + 4.0) * body.mass);
    if (body.objEnabled)  r = std::max(r, (body.objDistanceM + 4.0 * body.objHalfSizeM) * body.mass);
    return r;
}

// The viewer, for UpdateFarTier.
struct FarView
{
    DVec3    camPos{0.0};               // world position
    DVec3    forward{1.0, 0.0, 0.0};    // unit view direction
    double   fovY        = 1.0;         // radians
    uint32_t heightPx    = 1080;
    double   aspect      = 16.0 / 9.0;
    double   tolerancePx = 1.0;         // N
};

// This frame's tier of `body` (the parameters of the body in question, not a global one),
// from the last frame's (hysteresis).
[[nodiscard]] inline FarTierState UpdateFarTier(const FarTierState& prev, const BlackHoleParams& body, const FarView& view)
{
    return EvalFarTier({.mass          = body.mass,
                        .rel           = view.camPos - body.center,
                        .forward       = view.forward,
                        .fovY          = view.fovY,
                        .heightPx      = view.heightPx,
                        .aspect        = view.aspect,
                        .tolerancePx   = view.tolerancePx,
                        .featureRadius = FarFeatureRadius(body)},
                       prev);
}

} // namespace bhr
