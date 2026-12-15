#include "Assets/ImageWriter.h"

// The only definition of the stb_image_write implementation in the project.
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace bhr {

bool WritePngRgb8(const std::string& path, int width, int height, const uint8_t* rgb)
{
    return stbi_write_png(path.c_str(), width, height, 3, rgb, width * 3) != 0;
}

std::vector<uint8_t> Half4ToRgb8(const geo::Half4* pixels, size_t count)
{
    auto q = [](uint16_t h) {
        float v = geo::HalfBitsToFloat(h);
        v = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
        return static_cast<uint8_t>(v * 255.0f + 0.5f);
    };
    std::vector<uint8_t> rgb(count * 3);
    for (size_t i = 0; i < count; ++i)
    {
        rgb[i * 3 + 0] = q(pixels[i].x);
        rgb[i * 3 + 1] = q(pixels[i].y);
        rgb[i * 3 + 2] = q(pixels[i].z);
    }
    return rgb;
}

bool WriteHalf4Png(const std::string& path, int width, int height, const geo::Half4* pixels)
{
    const std::vector<uint8_t> rgb =
        Half4ToRgb8(pixels, static_cast<size_t>(width) * static_cast<size_t>(height));
    return WritePngRgb8(path, width, height, rgb.data());
}

} // namespace bhr
