// Assets/ImageReadBack.cpp - see ImageReadBack.h. One decoder per format; libpng's longjmp
// frame owns no C++ object (as in ImageWritePng.cpp).

#include "Assets/ImageReadBack.h"
#include "Assets/TiffMemory.h"

#include <png.h>
#include <jxl/decode.h>
#include <jxl/decode_cxx.h>
#ifdef BHR_EXPORT_AVIF
#include <avif/avif.h>
#endif

#include <fmt/format.h>

#include <cstring>
#include <memory>

namespace bhr::image {

namespace {

// ---- PNG ----

struct PngReadContext
{
    std::span<const uint8_t> bytes;
    size_t                   pos = 0;
    std::string              error;
};

void PngReadData(png_structp png, png_bytep data, size_t length)
{
    auto* ctx = static_cast<PngReadContext*>(png_get_io_ptr(png));
    if (ctx->pos + length > ctx->bytes.size())
        png_error(png, "truncated file");
    std::memcpy(data, ctx->bytes.data() + ctx->pos, length);
    ctx->pos += length;
}

[[noreturn]] void PngReadError(png_structp png, png_const_charp message)
{
    static_cast<PngReadContext*>(png_get_error_ptr(png))->error = message ? message : "unknown error";
    png_longjmp(png, 1);
}

void PngReadWarning(png_structp, png_const_charp) {}

bool ReadPngStream(png_structp png, png_infop info, DecodedPicture& out, std::vector<uint8_t>& row)
{
    if (setjmp(png_jmpbuf(png)))
        return false;
    png_read_info(png, info);
    png_uint_32 w = 0, h = 0;
    int depth = 0, colorType = 0;
    png_get_IHDR(png, info, &w, &h, &depth, &colorType, nullptr, nullptr, nullptr);
    if (colorType != PNG_COLOR_TYPE_RGB)
        png_error(png, "not an RGB PNG");
    out.width = static_cast<int>(w);
    out.height = static_cast<int>(h);
    out.bits = depth;

    png_byte cp = 0, tc = 0, mc = 0, fr = 0;
    if (png_get_cICP(png, info, &cp, &tc, &mc, &fr) != 0)
    {
        out.cicp = std::array<uint8_t, 4>{cp, tc, mc, fr};
        out.tagged = ColorSpaceFromCicp(cp, tc);
    }
    out.srgbChunk = png_get_valid(png, info, PNG_INFO_sRGB) != 0;
    png_charp name = nullptr;
    int compression = 0;
    png_bytep profile = nullptr;
    png_uint_32 profileLen = 0;
    if (png_get_iCCP(png, info, &name, &compression, &profile, &profileLen) != 0)
        out.icc.assign(profile, profile + profileLen);
    out.hasMdcv = png_get_valid(png, info, PNG_INFO_mDCV) != 0;
    double cll = 0.0, fall = 0.0;
    if (png_get_cLLI(png, info, &cll, &fall) != 0)
        out.contentLight = std::array<double, 2>{cll, fall};

    const size_t bytesPerSample = depth == 16 ? 2 : 1;
    const size_t rowSamples = static_cast<size_t>(w) * 3;
    row.resize(rowSamples * bytesPerSample);
    out.samples.resize(rowSamples * h);
    for (png_uint_32 y = 0; y < h; ++y)
    {
        png_read_row(png, row.data(), nullptr);
        for (size_t i = 0; i < rowSamples; ++i)
        {
            const uint32_t v = bytesPerSample == 2 ? (static_cast<uint32_t>(row[i * 2]) << 8) | row[i * 2 + 1] : row[i];
            out.samples[y * rowSamples + i] = static_cast<float>(v);
        }
    }
    png_read_end(png, nullptr);
    return true;
}

std::string DecodePng(std::span<const uint8_t> bytes, DecodedPicture& out)
{
    PngReadContext ctx;
    ctx.bytes = bytes;
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, &ctx, PngReadError, PngReadWarning);
    if (!png)
        return "libpng: cannot create the reader";
    png_infop info = png_create_info_struct(png);
    png_set_read_fn(png, &ctx, PngReadData);
    std::vector<uint8_t> row;
    const bool ok = info && ReadPngStream(png, info, out, row);
    png_destroy_read_struct(&png, info ? &info : nullptr, nullptr);
    return ok ? std::string{} : fmt::format("libpng: {}", ctx.error);
}

// ---- TIFF ----

std::string DecodeTiff(std::span<const uint8_t> bytes, DecodedPicture& out)
{
    detail::TiffMemoryStream stream;
    stream.data.assign(bytes.begin(), bytes.end());
    TIFF* tif = detail::OpenTiffMemory(stream, "r");
    if (!tif)
        return fmt::format("libtiff: {}", stream.error);
    uint32_t w = 0, h = 0;
    uint16_t bits = 0, spp = 0, format = SAMPLEFORMAT_UINT, planar = PLANARCONFIG_CONTIG;
    TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &w);
    TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &h);
    TIFFGetFieldDefaulted(tif, TIFFTAG_BITSPERSAMPLE, &bits);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLESPERPIXEL, &spp);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLEFORMAT, &format);
    TIFFGetFieldDefaulted(tif, TIFFTAG_PLANARCONFIG, &planar);
    uint32_t iccLen = 0;
    void* icc = nullptr;
    if (TIFFGetField(tif, TIFFTAG_ICCPROFILE, &iccLen, &icc) == 1 && icc)
        out.icc.assign(static_cast<const uint8_t*>(icc), static_cast<const uint8_t*>(icc) + iccLen);

    std::string err;
    const bool isFloat = format == SAMPLEFORMAT_IEEEFP && bits == 32;
    if (spp != 3 || planar != PLANARCONFIG_CONTIG || !(isFloat || (format == SAMPLEFORMAT_UINT && bits == 16)))
        err = "libtiff: not a contiguous 3-channel 16-bit or float TIFF";
    out.width = static_cast<int>(w);
    out.height = static_cast<int>(h);
    out.bits = bits;
    out.isFloat = isFloat;
    const size_t rowSamples = static_cast<size_t>(w) * 3;
    std::vector<uint8_t> row(static_cast<size_t>(TIFFScanlineSize64(tif)));
    if (err.empty())
        out.samples.resize(rowSamples * h);
    for (uint32_t y = 0; y < h && err.empty(); ++y)
    {
        if (TIFFReadScanline(tif, row.data(), y, 0) != 1)
        {
            err = fmt::format("libtiff: {}", stream.error.empty() ? "read failed" : stream.error);
            break;
        }
        for (size_t i = 0; i < rowSamples; ++i)
        {
            if (isFloat)
                std::memcpy(&out.samples[y * rowSamples + i], row.data() + i * 4, 4);
            else
            {
                uint16_t v = 0;
                std::memcpy(&v, row.data() + i * 2, 2);
                out.samples[y * rowSamples + i] = static_cast<float>(v);
            }
        }
    }
    TIFFClose(tif);
    return err;
}

