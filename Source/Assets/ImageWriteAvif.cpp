// Assets/ImageWriteAvif.cpp - AVIF through libavif (AV1 by aom), compiled only with
// BHR_EXPORT_AVIF. 10- or 12-bit full-range 4:4:4; the colour space as nclx (H.273 colour
// primaries and transfer), clli for PQ / HLG. Quality 100 is lossless: identity matrix (RGB
// coded directly); below 100 a YCbCr matrix (BT.709, BT.2020 NCL for Rec.2020).

#include "Assets/ImageWriteDetail.h"

#include <avif/avif.h>

#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <thread>

namespace bhr::image::detail {

namespace {

struct AvifImageDeleter { void operator()(avifImage* p) const { avifImageDestroy(p); } };
struct AvifEncoderDeleter { void operator()(avifEncoder* p) const { avifEncoderDestroy(p); } };

// RAII owners of the pixel buffer and the encoded output.
struct RgbPixels
{
    avifRGBImage rgb{};
    ~RgbPixels() { avifRGBImageFreePixels(&rgb); }
};
struct OutputData
{
    avifRWData data = AVIF_DATA_EMPTY;
    ~OutputData() { avifRWDataFree(&data); }
};

} // namespace

std::string EncodeAvif(const EncodedImage& img, const PictureOptions& o, std::vector<uint8_t>& out)
{
    const ColorSpaceInfo& ci = Info(o.color);
    const bool lossless = o.avifQuality >= AVIF_QUALITY_LOSSLESS;
    std::unique_ptr<avifImage, AvifImageDeleter> image(avifImageCreate(
        static_cast<uint32_t>(img.width), static_cast<uint32_t>(img.height), static_cast<uint32_t>(img.bits),
        AVIF_PIXEL_FORMAT_YUV444));
    if (!image)
        return "libavif: cannot create the image";
    image->colorPrimaries = static_cast<avifColorPrimaries>(ci.cicpPrimaries);
    image->transferCharacteristics = static_cast<avifTransferCharacteristics>(ci.cicpTransfer);
    image->matrixCoefficients = lossless                             ? AVIF_MATRIX_COEFFICIENTS_IDENTITY
                                : ci.primaries == Primaries::Rec2020 ? AVIF_MATRIX_COEFFICIENTS_BT2020_NCL
                                                                     : AVIF_MATRIX_COEFFICIENTS_BT709;
    image->yuvRange = AVIF_RANGE_FULL;
    if (ci.transfer == Transfer::Pq || ci.transfer == Transfer::Hlg)
    {
        image->clli.maxCLL = static_cast<uint16_t>(std::clamp(std::ceil(img.maxCllNits), 0.0, 65535.0));
        image->clli.maxPALL = static_cast<uint16_t>(std::clamp(std::ceil(img.maxFallNits), 0.0, 65535.0));
    }

    RgbPixels px;
    avifRGBImageSetDefaults(&px.rgb, image.get());
    px.rgb.format = AVIF_RGB_FORMAT_RGB;
    px.rgb.depth = static_cast<uint32_t>(img.bits);
    if (avifRGBImageAllocatePixels(&px.rgb) != AVIF_RESULT_OK)
        return "libavif: out of memory";
    const size_t rowSamples = static_cast<size_t>(img.width) * 3;
    for (int y = 0; y < img.height; ++y)
        std::memcpy(px.rgb.pixels + static_cast<size_t>(y) * px.rgb.rowBytes,
                    img.u16.data() + static_cast<size_t>(y) * rowSamples, rowSamples * sizeof(uint16_t));
    if (const avifResult r = avifImageRGBToYUV(image.get(), &px.rgb); r != AVIF_RESULT_OK)
        return fmt::format("libavif: {}", avifResultToString(r));

    std::unique_ptr<avifEncoder, AvifEncoderDeleter> encoder(avifEncoderCreate());
    if (!encoder)
        return "libavif: cannot create the encoder (no AV1 encoder compiled in?)";
    encoder->quality = std::clamp(o.avifQuality, 0, AVIF_QUALITY_LOSSLESS);
    encoder->qualityAlpha = encoder->quality;
    encoder->speed = std::clamp(o.avifSpeed, AVIF_SPEED_SLOWEST, AVIF_SPEED_FASTEST);
    encoder->maxThreads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));

    OutputData encoded;
    if (const avifResult r = avifEncoderWrite(encoder.get(), image.get(), &encoded.data); r != AVIF_RESULT_OK)
        return fmt::format("libavif: {}", avifResultToString(r));
    out.assign(encoded.data.data, encoded.data.data + encoded.data.size);
    return {};
}

} // namespace bhr::image::detail
