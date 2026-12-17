#pragma once

// Universe/StarStaleness.h - how long a star cache stays valid while the observer moves.
//
// Pure maths, no state. The stars are at rest in the hole's rest frame; a cache built with the
// observer at x_ref holds for a star at distance >= d_in while the observer is within
//     Dx = eps * d_in / sin(theta')          (>= eps * d_in in every direction)
// of x_ref: the apparent angular speed of a static star is gamma beta c sin(theta') / d, the
// aberration magnification 1 / (gamma (1 + beta cos theta)) and the time dilation cancel, so
// the bound is a displacement in the rest frame and does not depend on the speed. The speed
// only sets how often the displacement is reached.
//
// Three tolerances (angles in rad, apparent, camera frame):
//   kPixelEps  a point whose direction is cached as a value: a quarter pixel (1 mrad / px).
//   kBinEps    the angle a star's direction may drift from the one it was binned at, when the
//              reader widens the bins it looks into by that drift (NearStars.h: bins of 0.098
//              rad; the 3 x 3 read then spans at most 0.03 + kBinEps / 2 per step, under a bin).
//   kFluxTol   a smooth cached value (glow): half an 8-bit code value, relative.
//
// Frame times are ship (proper) times; divide by the ship's timeRate for wall time.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace bhr::universe::stale {

inline constexpr double kLightSpeed = 299792458.0;           // m / s
inline constexpr double kParsec     = 3.0856775814913673e16; // m
inline constexpr double kPixelEps   = 2.5e-4;
inline constexpr double kBinEps     = 0.045;
inline constexpr double kFluxTol    = 1.0 / 128.0;
inline constexpr double kBudgetShare = 0.5;                  // the other half is the build latency

// The shells: inner distance d_in (pc) of each, ratio about 4. Shell 0 starts at the nearest
// real star (Proxima, 1.3 pc); a star closer than that is in shell 0 as well.
inline constexpr std::array<double, 8> kShellInnerPc = {1.3, 5.0, 20.0, 80.0, 320.0, 1280.0, 5120.0, 20480.0};

// The shell a star at `distPc` belongs to: the last one whose inner distance it has reached.
[[nodiscard]] constexpr std::size_t ShellOf(double distPc)
{
    std::size_t s = 0;
    for (std::size_t i = 1; i < kShellInnerPc.size(); ++i)
        if (distPc >= kShellInnerPc[i])
            s = i;
    return s;
}

// Apparent angular speed (rad per ship second) of a static star at rest-frame distance `distM`,
// seen `sinThetaPrime` (sine of the camera-frame angle from the motion axis), for proper
// velocity gamma * beta (the flight model's momentum / mass).
[[nodiscard]] inline double ApparentRate(double gammaBeta, double sinThetaPrime, double distM)
{
    return gammaBeta * kLightSpeed * sinThetaPrime / distM;
}

// The rest-frame displacement (same unit as `dIn`) the observer may make before a star at
// distance >= dIn moves by more than `eps` rad in the camera frame.
[[nodiscard]] inline double PositionBound(double dIn, double eps, double sinThetaPrime = 1.0)
{
    return eps * dIn / std::max(sinThetaPrime, 1e-12);
}

// Ship time (s) until that displacement is used up at proper velocity gamma * beta.
[[nodiscard]] inline double StaleInterval(double dInM, double eps, double gammaBeta, double sinThetaPrime = 1.0)
{
    return PositionBound(dInM, eps, sinThetaPrime) / (std::max(gammaBeta, 1e-300) * kLightSpeed);
}

// A static source's flux changes as 1 / d^2; a relative change f needs a displacement of f d / 2.
[[nodiscard]] inline double FluxBound(double d, double f = kFluxTol) { return 0.5 * f * d; }

// The displacement budget (pc) of shell `i`: `share` of the bound, the rest is the latency.
// `candidates` (bins, lists) uses the looser bin margin, `values` the pixel bound.
[[nodiscard]] inline double ShellBudgetPc(std::size_t i, bool candidates, double share = kBudgetShare)
{
    return share * (candidates ? kBinEps : kPixelEps) * kShellInnerPc[std::min(i, kShellInnerPc.size() - 1)];
}

// A star closer than this to the observer can leave its bin within the budget, so it belongs
// to the list every ray walks (the close list).
[[nodiscard]] inline double CloseListDistance(double budget, double binEps = kBinEps) { return budget / binEps; }

// Where to build for: the observer's position at the moment the build is published, `latency`
// seconds from now, from its velocity and acceleration (second order).
[[nodiscard]] constexpr double PredictedPosition(double x, double v, double a, double latency)
{
    return x + v * latency + 0.5 * a * latency * latency;
}

// A rebuild must start when the budget would be used up within this many latencies.
inline constexpr double kLatencyMargin = 1.5;
[[nodiscard]] inline bool MustStartRebuild(double offset, double budget, double speed, double latency)
{
    return offset + speed * latency * kLatencyMargin >= budget;
}

// Both eyes can read one build when their separation is below the pixel bound of the nearest
// shell (it always is: 1.6e-18 of the world scale for an IPD of 64 mm).
[[nodiscard]] inline bool EyesShare(double eyeSeparationM, double dInPc)
{
    return eyeSeparationM < kPixelEps * dInPc * kParsec;
}

} // namespace bhr::universe::stale
