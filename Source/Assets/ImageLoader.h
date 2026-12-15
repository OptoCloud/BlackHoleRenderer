#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bhr {

struct HdrImage
{
    std::vector<float> pixels; // RGBA float data, linear
    int width  = 0;
    int height = 0;
};

class ImageLoader
{
public:
    // Loads an image as linear RGBA float, regardless of source format:
    //   .hdr            - Radiance HDR, already linear (stb, untouched)
    //   .exr            - OpenEXR, already linear (Imf::RgbaInputFile)
    //   .jpg/.jpeg/.png - 8-bit LDR, explicit sRGB->linear decode (stb's
    //                     8-bit loader does NOT do this conversion itself —
    //                     skipping it silently flattens/darkens the result)
    // Used for both equirectangular panoramas and individual cubemap faces;
    // the loader has no opinion on layout, only on getting correct linear
    // floats out of whatever format is on disk.
    static HdrImage Load(const std::string& path);
};

} // namespace bhr
