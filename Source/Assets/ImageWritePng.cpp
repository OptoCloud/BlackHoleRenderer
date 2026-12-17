// Assets/ImageWritePng.cpp - 16-bit RGB PNG through libpng with the PNG third edition
// colour chunks: cICP always (readers that know it use it first), then for older readers
// the sRGB chunk (sRGB) or an iCCP profile (Display P3, the linear spaces); PQ and HLG add
// mDCV (mastering display: Rec.2020 primaries, D65, the peak) and cLLI (content light level).
//
// libpng reports errors with longjmp: the setjmp frame below holds no object whose
// destructor a jump could skip (everything is created before it).

#include "Assets/IccProfile.h"
#include "Assets/ImageWriteDetail.h"

#include <png.h>

#include <fmt/format.h>

namespace bhr::image::detail {

namespace {

struct PngContext
{
    std::vector<uint8_t>* out = nullptr;
    std::string           error;
};

void PngWriteData(png_structp png, png_bytep data, size_t length)
{
    auto* ctx = static_cast<PngContext*>(png_get_io_ptr(png));
    ctx->out->insert(ctx->out->end(), data, data + length);
}

void PngFlush(png_structp) {}

[[noreturn]] void PngError(png_structp png, png_const_charp message)
{
    auto* ctx = static_cast<PngContext*>(png_get_error_ptr(png));
    ctx->error = message ? message : "unknown error";
    png_longjmp(png, 1);
}

void PngWarning(png_structp, png_const_charp) {}

// Everything libpng touches lives in the caller; this frame only calls C.
bool WritePngStream(png_structp png, png_infop info, const EncodedImage& img, const PictureOptions& o,
                    const std::vector<uint8_t>& icc, std::vector<uint8_t>& row)
{
    if (setjmp(png_jmpbuf(png)))
        return false;

    const ColorSpaceInfo& ci = Info(o.color);
    png_set_IHDR(png, info, static_cast<png_uint_32>(img.width), static_cast<png_uint_32>(img.height), 16,
                 PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_set_compression_level(png, 6);
    png_set_cICP(png, info, ci.cicpPrimaries, ci.cicpTransfer, 0, 1);
    if (o.color == ColorSpace::Srgb)
        png_set_sRGB(png, info, PNG_sRGB_INTENT_PERCEPTUAL);
    else if (!icc.empty())
        png_set_iCCP(png, info, "BlackHoleRenderer", PNG_COMPRESSION_TYPE_BASE, icc.data(),
                     static_cast<png_uint_32>(icc.size()));
    if (ci.transfer == Transfer::Pq || ci.transfer == Transfer::Hlg)
    {
        const PrimariesXy& p = PrimariesOf(Primaries::Rec2020);
        png_set_mDCV(png, info, p.white.x, p.white.y, p.r.x, p.r.y, p.g.x, p.g.y, p.b.x, p.b.y, o.levels.peakNits,
                     0.0001);
        png_set_cLLI(png, info, img.maxCllNits, img.maxFallNits);
    }
    png_text software{};
    software.compression = PNG_TEXT_COMPRESSION_NONE;
    software.key = const_cast<png_charp>("Software");
    software.text = const_cast<png_charp>("BlackHoleRenderer");
    png_set_text(png, info, &software, 1);
    png_write_info(png, info);

    const size_t rowSamples = static_cast<size_t>(img.width) * 3;
    for (int y = 0; y < img.height; ++y)
    {
        const uint16_t* src = img.u16.data() + static_cast<size_t>(y) * rowSamples;
        for (size_t i = 0; i < rowSamples; ++i) // PNG samples are big-endian
        {
            row[i * 2] = static_cast<uint8_t>(src[i] >> 8);
            row[i * 2 + 1] = static_cast<uint8_t>(src[i] & 0xFFu);
        }
        png_write_row(png, row.data());
    }
    png_write_end(png, info);
    return true;
}

} // namespace

std::string EncodePng(const EncodedImage& img, const PictureOptions& o, std::vector<uint8_t>& out)
{
    PngContext ctx;
    ctx.out = &out;
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, &ctx, PngError, PngWarning);
    if (!png)
        return "libpng: cannot create the writer";
    png_infop info = png_create_info_struct(png);
    if (!info)
    {
        png_destroy_write_struct(&png, nullptr);
        return "libpng: cannot create the info block";
    }
    png_set_write_fn(png, &ctx, PngWriteData, PngFlush);

    const std::vector<uint8_t> icc = o.color == ColorSpace::Srgb ? std::vector<uint8_t>{} : BuildIccProfile(o.color);
    std::vector<uint8_t> row(static_cast<size_t>(img.width) * 6);
    const bool ok = WritePngStream(png, info, img, o, icc, row);
    png_destroy_write_struct(&png, &info);
    if (!ok)
    {
        out.clear();
        return fmt::format("libpng: {}", ctx.error);
    }
    return {};
}

} // namespace bhr::image::detail
