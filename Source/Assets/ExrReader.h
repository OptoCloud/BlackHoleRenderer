#pragma once

// Assets/ExrReader.h - reading EXR files: every part, channel and typed attribute
// (exr::ReadExr), and the flat float view the golden-image compare uses (ReadExrChannels,
// Assets/GoldenCompare.h). Half and float channels convert exactly; uint32 channels convert to
// float for the compare (exact below 2^24, which covers the step and ray counts and the hit ids).

#include "Assets/ExrWriter.h"
#include "Assets/GoldenCompare.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace bhr::exr {

// Values of half and float channels come back as float (exact), uint as uint32.
struct ReadChannel
{
    std::string                name;
    PixelType                  type = PixelType::Float;
    std::vector<float>         values;  // half and float channels
    std::vector<std::uint32_t> uints;   // uint channels

    [[nodiscard]] float At(std::size_t i) const
    {
        return type == PixelType::Uint ? static_cast<float>(uints[i]) : values[i];
    }
};

struct ReadPart
{
    std::string                   name;      // empty in a single-part file without a name
    std::vector<ReadChannel>      channels;  // in file order (sorted by name, as OpenEXR stores them)
    Compression                   compression = Compression::Zip;
    std::vector<Attribute>        attributes;  // attributes of a type exr::AttributeValue holds, minus the required ones
    std::optional<Chromaticities> chromaticities;

    [[nodiscard]] const ReadChannel* Find(std::string_view channel) const;
    [[nodiscard]] const Attribute*   FindAttribute(std::string_view attribute) const;
};

struct ReadImage
{
    int                   width  = 0;
    int                   height = 0;
    bool                  multiPart = false;
    std::vector<ReadPart> parts;  // in file order

    [[nodiscard]] const ReadPart* FindPart(std::string_view part) const;
};

// Reads every part and channel of `path`. Returns an empty string on success, else the reason.
[[nodiscard]] std::string ReadExr(const std::filesystem::path& path, ReadImage& out);

// The parts of `in` as writable parts that point into `in` (all channels, attributes,
// compression, chromaticities): for tools that copy a file through, adding attributes or
// parts. Float data of half channels is written back as half (exact). `in` must outlive them.
[[nodiscard]] std::vector<Part> PartsFrom(const ReadImage& in);

} // namespace bhr::exr

namespace bhr {

// Every channel of every part, sorted by name (names are unique across the renderer's parts).
// Returns false (and sets error) on any OpenEXR failure or a channel name used twice.
bool ReadExrChannels(const std::string& path, golden::Image& out, std::string* error = nullptr);

} // namespace bhr
