#pragma once

// Assets/TiffMemory.h - libtiff over a byte vector (TIFFClientOpenExt), for the TIFF picture
// writer and its read-back. Errors land in the stream's `error` (per handle, no global
// handler); warnings are dropped.

#include <tiffio.h>

#include <cstdint>
#include <string>
#include <vector>

namespace bhr::image::detail {

struct TiffMemoryStream
{
    std::vector<uint8_t> data;
    uint64_t             pos = 0;
    std::string          error;
};

// `mode` "w" writes into `stream.data`, "r" reads it. Null on failure (see stream.error).
[[nodiscard]] TIFF* OpenTiffMemory(TiffMemoryStream& stream, const char* mode);

} // namespace bhr::image::detail
