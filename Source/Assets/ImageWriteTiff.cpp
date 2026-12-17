// Assets/ImageWriteTiff.cpp - RGB TIFF through libtiff into memory: 16-bit unsigned
// (horizontal predictor) or 32-bit IEEE float (floating-point predictor), deflate
// compression, the colour space as an embedded ICC profile (Assets/IccProfile.h).

#include "Assets/IccProfile.h"
#include "Assets/ImageWriteDetail.h"
#include "Assets/TiffMemory.h"

#include <tiffio.h>

#include <fmt/format.h>

#include <cstring>

namespace bhr::image::detail {

std::string EncodeTiff(const EncodedImage& img, const PictureOptions& o, std::vector<uint8_t>& out)
{
    TiffMemoryStream stream;
    TIFF* tif = OpenTiffMemory(stream, "w");
    if (!tif)
        return fmt::format("libtiff: {}", stream.error.empty() ? "cannot open the writer" : stream.error);

    const std::vector<uint8_t> icc = BuildIccProfile(o.color);
    const uint16_t bits = img.isFloat ? 32 : 16;
    TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, static_cast<uint32_t>(img.width));
    TIFFSetField(tif, TIFFTAG_IMAGELENGTH, static_cast<uint32_t>(img.height));
    TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, static_cast<uint16_t>(3));
    TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, bits);
    TIFFSetField(tif, TIFFTAG_SAMPLEFORMAT, static_cast<uint16_t>(img.isFloat ? SAMPLEFORMAT_IEEEFP : SAMPLEFORMAT_UINT));
    TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, static_cast<uint16_t>(PHOTOMETRIC_RGB));
    TIFFSetField(tif, TIFFTAG_PLANARCONFIG, static_cast<uint16_t>(PLANARCONFIG_CONTIG));
    TIFFSetField(tif, TIFFTAG_ORIENTATION, static_cast<uint16_t>(ORIENTATION_TOPLEFT));
    TIFFSetField(tif, TIFFTAG_COMPRESSION, static_cast<uint16_t>(COMPRESSION_ADOBE_DEFLATE));
    TIFFSetField(tif, TIFFTAG_PREDICTOR,
                 static_cast<uint16_t>(img.isFloat ? PREDICTOR_FLOATINGPOINT : PREDICTOR_HORIZONTAL));
    TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, TIFFDefaultStripSize(tif, 0));
    TIFFSetField(tif, TIFFTAG_SOFTWARE, "BlackHoleRenderer");
    if (!icc.empty())
        TIFFSetField(tif, TIFFTAG_ICCPROFILE, static_cast<uint32_t>(icc.size()), icc.data());

    const size_t rowSamples = static_cast<size_t>(img.width) * 3;
    std::vector<uint8_t> row(rowSamples * (bits / 8));
    bool ok = true;
    for (int y = 0; y < img.height && ok; ++y)
    {
        // TIFFWriteScanline may modify the buffer (predictor), so each row gets a copy.
        const size_t at = static_cast<size_t>(y) * rowSamples;
        if (img.isFloat)
            std::memcpy(row.data(), img.f32.data() + at, row.size());
        else
            std::memcpy(row.data(), img.u16.data() + at, row.size());
        ok = TIFFWriteScanline(tif, row.data(), static_cast<uint32_t>(y), 0) == 1;
    }
    ok = ok && TIFFWriteDirectory(tif) == 1;
    TIFFClose(tif);
    if (!ok)
        return fmt::format("libtiff: {}", stream.error.empty() ? "write failed" : stream.error);
    out = std::move(stream.data);
    return {};
}

} // namespace bhr::image::detail
