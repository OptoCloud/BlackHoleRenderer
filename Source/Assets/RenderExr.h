#pragma once

// Assets/RenderExr.h - the layout of the full render's EXR (docs/Image-Export.md): part 0
// "beauty" (scene-linear R G B half, Rec.709 primaries, no alpha) and part 1 "data" (float32
// data layers with defined values on every pixel). Built from the raw GPU targets of the tile
// renderer (Trace/TileRenderer.h) after the readback; CPU only, unit-tested in
// Tests/TestRenderExr.cpp.
//
// Data layers:
//   closestR.Z      minimum Kerr radius of the centre ray, scene units (M = blackHole.mass);
//                   absorbed rays: the outer horizon radius; untraced pixels: 0
//   escapeDir.X/Y/Z unit exit direction of the centre ray, Kerr-Schild world axes (spin +Z);
//                   0 0 0 unless the centre ray escaped
//   hit.id          centre-ray class: 0 untraced, 1 absorbed, 2 escaped, 3 step budget
//                   exhausted, 4 disk / companion star / scene object
//   hit.maxed       1 when any ray of the pixel ran out of steps (and added black), else 0
//   samples.count   rays traced for the pixel (0 = untraced)
//   steps.count     integrator steps of the centre ray (0 for the closed-form far field)
// Optional (observerLayers):
//   obsDir.X/Y/Z    direction the pixel's light arrives from, in the observer's rest frame
//                   (after aberration), world-aligned axes; unit vector

#include "Assets/ExrWriter.h"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bhr::exr {

// The tile renderer's targets as read back, row major, top-left pixel first.
struct TraceTargets
{
    int width  = 0;
    int height = 0;
    std::span<const std::uint16_t> color;      // RGBA16F: 4 half values per pixel (alpha ignored)
    std::span<const std::uint32_t> hitMask;    // HIT_* in the low byte | HIT_FLAG_SUB_MAXED (Codes.hlsli)
    std::span<const std::uint32_t> stepCount;
    std::span<const float>         closestR;
    std::span<const std::uint32_t> ssaaCount;
    std::span<const float>         escapeDir;  // RGBA32F: 4 floats per pixel
};

// The camera's pinhole, for the observer-frame direction layer: the world-aligned basis of
// the observer frame and the vertical field of view (the metadata's camera.basis*, fovY).
struct PinholeCamera
{
    Vec3d  right{1.0, 0.0, 0.0};
    Vec3d  up{0.0, 1.0, 0.0};
    Vec3d  forward{0.0, 0.0, -1.0};
    double fovY = 1.0471975511965976;  // radians
};

struct RenderExrOptions
{
    bool          dataLayers     = true;   // the "data" part
    bool          observerLayers = false;  // obsDir.X/Y/Z in the data part
    PinholeCamera camera;                  // used by observerLayers
};

// Owns the converted data layers; Parts() points into this object and into `targets`.
class RenderExr
{
public:
    RenderExr(const TraceTargets& targets, const RenderExrOptions& options);

    // beauty (+ data). `beautyAttributes` go on part 0 (the metadata), the layer legend on
    // the data part.
    [[nodiscard]] std::vector<Part> Parts(std::vector<Attribute> beautyAttributes) const;

    [[nodiscard]] std::span<const float> Layer(std::string_view name) const;  // for tests

private:
    TraceTargets       m_t;
    RenderExrOptions   m_o;
    std::vector<float> m_closest, m_escX, m_escY, m_escZ, m_hitId, m_hitMaxed, m_samples, m_steps;
    std::vector<float> m_obsX, m_obsY, m_obsZ;
};

// The legend written on the data part as attributes (bhr:layers, bhr:hitClasses).
[[nodiscard]] std::vector<Attribute> DataPartLegend();

// Typed attributes from a JSON object: every number as a double, booleans as int 0/1,
// strings as strings, 3-number arrays as V3d, other number arrays element by element;
// nested objects join their keys with '.'. Names are `prefix` + path, e.g.
// "bhr:blackHole.spin". Null and empty values are skipped.
[[nodiscard]] std::vector<Attribute> AttributesFromJson(const nlohmann::json& j, std::string_view prefix = "bhr:");

// The renderer's metadata block on part 0: the JSON text verbatim in "comments" (the
// PostProcessor and scripts read it there) and every value as a typed "bhr:" attribute.
// Text that is not a JSON object goes into "comments" only; empty text gives nothing.
[[nodiscard]] std::vector<Attribute> MetadataAttributes(std::string_view jsonText);

// The beauty part's colour statement (chromaticities is set on the part itself).
[[nodiscard]] std::vector<Attribute> BeautyColourAttributes();

// The light direction through the centre of pixel (x, y) of a width x height image, unit.
[[nodiscard]] Vec3d PixelDirection(const PinholeCamera& cam, int width, int height, int x, int y);

} // namespace bhr::exr