// ---- JPEG XL ----

std::optional<ColorSpace> FromJxl(const JxlColorEncoding& e)
{
    if (e.color_space != JXL_COLOR_SPACE_RGB || e.white_point != JXL_WHITE_POINT_D65)
        return std::nullopt;
    uint8_t cp = 0, tc = 0;
    switch (e.primaries)
    {
    case JXL_PRIMARIES_SRGB: cp = 1; break;
    case JXL_PRIMARIES_P3: cp = 12; break;
    case JXL_PRIMARIES_2100: cp = 9; break;
    default: return std::nullopt;
    }
    switch (e.transfer_function)
    {
    case JXL_TRANSFER_FUNCTION_SRGB: tc = 13; break;
    case JXL_TRANSFER_FUNCTION_LINEAR: tc = 8; break;
    case JXL_TRANSFER_FUNCTION_PQ: tc = 16; break;
    case JXL_TRANSFER_FUNCTION_HLG: tc = 18; break;
    default: return std::nullopt;
    }
    return ColorSpaceFromCicp(cp, tc);
}

std::string DecodeJxl(std::span<const uint8_t> bytes, DecodedPicture& out)
{
    JxlDecoderPtr dec = JxlDecoderMake(nullptr);
    if (!dec)
        return "libjxl: cannot create the decoder";
    if (JxlDecoderSubscribeEvents(dec.get(), JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING | JXL_DEC_FULL_IMAGE) !=
        JXL_DEC_SUCCESS)
        return "libjxl: cannot subscribe to events";
    JxlDecoderSetInput(dec.get(), bytes.data(), bytes.size());
    JxlDecoderCloseInput(dec.get());
    JxlBasicInfo info{};
    JxlPixelFormat pf = {3, JXL_TYPE_UINT16, JXL_NATIVE_ENDIAN, 0};
    std::vector<uint16_t> u16;
    for (;;)
    {
        const JxlDecoderStatus s = JxlDecoderProcessInput(dec.get());
        if (s == JXL_DEC_ERROR || s == JXL_DEC_NEED_MORE_INPUT)
            return "libjxl: decoding failed";
        if (s == JXL_DEC_SUCCESS)
            break;
        if (s == JXL_DEC_BASIC_INFO)
        {
            JxlDecoderGetBasicInfo(dec.get(), &info);
            out.width = static_cast<int>(info.xsize);
            out.height = static_cast<int>(info.ysize);
            out.bits = static_cast<int>(info.bits_per_sample);
            out.isFloat = info.exponent_bits_per_sample > 0;
            out.intensityTarget = info.intensity_target;
            pf.data_type = out.isFloat ? JXL_TYPE_FLOAT : JXL_TYPE_UINT16;
        }
        else if (s == JXL_DEC_COLOR_ENCODING)
        {
            JxlColorEncoding ce{};
            if (JxlDecoderGetColorAsEncodedProfile(dec.get(), JXL_COLOR_PROFILE_TARGET_ORIGINAL, &ce) == JXL_DEC_SUCCESS)
                out.tagged = FromJxl(ce);
        }
        else if (s == JXL_DEC_NEED_IMAGE_OUT_BUFFER)
        {
            const size_t count = static_cast<size_t>(info.xsize) * info.ysize * 3;
            void* buffer = nullptr;
            if (out.isFloat)
            {
                out.samples.resize(count);
                buffer = out.samples.data();
            }
            else
            {
                u16.resize(count);
                buffer = u16.data();
            }
            const size_t size = count * (out.isFloat ? sizeof(float) : sizeof(uint16_t));
            if (JxlDecoderSetImageOutBuffer(dec.get(), &pf, buffer, size) != JXL_DEC_SUCCESS)
                return "libjxl: output buffer rejected";
        }
    }
    if (!out.isFloat)
        out.samples.assign(u16.begin(), u16.end());
    return {};
}

