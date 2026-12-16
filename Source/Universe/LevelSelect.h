#pragma once

// Universe/LevelSelect.h - the one level-of-detail rule for every object: how an object of a given
// size and brightness, at a given distance, is represented in the picture. Pure functions, tested
// in Tests/TestUniverseLevelSelect.cpp.
//
// The thresholds are the starfield's (Shaders/FlatSpace/Starfield.hlsli), so a generated object
// changes representation where a drawn star does:
//   Culled   beyond the caller's reach (the generator does not hold it one by one any more).
//   Glow     a point of it would peak below the visibility radiance: the starfield leaves such a
//            star to the summed glow ("Each band's reach is also cut ...", docs/Sky-and-Starfield.md).
//            The peak of a point of disc radiance B and angular radius a through the point kernel
//            of sigma p is 0.4 B a^2 / p^2 (SfAddStar's flux 0.8 pi a^2 B over 2 pi p^2).
//   Point    visible, smaller than its footprint: SfAddStar's point part (a < p).
//   Disc     p <= a < 2 p: SfAddStar fades the point into the disc over this range.
//   Surface  a >= 2 p: an opaque resolved disc; the object's own representation from here in.
// p is the kernel footprint the caller renders with (SfKernel::pxSky: half a pixel for the per-ray
// kernel, a pixel for the full render's per-pixel kernel), in radians.
//
// A resolved object (Disc or Surface) keeps that level however dim it is: it still hides what is
// behind it. Every boundary has the far tier's 5 % hysteresis (App/FarTier.h): once past a boundary
// a level is kept until its measure falls 5 % below the threshold, so nothing flickers there.
// `compression` >= 1 is the aberration's angular compression ahead of a fast camera: the apparent
// angular radius is a / compression (the brightness test uses the unshifted radiance, as the
// starfield's cut does).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace bhr::universe {

enum class Level : uint8_t { Culled, Glow, Point, Disc, Surface };

// BlackHoleParams::kStarVisibleRadiance (a test checks they agree): 1e-3 of display white.
constexpr double kLevelVisibleRadiance = 1.0e-3;
constexpr double kLevelPointPeak       = 0.4;    // peak = 0.4 B a^2 / p^2
constexpr double kLevelDiscStart       = 1.0;    // a / p where the disc starts (SfAddStar smoothstep(1, 2))
constexpr double kLevelDiscFull        = 2.0;    // and where it is fully opaque
constexpr double kLevelHysteresis      = 0.95;   // FarTier's k

struct LevelInput
{
    double radius       = 0.0;      // the object's radius (any length unit, the same as distance)
    double distance     = 1.0;      // from the camera
    double footprint    = 1e-3;     // p, radians
    double compression  = 1.0;      // >= 1: apparent angular size / compression
    double discRadiance = 0.0;      // B on the sun-disc scale (600 at 5772 K); <= 0: no brightness test
    double visibleRadiance = kLevelVisibleRadiance;   // divided by the exposure gain, as the starfield does
    double reach        = std::numeric_limits<double>::infinity();   // Culled beyond this distance
};

// The angular radius the level rule uses (radians).
[[nodiscard]] inline double ApparentRadius(const LevelInput& in)
{
    const double d = std::max(in.distance, 0.0);
    const double a = d > 0.0 ? in.radius / d : std::numeric_limits<double>::infinity();
    return a / std::max(in.compression, 1.0);
}

// This frame's level, from the last one (`prev`, for the hysteresis). A new object passes Culled.
[[nodiscard]] inline Level SelectLevel(const LevelInput& in, Level prev = Level::Culled)
{
    // Measure q >= 1 means "at least this level"; once there, 0.95 is enough to stay.
    const auto pass = [prev](double q, Level at) { return q >= (prev >= at ? kLevelHysteresis : 1.0); };

    const double reachQ = in.distance > 0.0 ? in.reach / in.distance : std::numeric_limits<double>::infinity();
    if (!pass(reachQ, Level::Glow))
        return Level::Culled;

    const double p = std::max(in.footprint, 1e-300);
    const double a = ApparentRadius(in);
    const double s = a / p;

    if (pass(s / kLevelDiscFull, Level::Surface))
        return Level::Surface;
    if (pass(s / kLevelDiscStart, Level::Disc))
        return Level::Disc;
    if (in.discRadiance <= 0.0)
        return Level::Point;
    const double peak = kLevelPointPeak * in.discRadiance * s * s;
    return pass(peak / std::max(in.visibleRadiance, 1e-300), Level::Point) ? Level::Point : Level::Glow;
}

} // namespace bhr::universe
