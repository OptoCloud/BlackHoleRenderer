#include "Assets/ImageWriter.h"
#include "PostProcessCore/OutputDither.h"

#include <algorithm>

// The only definition of the stb_image_write implementation in the project.
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace bhr {

bool WritePngRgb8(const std::string& path, int width, int height, const uint8_t* rgb)
{
    return stbi_write_png(path.c_str(), width, height, 3, rgb, width * 3) != 0;
}

std::vector<uint8_t> Half4ToRgb8(const geo::Half4* pixels, size_t count, int width, PngDither dither)
{
    auto clamp01 = [](uint16_t h) { return std::clamp(geo::HalfBitsToFloat(h), 0.0f, 1.0f); };
    std::vector<uint8_t> rgb(count * 3);
    if (dither.strength <= 0.0f || width <= 0)
    {
        for (size_t i = 0; i < count * 3; ++i)
            rgb[i] = static_cast<uint8_t>(clamp01((&pixels[i / 3].x)[i % 3]) * 255.0f + 0.5f);
        return rgb;
    }
    const auto w = static_cast<size_t>(width);
    for (size_t i = 0; i < count; ++i)
    {
        const auto x = static_cast<uint32_t>(i % w), y = static_cast<uint32_t>(i / w);
        for (uint32_t c = 0; c < 3; ++c)
        {
            const float noise = post::DitherTpdf(x, y, c, dither.seed);
            const float e = post::DitherQuantize(clamp01((&pixels[i].x)[c]), post::kDitherLevels8, dither.strength, noise);
            rgb[i * 3 + c] = static_cast<uint8_t>(e * post::kDitherLevels8 + 0.5f);   // e is code / 255
        }
    }
    return rgb;
}

PngDither PngDitherFromEnv(uint32_t seed)
{
    return {.strength = post::EnvDitherStrength().value_or(1.0f), .seed = seed};
}

bool WriteHalf4Png(const std::string& path, int width, int height, const geo::Half4* pixels, PngDither dither)
{
    const std::vector<uint8_t> rgb =
        Half4ToRgb8(pixels, static_cast<size_t>(width) * static_cast<size_t>(height), width, dither);
    return WritePngRgb8(path, width, height, rgb.data());
}

} // namespace bhr
