#pragma once

// Assets/ExrWriter.h - the OpenEXR writer and reader every EXR export goes through
// (docs/Image-Export.md).
//
// A file is a list of parts written in the given order, each with its own channels,
// compression and typed header attributes. The renderer writes part 0 "beauty" (scene-linear
// R G B) and part 1 "data" (float32 data layers); a reader that knows only single-part files
// sees part 0. WriteOptions::singlePart flattens the parts into one part instead: part 0's
// channels keep their names, the others get "<part>." in front.
//
// Writes are atomic (a temporary file next to the target, renamed over it on success), half
// channels are clamped to the finite half range, and every failure comes back as text that
// names the path. Vulkan-free (OpenEXR + std only), unit-tested in Tests/TestExrWriter.cpp.

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace bhr::exr {

enum class PixelType : std::uint8_t
{
    Half,   // IEEE half, 16 bit (source data: the bits as uint16)
    Float,  // float32
    Uint,   // uint32
};

enum class Compression : std::uint8_t
{
    None,
    Zip,   // zlib, 16 scanlines per block (the default; exact and good on ids and counts)
    Zips,  // zlib, one scanline per block
    Piz,   // wavelet, lossless; better on noisy half data
};

// One channel of a part. `data` points at the value of pixel (0, 0), the top-left pixel;
// consecutive pixels are `pixelStride` bytes apart and rows width * pixelStride bytes apart.
// `source` is the type of the values in memory; it equals `type` except Float -> Half,
// which the writer converts.
struct Channel
{
    std::string      name;
    PixelType        type   = PixelType::Float;
    const std::byte* data   = nullptr;
    std::size_t      pixelStride = 0;
    std::optional<PixelType> source;  // empty: same as type
};

using Vec3d  = std::array<double, 3>;
using Mat44d = std::array<double, 16>;  // row major, Imath convention (row vectors, translation in row 3)
using AttributeValue = std::variant<std::string, int, float, double, Vec3d, Mat44d, std::vector<float>>;

struct Attribute
{
    std::string    name;
    AttributeValue value;
};

// CIE xy of red, green, blue and white, the OpenEXR `chromaticities` attribute.
using Chromaticities = std::array<float, 8>;
// Rec.709 / linear sRGB primaries, D65 white: the renderer's working space.
inline constexpr Chromaticities kRec709 = {0.64f, 0.33f, 0.30f, 0.60f, 0.15f, 0.06f, 0.3127f, 0.3290f};

struct Part
{
    std::string            name;
    std::vector<Channel>   channels;
    Compression            compression = Compression::Zip;
    std::vector<Attribute> attributes;
    std::optional<Chromaticities> chromaticities;
};

struct WriteOptions
{
    bool singlePart = false;  // one flat part: part 0's channels as they are, others "<part>.<channel>"
};

// Writes `parts` (in this order) to `path`. Returns an empty string on success, else the reason.
[[nodiscard]] std::string WriteExr(const std::filesystem::path& path, int width, int height,
                                   std::span<const Part> parts, const WriteOptions& options = {});

// The "comments" string attribute of part 0 (the JSON block of the renderer's files).
// Returns false if the file cannot be opened or has no such attribute.
bool ReadExrComments(const std::string& path, std::string& comments);

// Half conversion helpers (Imath half), for callers that build half data by hand.
[[nodiscard]] std::uint16_t FloatToHalfBits(float v);
[[nodiscard]] float         HalfBitsToFloat(std::uint16_t bits);

} // namespace bhr::exr

namespace bhr {
using exr::ReadExrComments;

// Transitional: the old flat single-part call, a thin wrapper over exr::WriteExr until every
// caller builds parts itself. RGBA16F -> name.R/G/B/A half, R32F -> name.Y float,
// R32U -> name.Y uint; an empty name is the unprefixed base.
struct ExrLayer
{
    enum class Format : std::uint8_t { RGBA16F, R32F, R32U };
    std::string name;
    Format      format = Format::RGBA16F;
    const void* data   = nullptr;  // tightly packed, width * height elements
};
bool WriteMultiLayerExr(const std::string& path, uint32_t width, uint32_t height,
                        const std::vector<ExrLayer>& layers, const std::string& metadata = "");
} // namespace bhr
