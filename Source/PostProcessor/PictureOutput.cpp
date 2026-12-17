// What one graded frame is written to: the EXR copy-through, the display picture, the legacy PNG.

#include "PostProcessor/PictureOutput.h"

#include "Assets/ExrReader.h"
#include "Assets/ExrWriter.h"
#include "Assets/ImageWriter.h"
#include "PostProcessCore/PostSettingsJson.h"

#include <fmt/format.h>
#include <nlohmann/json.hpp>

#include <cstdio>

namespace bhr::post {

// The EXR output is the input carried through: every part (beauty, data), every attribute and
// the JSON block, plus what the grade was (bhr:post) and where the graded picture went. The
// graded picture itself is display-referred and goes only to the display files.
bool WriteOutputs(const std::string& inPath, const FrameOutputs& out, uint32_t w, uint32_t h,
                  const std::vector<geo::Half4>& graded, const PostProcessSettings& r, const image::PictureOptions& picture)
{
    if (!out.exrPath.empty())
    {
        exr::ReadImage in;
        if (std::string err = exr::ReadExr(inPath, in); !err.empty())
        {
            fmt::print(stderr, "Failed to read '{}' for the EXR copy: {}\n", inPath, err);
            return false;
        }
        std::vector<exr::Part> parts = exr::PartsFrom(in);
        parts[0].attributes.push_back({"bhr:post", PostSettingsToJson(r).dump()});
        parts[0].attributes.push_back({"bhr:postSource", inPath});
        if (!out.picturePath.empty())
        {
            parts[0].attributes.push_back({"bhr:gradedPicture", out.picturePath});
            parts[0].attributes.push_back({"bhr:gradedColorSpace", std::string(image::Info(picture.color).key)});
        }
        else if (!out.pngPath.empty())
            parts[0].attributes.push_back({"bhr:gradedPicture", out.pngPath});
        if (std::string err = exr::WriteExr(out.exrPath, in.width, in.height, parts); !err.empty())
        {
            fmt::print(stderr, "Failed to write '{}': {}\n", out.exrPath, err);
            return false;
        }
    }
    // The display picture: linear display-referred (the grade at gamma 1), encoded and tagged
    // in its colour space.
    if (!out.picturePath.empty())
    {
        const std::vector<float> rgba = image::HalfToFloat(graded);
        const image::LinearImageView view{.width = static_cast<int>(w), .height = static_cast<int>(h), .channels = 4,
                                          .pixels = rgba};
        if (std::string err = image::WritePicture(out.picturePath, view, picture); !err.empty())
        {
            fmt::print(stderr, "Failed to write '{}': {}\n", out.picturePath, err);
            return false;
        }
    }
    // The legacy picture: 8-bit, gamma-encoded by the grade, dithered (seed: the frame; BHR_DITHER).
    if (!out.pngPath.empty()
        && !WriteHalf4Png(out.pngPath, static_cast<int>(w), static_cast<int>(h), graded.data(), PngDitherFromEnv(r.frameIndex)))
    {
        fmt::print(stderr, "Failed to write '{}'\n", out.pngPath);
        return false;
    }
    return true;
}

} // namespace bhr::post
