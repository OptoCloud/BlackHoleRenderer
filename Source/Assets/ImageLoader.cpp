#include "ImageLoader.h"
#include "Utils/Log.h"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <ImfRgbaFile.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>

namespace bhr {

namespace {

std::string LowerExtension(const std::string& path)
{
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos)
        return "";
    std::string ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

float SrgbToLinear(float c)
{
    return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// Radiance .hdr - already linear, stb's float loader is correct as-is.
HdrImage LoadRadianceHdr(const std::string& path)
{
    int w, h, channels;
    stbi_set_flip_vertically_on_load(false);
    float* data = stbi_loadf(path.c_str(), &w, &h, &channels, 0);
    if (!data)
        throw std::runtime_error("ImageLoader: failed to load '" + path + "' (" + stbi_failure_reason() + ")");

    HdrImage img;
    img.width  = w;
    img.height = h;
    img.pixels.resize(static_cast<size_t>(w) * h * 4);
    for (int i = 0; i < w * h; i++)
    {
        img.pixels[i * 4 + 0] = (channels >= 1) ? data[i * channels + 0] : 0.f;
        img.pixels[i * 4 + 1] = (channels >= 2) ? data[i * channels + 1] : 0.f;
        img.pixels[i * 4 + 2] = (channels >= 3) ? data[i * channels + 2] : 0.f;
        img.pixels[i * 4 + 3] = 1.f;
    }
    stbi_image_free(data);
    return img;
}

// 8-bit LDR (jpg/png) - stb hands back raw 0..255 samples with no notion of
// color space, so the sRGB->linear decode has to happen here explicitly.
// Skipping it (e.g. by reusing stbi_loadf, which just divides by 255) leaves
// the image looking flat/too-dark once it's treated as linear downstream.
HdrImage LoadLdrWithSrgbDecode(const std::string& path)
{
    int w, h, channels;
    stbi_set_flip_vertically_on_load(false);
    uint8_t* data = stbi_load(path.c_str(), &w, &h, &channels, 0);
    if (!data)
        throw std::runtime_error("ImageLoader: failed to load '" + path + "' (" + stbi_failure_reason() + ")");

    HdrImage img;
    img.width  = w;
    img.height = h;
    img.pixels.resize(static_cast<size_t>(w) * h * 4);
    for (int i = 0; i < w * h; i++)
    {
        for (int c = 0; c < 3; c++)
        {
            const float byteVal = (channels > c) ? data[i * channels + c] / 255.f : 0.f;
            img.pixels[i * 4 + c] = SrgbToLinear(byteVal);
        }
        // PNG coverage is already linear, even when RGB is sRGB.
        img.pixels[i * 4 + 3] = channels == 4 ? data[i * channels + 3] / 255.f : 1.f;
    }
    stbi_image_free(data);
    return img;
}

// OpenEXR - already linear. Imf::Rgba stores `half`, which implicitly
// converts to float, so no manual bit-twiddling is needed.
HdrImage LoadExr(const std::string& path)
{
    Imf::RgbaInputFile file(path.c_str());
    const Imath::Box2i dw = file.dataWindow();
    const int w = dw.max.x - dw.min.x + 1;
    const int h = dw.max.y - dw.min.y + 1;

    std::vector<Imf::Rgba> raw(static_cast<size_t>(w) * h);
    file.setFrameBuffer(raw.data() - dw.min.x - static_cast<ptrdiff_t>(dw.min.y) * w, 1, w);
    file.readPixels(dw.min.y, dw.max.y);

    HdrImage img;
    img.width  = w;
    img.height = h;
    img.pixels.resize(raw.size() * 4);
    for (size_t i = 0; i < raw.size(); i++)
    {
        img.pixels[i * 4 + 0] = raw[i].r;
        img.pixels[i * 4 + 1] = raw[i].g;
        img.pixels[i * 4 + 2] = raw[i].b;
        img.pixels[i * 4 + 3] = raw[i].a;
    }
    return img;
}

} // namespace

HdrImage ImageLoader::Load(const std::string& path)
{
    const std::string ext = LowerExtension(path);

    HdrImage img;
    if (ext == ".hdr")
        img = LoadRadianceHdr(path);
    else if (ext == ".exr")
        img = LoadExr(path);
    else if (ext == ".jpg" || ext == ".jpeg" || ext == ".png")
        img = LoadLdrWithSrgbDecode(path);
    else
        throw std::runtime_error("ImageLoader: unsupported image format '" + ext + "' for " + path);

    LOG_INFO("ImageLoader: loaded {}x{} from {}", img.width, img.height, path);
    return img;
}

} // namespace bhr
