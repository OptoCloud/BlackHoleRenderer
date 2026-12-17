#pragma once

// Assets/IccProfile.h - small ICC v4.3 display profiles (matrix/TRC, about 500 bytes) built
// in code for the picture exports that tag colour with an ICC profile (TIFF; PNG iCCP for
// readers that predate cICP). sRGB and Display P3 get the sRGB curve as a parametric
// curve (type 3), the linear spaces and scRGB an identity curve; the colorants are the
// primaries adapted from D65 to the D50 connection space with Bradford (the 'chad' tag holds
// that matrix). PQ and HLG have no matrix/TRC form: they return an empty profile.

#include "Assets/ColorSpace.h"

#include <cstdint>
#include <vector>

namespace bhr::image {

[[nodiscard]] std::vector<uint8_t> BuildIccProfile(ColorSpace color);

// s15Fixed16Number of the ICC specification: round(v * 65536), as a signed 32-bit value.
[[nodiscard]] int32_t ToS15Fixed16(double v);

} // namespace bhr::image
