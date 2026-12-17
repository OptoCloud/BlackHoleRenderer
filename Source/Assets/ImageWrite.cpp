// Assets/ImageWrite.cpp - format table, colour conversion and quantisation, atomic file
// write. The per-format encoders are ImageWritePng/Tiff/Jxl/Avif.cpp.

#include "Assets/ImageWrite.h"
#include "Assets/ImageWriteDetail.h"

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <fstream>
#include <system_error>

namespace bhr::image {

namespace {

constexpr std::array<PictureFormatInfo, 4> kFormats = {{
    {PictureFormat::Png, "png", "PNG (16-bit)", ".png"},
    {PictureFormat::Tiff, "tiff", "TIFF (16-bit / float)", ".tif"},
    {PictureFormat::Jxl, "jxl", "JPEG XL", ".jxl"},
    {PictureFormat::Avif, "avif", "AVIF (10/12-bit)", ".avif"},
}};

std::string Lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool IsLinear(ColorSpace c) { return Info(c).transfer == Transfer::Linear; }

} // namespace

std::span<const PictureFormatInfo> AllPictureFormats() { return kFormats; }

const PictureFormatInfo& Info(PictureFormat f)
{
    for (const PictureFormatInfo& i : kFormats)
        if (i.id == f)
            return i;
    return kFormats[0];
}

std::optional<PictureFormat> ParsePictureFormat(std::string_view key)
{
    for (const PictureFormatInfo& i : kFormats)
        if (i.key == key)
            return i.id;
    if (key == "tif")
        return PictureFormat::Tiff;
    return std::nullopt;
}

std::optional<PictureFormat> PictureFormatFromPath(const std::filesystem::path& path)
{
    const std::string ext = Lower(path.extension().string());
    if (ext == ".tiff")
        return PictureFormat::Tiff;
    for (const PictureFormatInfo& i : kFormats)
        if (i.extension == ext)
            return i.id;
    return std::nullopt;
}

std::string PicturePathBeside(const std::string& exrPath, PictureFormat f)
{
    std::filesystem::path p(exrPath);
    if (Lower(p.extension().string()) == ".exr")
        p.replace_extension(Info(f).extension);
    else
        p += std::string(Info(f).extension);
    return p.string();
}

bool IsAvailable([[maybe_unused]] PictureFormat f)
{
#ifdef BHR_EXPORT_AVIF
    return true;
#else
    return f != PictureFormat::Avif;
#endif
}

std::string_view Unsupported(PictureFormat f, ColorSpace c)
{
    if (!IsAvailable(f))
        return "this build has no AVIF writer (configure with -DBHR_EXPORT_AVIF=ON)";
    const ColorSpaceInfo& ci = Info(c);
    switch (f)
    {
    case PictureFormat::Png:
        if (ci.floatOnly)
            return "PNG has no float samples; scRGB needs TIFF or JPEG XL";
        break;
    case PictureFormat::Tiff:
        if (ci.transfer == Transfer::Pq || ci.transfer == Transfer::Hlg)
            return "TIFF has no tag for PQ or HLG; use PNG, JPEG XL or AVIF";
        break;
    case PictureFormat::Avif:
        if (ci.floatOnly)
            return "AVIF has no float samples; scRGB needs TIFF or JPEG XL";
        break;
    case PictureFormat::Jxl: break;
    }
    return {};
}

std::vector<float> HalfToFloat(std::span<const geo::Half4> pixels)
{
    std::vector<float> out(pixels.size() * 4);
    for (size_t i = 0; i < pixels.size(); ++i)
    {
        out[i * 4 + 0] = geo::HalfBitsToFloat(pixels[i].x);
        out[i * 4 + 1] = geo::HalfBitsToFloat(pixels[i].y);
        out[i * 4 + 2] = geo::HalfBitsToFloat(pixels[i].z);
        out[i * 4 + 3] = geo::HalfBitsToFloat(pixels[i].w);
    }
    return out;
}

namespace detail {

EncodedImage Encode(const LinearImageView& image, const PictureOptions& options, int bits, bool asFloat)
{
    EncodedImage img;
    img.width = image.width;
    img.height = image.height;
    img.bits = bits;
    img.isFloat = asFloat;
    const size_t count = static_cast<size_t>(image.width) * static_cast<size_t>(image.height);
    if (asFloat)
        img.f32.resize(count * 3);
    else
        img.u16.resize(count * 3);

    const PixelEncoder enc(options.color, options.levels);
    const ColorSpaceInfo& ci = Info(options.color);
    const double maxCode = std::ldexp(1.0, bits) - 1.0;
    const double nitsCap = ci.transfer == Transfer::Hlg ? options.levels.peakNits : 10000.0;
    double fallSum = 0.0;
    for (size_t p = 0; p < count; ++p)
    {
        const float* px = image.pixels.data() + p * static_cast<size_t>(image.channels);
        Vec3 in = {px[0], px[1], px[2]};
        for (double& v : in)
            if (!std::isfinite(v))
                v = 0.0;
        const Vec3 e = enc.Encode(in);
        for (int c = 0; c < 3; ++c)
        {
            const size_t at = p * 3 + static_cast<size_t>(c);
            if (asFloat)
                img.f32[at] = static_cast<float>(e[c]);
            else
                img.u16[at] = static_cast<uint16_t>(std::floor(std::clamp(e[c], 0.0, 1.0) * maxCode + 0.5));
        }
        if (ci.hdr)
        {
            const Vec3 n = enc.Nits(in);
            const double m = std::clamp(std::max({n[0], n[1], n[2]}), 0.0, nitsCap);
            img.maxCllNits = std::max(img.maxCllNits, m);
            fallSum += m;
        }
    }
    if (count > 0)
        img.maxFallNits = fallSum / static_cast<double>(count);
    return img;
}

} // namespace detail

std::string EncodePicture(const LinearImageView& image, const PictureOptions& options, std::vector<uint8_t>& out)
{
    out.clear();
    if (image.width <= 0 || image.height <= 0 || (image.channels != 3 && image.channels != 4) ||
        image.pixels.size() < static_cast<size_t>(image.width) * static_cast<size_t>(image.height) *
                                  static_cast<size_t>(image.channels))
        return "the picture is empty or smaller than its size says";
    if (const std::string_view why = Unsupported(options.format, options.color); !why.empty())
        return std::string(why);
    if (!(options.levels.paperWhiteNits > 0.0) || !(options.levels.peakNits > 0.0))
        return "paper white and peak must be positive";

    const ColorSpaceInfo& ci = Info(options.color);
    const bool wantsFloat = options.floatSamples || ci.floatOnly;
    if (wantsFloat && !IsLinear(options.color))
        return fmt::format("float samples carry only the linear spaces, not {}", ci.label);
    if (wantsFloat && (options.format == PictureFormat::Png || options.format == PictureFormat::Avif))
        return fmt::format("{} has no float samples", Info(options.format).label);

    switch (options.format)
    {
    case PictureFormat::Png:
        return detail::EncodePng(detail::Encode(image, options, 16, false), options, out);
    case PictureFormat::Tiff:
        return detail::EncodeTiff(detail::Encode(image, options, 16, wantsFloat), options, out);
    case PictureFormat::Jxl:
        return detail::EncodeJxl(detail::Encode(image, options, 16, wantsFloat), options, out);
    case PictureFormat::Avif:
#ifdef BHR_EXPORT_AVIF
        if (options.avifDepth != 10 && options.avifDepth != 12)
            return "AVIF depth must be 10 or 12";
        return detail::EncodeAvif(detail::Encode(image, options, options.avifDepth, false), options, out);
#else
        break; // Unsupported() refused it above
#endif
    }
    return "unknown picture format";
}

std::string WriteFileAtomic(const std::filesystem::path& path, std::span<const uint8_t> bytes)
{
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f)
            return fmt::format("cannot create {}", tmp.string());
        f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        f.close();
        if (!f)
        {
            std::error_code ignored;
            std::filesystem::remove(tmp, ignored);
            return fmt::format("cannot write {} (disk full?)", tmp.string());
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec)
    {
        std::error_code ignored;
        std::filesystem::remove(tmp, ignored);
        return fmt::format("cannot rename {} to {}: {}", tmp.string(), path.string(), ec.message());
    }
    return {};
}

std::string WritePicture(const std::filesystem::path& path, const LinearImageView& image, const PictureOptions& options)
{
    std::vector<uint8_t> bytes;
    if (std::string err = EncodePicture(image, options, bytes); !err.empty())
        return fmt::format("{}: {}", path.string(), err);
    return WriteFileAtomic(path, bytes);
}

} // namespace bhr::image
