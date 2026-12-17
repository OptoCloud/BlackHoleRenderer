#pragma once

// Assets/GoldenCompare.h - statistical image regression on named float channels.
//
// Renders are not bit reproducible (a few whole 64x8 trace units differ by about 1e-4
// relative from run to run), so a golden-image check cannot be a byte compare. This library
// compares two images channel by channel with robust metrics and derives its tolerances
// from measured run-to-run noise:
//
//   per-pixel error  e = |a-b| / (max(|a|,|b|) + floor)           HDR and float channels
//                    e = (a != b) ? 1 : 0                          count / mask channels
//   floor            = kFloorFraction * mean of |a| and |b|        (so black stays stable)
//
//   l1, l2      mean and RMS of e over the image
//   p999        99.9th percentile of e (the tail, not the mean)
//   maxErr      largest e
//   grossFrac   fraction of pixels with e > kGrossError
//   tileMean    worst tile (kTile x kTile pixels) mean of e of the } localised failures:
//               pixels that are not gross (count channels: all)  }
//   tileGross   worst tile fraction of pixels with e > kGross...  } a small wrong region is
//                                                                 } not averaged away
//   nonFinite   pixels whose finiteness differs, or non-finite values that differ (always 0)
//
// Statistic channels (the integrator step count) are not compared pixel by pixel: a 1e-4
// change of a ray moves its step count by a step. Both images are reduced to kTile x kTile
// tile means and e is the tile-mean difference divided by the documented noise bound of that
// tile (the noise model below), so e <= 1 is noise; l1, l2 are the mean and RMS of the tile e,
// p999, maxErr and tileMean its maximum, grossFrac and tileGross are 0.
//
// Tolerances: DeriveTolerances() compares every pair of N renders of the same scene, takes
// the worst value of each metric per channel and multiplies by a margin, never below
// NoiseFloor(): the stored precision (half or float rounding) and the documented run-to-run
// noise of the renderer (a perturbed 64x8 trace unit moves values by kUnitNoise relative and
// may flip up to kEdgePixels pixels per image and per tile on either side of an edge).
// CompareImages applies the same floor, so tolerances derived from bit-identical runs still
// pass the documented noise. Never set by what makes a test pass. Pure CPU, no OpenEXR:
// Assets/ExrReader.h loads files into these images.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <string>
#include <vector>

namespace bhr::golden {

inline constexpr float  kFloorFraction = 1e-3f;  // error floor, as a fraction of the channel mean
inline constexpr float  kGrossError    = 0.05f;  // a pixel is "grossly" wrong beyond 5 % relative
inline constexpr int    kTile          = 16;     // localisation tile edge in pixels
inline constexpr double kDefaultMargin = 4.0;    // tolerance = margin x worst observed noise
inline constexpr int    kMinNoiseRuns  = 5;      // pairs = N (N-1) / 2

// The documented run-to-run noise of a full render (AGENTS.md, docs/Testing.md): whole 64x8
// trace units differ by about kUnitNoise relative, and a ray that lands on the other side of
// an edge (shadow rim, disk edge) changes its pixel completely.
inline constexpr double kUnitNoise     = 1e-4;   // relative, per trace unit
inline constexpr double kNoiseMargin   = 4.0;    // floor = kNoiseMargin x kUnitNoise for float layers
inline constexpr int    kEdgePixels    = 4;      // pixels per image and per tile that may flip
inline constexpr double kMaxPixelError = 2.0;    // largest e of one pixel (opposite signs)
inline constexpr double kStepNoise     = 1.0;    // integrator steps a 1e-4 perturbation may add or remove

// How a channel is compared; chosen from the EXR channel name and storage type.
enum class ChannelKind : std::uint8_t
{
    Hdr,    // half float colour: noise floor is one half rounding step
    Float,  // float32 data layer (closestR, escapeDir): noise floor is one float rounding step
    Count,  // ids, flags and counts (hit.id, hit.maxed, samples.count, any uint): equal or not
    Statistic,  // integrator step count (steps.count): tile means within the noise bound
};

struct Channel
{
    std::string        name;
    ChannelKind        kind = ChannelKind::Hdr;
    std::vector<float> data;  // width * height, row major
};

struct Image
{
    int                  width  = 0;
    int                  height = 0;
    std::vector<Channel> channels;

    const Channel* Find(std::string_view name) const;
};

ChannelKind KindForChannel(std::string_view name, bool storedAsUint, bool storedAsFloat32);

struct Metrics
{
    double l1 = 0, l2 = 0, p999 = 0, maxErr = 0, grossFrac = 0, tileMean = 0, tileGross = 0;
    std::size_t nonFinite = 0;
    int         worstTileX = -1, worstTileY = -1;  // tile of tileMean, in tile units
};

// Metric limits of one channel; a metric above its limit fails the channel.
struct ChannelTolerance
{
    std::string name;
    ChannelKind kind = ChannelKind::Hdr;
    Metrics     limit;           // nonFinite and the tile position are ignored (nonFinite is exactly 0)
    Metrics     observedWorst;   // what the noise runs measured, kept for the record
};

struct ToleranceSet
{
    double      margin = kDefaultMargin;
    int         runs   = 0;
    int         width  = 0, height = 0;
    std::string device;  // free text: the GPU the noise runs were made on
    std::vector<ChannelTolerance> channels;

    const ChannelTolerance* Find(std::string_view name) const;
};

// Metrics of one channel pair (same size, width * height elements each).
Metrics CompareChannel(std::span<const float> a, std::span<const float> b, int width, int height,
                       ChannelKind kind);

struct ChannelReport
{
    std::string name;
    Metrics     metrics;
    std::vector<std::string> failures;  // "metric value > limit", empty when the channel passes
};

struct Report
{
    bool                       pass = true;
    std::vector<std::string>   problems;  // size or channel set mismatch, a channel without tolerance
    std::vector<ChannelReport> channels;

    // Multi-line human readable summary; failing channels first-class, passing ones one line each.
    std::string Summary() const;
};

// Compare candidate against baseline under the tolerances.
Report CompareImages(const Image& baseline, const Image& candidate, const ToleranceSet& tol);

// Tolerances from N >= 2 renders of the same scene (all pairs). kMinNoiseRuns is the stated
// minimum for a baseline that is committed; fewer is allowed for experiments.
ToleranceSet DeriveTolerances(std::span<const Image> runs, double margin = kDefaultMargin);

// The lowest limit each metric may have: the stored precision and the documented noise
// model (docs/Testing.md). Used by DeriveTolerances and again by CompareImages.
Metrics NoiseFloor(ChannelKind kind, int width, int height);

// Tolerances belong to the GPU they were measured on. Empty when `candidateDevice` (the
// render's job.gpu) is the blessed device or either name is unknown, else the reason to skip
// the check and re-bless on this GPU.
std::string DeviceMismatch(const ToleranceSet& tol, std::string_view candidateDevice);

// A baseline must not hold NaN or infinite colour: NaN would compare equal to NaN. Empty when
// every Hdr channel is finite, else the first offending channel and pixel.
std::string NonFiniteColour(const Image& image);

// JSON (implemented in GoldenJson.cpp so the header stays free of json.hpp).
std::string ToleranceToJson(const ToleranceSet& t);
bool        ToleranceFromJson(std::string_view text, ToleranceSet& out, std::string* error = nullptr);

}  // namespace bhr::golden
