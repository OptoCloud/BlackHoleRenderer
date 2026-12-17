#pragma once

// BlackHole/RedshiftCull.h - which camera rays are redshifted out of sight, whatever they hit.
// Pure maths, tested on the CPU (Tests/TestRedshiftCull.cpp).
//
// A camera ray has unit local energy and keeps its p_t along the path, so the camera's own
// frequency ratio is g = 1 / p_t (behind a fast ship it is about 1 / (2 gamma)). Every emitter
// the preview tracer shades is bounded in g:
//   sky   SkyDopplerKS multiplies a channel by at most expm1(x) / expm1(x / g^s), x the Planck
//         exponent of the reddest channel at the hottest fitted temperature, s the strength;
//   disk  radiance <= (g G)^4 L, where L bounds the emission and G is the largest frequency
//         ratio a distant static observer can see on the gas (DiskBlueshiftBound).
// Below the threshold every one of them is under `eps`, so the ray is black to within `eps`.
// The star and the scene object have no bound here: with either on, nothing is culled.
// Any new emitter has to join the bound or switch the cull off.

#include "BlackHole/BlackHoleParams.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace bhr {

// Below this a value stored in the tracer's rgba16f target is zero: culling is bit-exact.
inline constexpr double kRedshiftCullExactEps = 1.0 / (1 << 25);

// Half an 8-bit sRGB step near black, in scene radiance, at a display exposure.
[[nodiscard]] inline double RedshiftCullDisplayEps(double exposureEV)
{
    return 0.5 / (255.0 * 12.92) / std::exp2(exposureEV);
}

// Above any sky radiance (the procedural sky clamps at 6e4, rgba16f cubemaps at 65504; a
// starfield point is far below this). The sky bound is exponential in 1/g, so it costs little.
inline constexpr double kRedshiftCullSkyMax = 1e12;
// Headroom on the disk's g: integrator drift, the gas's interpolated momentum, the bound's
// sample grid. The sky needs none: its g is 1 / p_t, known exactly at the camera.
inline constexpr double kRedshiftCullDiskMargin = 2.0;

// The g below which a sky of radiance <= maxRadiance stays under eps (Doppler strength 1).
[[nodiscard]] inline double SkyCullG(double eps, double maxRadiance)
{
    const double x = 14388.0 / (0.610 * 40000.0);   // SkyDoppler.hlsli: red channel, T max
    return x / std::log1p(std::expm1(x) * maxRadiance / eps);
}

// The largest nu_infinity / nu_gas over all photon directions, for gas on the disk's circular
// orbit at Kerr radius r and polar cosine cosTheta. For a metric with Killing vector d/dt and
// gas 4-velocity u it is exactly -u_t + sqrt(u_t^2 + g_tt). Infinity where the orbit is not
// (safely) timelike.
[[nodiscard]] inline double GasBlueshiftBound(double M, double a, double dir, double r, double cosTheta)
{
    const double s     = dir < 0.0 ? -1.0 : 1.0;
    const double sqM   = std::sqrt(M);
    const double omega = s * sqM / (r * std::sqrt(r) + s * a * sqM);
    const double z     = r * cosTheta;
    const double sin2  = std::max(1.0 - cosTheta * cosTheta, 0.0);
    const double f     = 2.0 * M * r * r * r / (r * r * r * r + a * a * z * z);
    const double lv    = 1.0 - omega * a * sin2;
    const double norm  = 1.0 - omega * omega * (r * r + a * a) * sin2 - f * lv * lv;
    if (!(norm > 0.05))
        return std::numeric_limits<double>::infinity();
    const double ut    = 1.0 / std::sqrt(norm);
    const double utLow = ut * (-1.0 + f * lv);
    return -utLow + std::sqrt(std::max(utLow * utLow - 1.0 + f, 0.0));
}

// GasBlueshiftBound over the emitting region: rIn..rOut and, for a volume disk of scale height
// H = hr r, out to 4 H above the plane (DiskVolume.hlsl).
[[nodiscard]] inline double DiskBlueshiftBound(double M, double a, double dir, double rIn, double rOut, double hr)
{
    constexpr int kR = 64, kZ = 9;
    const double  r0 = std::max(rIn, 1e-3 * M), r1 = std::max(rOut, r0);
    double        bound = 0.0;
    for (int i = 0; i < kR; ++i)
    {
        const double r    = r0 * std::pow(r1 / r0, static_cast<double>(i) / (kR - 1));
        const double cMax = hr > 0.0 ? std::min(4.0 * std::max(hr * r, 1e-3) / r, 1.0) : 0.0;
        for (int j = 0; j < kZ; ++j)
            bound = std::max(bound, GasBlueshiftBound(M, a, dir, r, cMax * j / (kZ - 1)));
    }
    return bound;
}

// Upper bound on the disk's radiance at g = 1 (Disk.hlsl ShadeDiskGX and the ring gain).
[[nodiscard]] inline double DiskRadianceBound(const GpuBlackHole& bh)
{
    const double R        = std::max(static_cast<double>(bh.sunDirSize.w), 0.0);
    const double sun      = std::max({bh.sunColor.x, bh.sunColor.y, bh.sunColor.z, 0.0f});
    const double thermal  = std::max(static_cast<double>(bh.diskLook.y), 0.0) * (0.22 + 1.55);
    const double ringGain = std::max(static_cast<double>(bh.diskLook2.z), 1.0);
    return (thermal + 0.35 * R * R * sun) * ringGain;
}

// Camera rays with p_t above the result are black to within eps. 0 = cull nothing.
[[nodiscard]] inline float RedshiftCullPt(const GpuBlackHole& bh, double eps)
{
    const double strength = std::min(static_cast<double>(bh.diskLook3.w), 1.0);
    const bool   debug    = static_cast<int>(bh.diskParams.w) != 0;
    if (!(eps > 0.0) || !(strength > 0.0) || debug || bh.starPosRadius.w > 0.0f || bh.objPosSize.w > 0.0f)
        return 0.0f;

    double g = std::pow(SkyCullG(eps, kRedshiftCullSkyMax), 1.0 / strength);
    if (std::abs(bh.diskParams.x) > 0.5f)
    {
        const double radiance = DiskRadianceBound(bh);
        if (radiance > 0.0)
        {
            const double G = DiskBlueshiftBound(bh.centerMass.w, bh.spinAndRadii.x, bh.diskParams.x < 0.0f ? -1.0 : 1.0,
                                                bh.diskParams.y, bh.diskParams.z, bh.diskLook2.w);
            g = std::min(g, std::pow(eps / radiance, 0.25) / (G * kRedshiftCullDiskMargin));
        }
    }
    return g > 0.0 && g < 1.0 ? static_cast<float>(1.0 / g) : 0.0f;
}

} // namespace bhr