// ---- AVIF ----

#ifdef BHR_EXPORT_AVIF
struct AvifDecoderDeleter { void operator()(avifDecoder* p) const { avifDecoderDestroy(p); } };
struct AvifImageDeleter { void operator()(avifImage* p) const { avifImageDestroy(p); } };
struct RgbPixels
{
    avifRGBImage rgb{};
    ~RgbPixels() { avifRGBImageFreePixels(&rgb); }
};

std::string DecodeAvif(std::span<const uint8_t> bytes, DecodedPicture& out)
{
    std::unique_ptr<avifDecoder, AvifDecoderDeleter> dec(avifDecoderCreate());
    std::unique_ptr<avifImage, AvifImageDeleter> img(avifImageCreateEmpty());
    if (!dec || !img)
        return "libavif: cannot create the decoder";
    if (const avifResult r = avifDecoderReadMemory(dec.get(), img.get(), bytes.data(), bytes.size()); r != AVIF_RESULT_OK)
        return fmt::format("libavif: {}", avifResultToString(r));
    out.width = static_cast<int>(img->width);
    out.height = static_cast<int>(img->height);
    out.bits = static_cast<int>(img->depth);
    const auto cp = static_cast<uint8_t>(img->colorPrimaries);
    const auto tc = static_cast<uint8_t>(img->transferCharacteristics);
    out.cicp = std::array<uint8_t, 4>{cp, tc, static_cast<uint8_t>(img->matrixCoefficients),
                                      static_cast<uint8_t>(img->yuvRange == AVIF_RANGE_FULL ? 1 : 0)};
    out.tagged = ColorSpaceFromCicp(cp, tc);
    if (img->clli.maxCLL != 0 || img->clli.maxPALL != 0)
        out.contentLight = std::array<double, 2>{static_cast<double>(img->clli.maxCLL),
                                                 static_cast<double>(img->clli.maxPALL)};
    RgbPixels px;
    avifRGBImageSetDefaults(&px.rgb, img.get());
    px.rgb.format = AVIF_RGB_FORMAT_RGB;
    px.rgb.depth = img->depth;
    if (avifRGBImageAllocatePixels(&px.rgb) != AVIF_RESULT_OK)
        return "libavif: out of memory";
    if (const avifResult r = avifImageYUVToRGB(img.get(), &px.rgb); r != AVIF_RESULT_OK)
        return fmt::format("libavif: {}", avifResultToString(r));
    const size_t rowSamples = static_cast<size_t>(out.width) * 3;
    out.samples.resize(rowSamples * static_cast<size_t>(out.height));
    for (int y = 0; y < out.height; ++y)
        for (size_t i = 0; i < rowSamples; ++i)
        {
            uint16_t v = 0;
            std::memcpy(&v, px.rgb.pixels + static_cast<size_t>(y) * px.rgb.rowBytes + i * 2, 2);
            out.samples[static_cast<size_t>(y) * rowSamples + i] = static_cast<float>(v);
        }
    return {};
}
#endif

} // namespace

std::string DecodePicture(std::span<const uint8_t> bytes, PictureFormat format, DecodedPicture& out)
{
    out = DecodedPicture{};
    switch (format)
    {
    case PictureFormat::Png: return DecodePng(bytes, out);
    case PictureFormat::Tiff: return DecodeTiff(bytes, out);
    case PictureFormat::Jxl: return DecodeJxl(bytes, out);
    case PictureFormat::Avif:
#ifdef BHR_EXPORT_AVIF
        return DecodeAvif(bytes, out);
#else
        break;
#endif
    }
    return "this build cannot decode the format";
}

} // namespace bhr::image
