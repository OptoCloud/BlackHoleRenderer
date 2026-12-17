// TestImageWrite.cpp - the picture exports of Assets/ImageWrite.h, read back with each
// format's own decoder (Assets/ImageReadBack.h): every supported format x colour space
// pair, samples compared with the closed-form encode (PixelEncoder, round half up to the
// code), the colour tags in the file, the PNG chunk layout, refusals with a reason, the
// atomic file write. Lossless paths (PNG, TIFF, JPEG XL lossless, AVIF quality 100) must
// return every code exactly; lossy JPEG XL and AVIF are bounded by the codecs' quantisation
// (bounds stated at the test). Each test image is a few pixels: no test takes long.

#include <gtest/gtest.h>

#include "Assets/IccProfile.h"
#include "Assets/ImageReadBack.h"
#include "Assets/ImageWrite.h"
#include "Utils/FileIO.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <string>

using namespace bhr::image;

namespace {

constexpr int kW = 7, kH = 5;

// Unique values per pixel and channel in [lo, hi], plus one negative and one above `hi`
// (clamped by integer encodes), so a swapped channel, row or column shows.
std::vector<float> TestImage(double hi)
{
    std::vector<float> px(static_cast<size_t>(kW * kH * 4));
    for (int i = 0; i < kW * kH; ++i)
        for (int c = 0; c < 4; ++c)
            px[static_cast<size_t>(i * 4 + c)] = static_cast<float>(hi * ((i * 3 + c) * 37 % 101) / 100.0);
    px[5] = -0.25f;
    px[10] = static_cast<float>(hi * 1.5);
    return px;
}

LinearImageView View(const std::vector<float>& px, int w = kW, int h = kH) { return {w, h, 4, px}; }

double TopFor(ColorSpace c)
{
    switch (Info(c).transfer)
    {
    case Transfer::Srgb:
    case Transfer::Linear: return Info(c).floatOnly ? 8.0 : 1.0;
    case Transfer::Pq: return 8.0;  // 1624 nits at 203 per 1.0
    case Transfer::Hlg: return 4.0; // under the 1000-nit peak
    }
    return 1.0;
}

// What the file must hold: the encoded signal, quantised to `bits` or as float.
std::vector<float> Expected(const std::vector<float>& px, const PictureOptions& o, int bits, bool isFloat)
{
    const PixelEncoder enc(o.color, o.levels);
    const double maxCode = std::ldexp(1.0, bits) - 1.0;
    std::vector<float> out;
    for (size_t p = 0; p < px.size() / 4; ++p)
    {
        const Vec3 e = enc.Encode({px[p * 4], px[p * 4 + 1], px[p * 4 + 2]});
        for (double v : e)
            out.push_back(isFloat ? static_cast<float>(v)
                                  : static_cast<float>(std::floor(std::clamp(v, 0.0, 1.0) * maxCode + 0.5)));
    }
    return out;
}

DecodedPicture RoundTrip(const std::vector<float>& px, const PictureOptions& o, int w = kW, int h = kH)
{
    std::vector<uint8_t> bytes;
    const std::string err = EncodePicture(View(px, w, h), o, bytes);
    EXPECT_EQ(err, "") << Info(o.format).key << " " << Info(o.color).key;
    DecodedPicture d;
    if (err.empty())
        EXPECT_EQ(DecodePicture(bytes, o.format, d), "") << Info(o.format).key << " " << Info(o.color).key;
    return d;
}

void ExpectExact(const DecodedPicture& d, const std::vector<float>& want, const std::string& what)
{
    ASSERT_EQ(d.width, kW) << what;
    ASSERT_EQ(d.height, kH) << what;
    ASSERT_EQ(d.samples.size(), want.size()) << what;
    for (size_t i = 0; i < want.size(); ++i)
        ASSERT_EQ(d.samples[i], want[i]) << what << " sample " << i;
}

// PNG chunk types in file order.
std::vector<std::string> PngChunks(const std::vector<uint8_t>& b)
{
    std::vector<std::string> out;
    for (size_t at = 8; at + 8 <= b.size();)
    {
        const size_t len = (size_t{b[at]} << 24) | (size_t{b[at + 1]} << 16) | (size_t{b[at + 2]} << 8) | b[at + 3];
        out.emplace_back(b.begin() + static_cast<std::ptrdiff_t>(at + 4), b.begin() + static_cast<std::ptrdiff_t>(at + 8));
        at += 12 + len;
    }
    return out;
}

} // namespace

TEST(ImageWrite, LosslessFormatsReturnEveryCode)
{
    for (const PictureFormatInfo& f : AllPictureFormats())
    {
        if (!IsAvailable(f.id))
            continue;
        for (const ColorSpaceInfo& c : AllColorSpaces())
        {
            if (!Unsupported(f.id, c.id).empty())
                continue;
            PictureOptions o;
            o.format = f.id;
            o.color = c.id;
            o.avifQuality = 100;
            const int bits = f.id == PictureFormat::Avif ? o.avifDepth : 16;
            const bool isFloat = c.floatOnly;
            const std::vector<float> px = TestImage(TopFor(c.id));
            const DecodedPicture d = RoundTrip(px, o);
            const std::string what = std::string(f.key) + " " + std::string(c.key);
            EXPECT_EQ(d.bits, isFloat ? 32 : bits) << what;
            EXPECT_EQ(d.isFloat, isFloat) << what;
            ExpectExact(d, Expected(px, o, bits, isFloat), what);
        }
    }
}

TEST(ImageWrite, FloatSamplesKeepLinearValuesUnclamped)
{
    for (PictureFormat f : {PictureFormat::Tiff, PictureFormat::Jxl})
        for (ColorSpace c : {ColorSpace::LinearRec709, ColorSpace::LinearRec2020})
        {
            PictureOptions o;
            o.format = f;
            o.color = c;
            o.floatSamples = true;
            const std::vector<float> px = TestImage(6.0);
            const DecodedPicture d = RoundTrip(px, o);
            EXPECT_TRUE(d.isFloat);
            const std::vector<float> want = Expected(px, o, 16, true);
            ExpectExact(d, want, std::string(Info(f).key) + " float");
            EXPECT_LT(*std::min_element(want.begin(), want.end()), 0.0f); // the negative survives
            EXPECT_GT(*std::max_element(want.begin(), want.end()), 1.0f); // and the HDR values
        }
}

TEST(ImageWrite, PngTagsAndChunkOrder)
{
    struct Case { ColorSpace c; std::array<uint8_t, 4> cicp; bool srgb, icc, hdr; };
    for (const Case& k : {Case{ColorSpace::Srgb, {1, 13, 0, 1}, true, false, false},
                          Case{ColorSpace::DisplayP3, {12, 13, 0, 1}, false, true, false},
                          Case{ColorSpace::LinearRec709, {1, 8, 0, 1}, false, true, false},
                          Case{ColorSpace::LinearRec2020, {9, 8, 0, 1}, false, true, false},
                          Case{ColorSpace::Rec2020Pq, {9, 16, 0, 1}, false, false, true},
                          Case{ColorSpace::Rec2020Hlg, {9, 18, 0, 1}, false, false, true}})
    {
        PictureOptions o;
        o.color = k.c;
        const std::vector<float> px = TestImage(TopFor(k.c));
        std::vector<uint8_t> bytes;
        ASSERT_EQ(EncodePicture(View(px), o, bytes), "");
        DecodedPicture d;
        ASSERT_EQ(DecodePicture(bytes, PictureFormat::Png, d), "");
        const std::string what(Info(k.c).key);
        ASSERT_TRUE(d.cicp.has_value()) << what;
        EXPECT_EQ(*d.cicp, k.cicp) << what;
        EXPECT_EQ(d.tagged, k.c) << what;
        EXPECT_EQ(d.srgbChunk, k.srgb) << what;
        if (k.icc)
            EXPECT_EQ(d.icc, BuildIccProfile(k.c)) << what; // libpng accepted the profile
        else
            EXPECT_TRUE(d.icc.empty()) << what;
        EXPECT_EQ(d.hasMdcv, k.hdr) << what;
        EXPECT_EQ(d.contentLight.has_value(), k.hdr) << what;
        if (k.hdr)
        {
            // MaxCLL: the brightest component in nits (clamped to 10000 for PQ, the peak for HLG).
            const PixelEncoder enc(k.c, o.levels);
            double maxCll = 0.0;
            for (size_t p = 0; p < px.size() / 4; ++p)
            {
                const Vec3 n = enc.Nits({px[p * 4], px[p * 4 + 1], px[p * 4 + 2]});
                maxCll = std::max(maxCll, std::min(std::max({n[0], n[1], n[2]}),
                                                   k.c == ColorSpace::Rec2020Hlg ? o.levels.peakNits : 1e4));
            }
            EXPECT_NEAR((*d.contentLight)[0], maxCll, 1e-4 * maxCll) << what; // cLLI stores 1e-4 nits
        }
        // 16-bit RGB, and the colour chunks before the image data (PNG third edition).
        EXPECT_EQ(bytes[24], 16);
        EXPECT_EQ(bytes[25], 2);
        const std::vector<std::string> chunks = PngChunks(bytes);
        const auto pos = [&](const char* t) { return std::find(chunks.begin(), chunks.end(), t) - chunks.begin(); };
        EXPECT_LT(pos("cICP"), pos("IDAT")) << what;
        EXPECT_EQ(chunks.front(), "IHDR");
        EXPECT_EQ(chunks.back(), "IEND");
    }
}

TEST(ImageWrite, TiffCarriesTheIccProfile)
{
    for (ColorSpace c : {ColorSpace::Srgb, ColorSpace::DisplayP3, ColorSpace::LinearRec2020, ColorSpace::ScRgb})
    {
        PictureOptions o;
        o.format = PictureFormat::Tiff;
        o.color = c;
        const DecodedPicture d = RoundTrip(TestImage(1.0), o);
        EXPECT_EQ(d.icc, BuildIccProfile(c)) << Info(c).key;
    }
}

TEST(ImageWrite, JxlColourEncodingAndIntensity)
{
    for (const ColorSpaceInfo& c : AllColorSpaces())
    {
        PictureOptions o;
        o.format = PictureFormat::Jxl;
        o.color = c.id;
        const DecodedPicture d = RoundTrip(TestImage(TopFor(c.id)), o);
        EXPECT_EQ(d.tagged, c.id == ColorSpace::ScRgb ? ColorSpace::LinearRec709 : c.id) << c.key;
        if (c.id == ColorSpace::Rec2020Pq)
            EXPECT_EQ(d.intensityTarget, 10000.0f);
        if (c.id == ColorSpace::ScRgb)
            EXPECT_EQ(d.intensityTarget, 80.0f);
        if (c.id == ColorSpace::Rec2020Hlg)
            EXPECT_EQ(d.intensityTarget, 1000.0f);
    }
}

TEST(ImageWrite, LossyCodecsStayWithinTheirQuantisation)
{
    // A smooth 64 x 48 gradient (lossy codecs are made for pictures, not for noise).
    constexpr int w = 64, h = 48;
    std::vector<float> px(static_cast<size_t>(w * h * 4));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 4; ++c)
                px[static_cast<size_t>((y * w + x) * 4 + c)] =
                    static_cast<float>(0.5 + 0.45 * std::sin(0.07 * x * (c + 1) + 0.05 * y));
    for (PictureFormat f : {PictureFormat::Jxl, PictureFormat::Avif})
    {
        if (!IsAvailable(f))
            continue;
        PictureOptions o;
        o.format = f;
        o.color = ColorSpace::Rec2020Pq;
        o.jxlDistance = 1.0f; // "visually lossless"
        o.avifQuality = 90;
        const DecodedPicture d = RoundTrip(px, o, w, h);
        const int bits = f == PictureFormat::Avif ? o.avifDepth : 16;
        const std::vector<float> want = Expected(px, o, bits, false);
        ASSERT_EQ(d.samples.size(), want.size());
        // Bound: 2 % of the code range per sample, 0.5 % on average; a wrong tag, matrix or
        // depth is off by far more (a 10-bit vs 12-bit mix-up alone is a factor of 4).
        const double range = std::ldexp(1.0, bits) - 1.0;
        double sum = 0.0, worst = 0.0;
        for (size_t i = 0; i < want.size(); ++i)
        {
            const double e = std::abs(static_cast<double>(d.samples[i]) - want[i]) / range;
            sum += e;
            worst = std::max(worst, e);
        }
        EXPECT_LT(worst, 0.02) << Info(f).key;
        EXPECT_LT(sum / static_cast<double>(want.size()), 0.005) << Info(f).key;
        EXPECT_EQ(d.tagged, ColorSpace::Rec2020Pq) << Info(f).key;
    }
}

TEST(ImageWrite, RefusalsNameTheReason)
{
    const std::vector<float> px = TestImage(1.0);
    std::vector<uint8_t> bytes;
    PictureOptions o;
    o.color = ColorSpace::ScRgb;
    EXPECT_NE(EncodePicture(View(px), o, bytes).find("float"), std::string::npos);
    o.format = PictureFormat::Tiff;
    o.color = ColorSpace::Rec2020Pq;
    EXPECT_NE(EncodePicture(View(px), o, bytes).find("TIFF"), std::string::npos);
    o.color = ColorSpace::Srgb;
    o.floatSamples = true;
    EXPECT_NE(EncodePicture(View(px), o, bytes).find("linear"), std::string::npos);
    o.floatSamples = false;
    EXPECT_NE(EncodePicture(View(px, kW, kH + 1), o, bytes), "");
    if (!IsAvailable(PictureFormat::Avif))
    {
        o.format = PictureFormat::Avif;
        EXPECT_NE(EncodePicture(View(px), o, bytes).find("BHR_EXPORT_AVIF"), std::string::npos);
    }
    EXPECT_TRUE(bytes.empty());
}

TEST(ImageWrite, NonFiniteInputBecomesBlack)
{
    std::vector<float> px = TestImage(1.0);
    px[0] = std::numeric_limits<float>::quiet_NaN();
    px[1] = std::numeric_limits<float>::infinity();
    const DecodedPicture d = RoundTrip(px, PictureOptions{});
    ASSERT_FALSE(d.samples.empty());
    EXPECT_EQ(d.samples[0], 0.0f);
    EXPECT_EQ(d.samples[1], 0.0f);
}

TEST(ImageWrite, FormatNamesAndExtensions)
{
    EXPECT_EQ(PictureFormatFromPath("a/b.PNG"), PictureFormat::Png);
    EXPECT_EQ(PictureFormatFromPath("x.tiff"), PictureFormat::Tiff);
    EXPECT_EQ(PictureFormatFromPath("x.tif"), PictureFormat::Tiff);
    EXPECT_EQ(PictureFormatFromPath("x.jxl"), PictureFormat::Jxl);
    EXPECT_EQ(PictureFormatFromPath("x.avif"), PictureFormat::Avif);
    EXPECT_FALSE(PictureFormatFromPath("x.exr").has_value());
    for (const PictureFormatInfo& f : AllPictureFormats())
    {
        EXPECT_EQ(ParsePictureFormat(f.key), f.id);
        EXPECT_EQ(PictureFormatFromPath(std::string("x") + std::string(f.extension)), f.id);
    }
}

TEST(ImageWrite, FileWriteIsAtomicAndReportsThePath)
{
    namespace fs = std::filesystem;
    const fs::path dir = fs::path(testing::TempDir()) / "bhr_image_write";
    fs::create_directories(dir);
    const std::vector<float> px = TestImage(1.0);
    const PictureOptions o;

    const fs::path ok = dir / "pic.png";
    ASSERT_EQ(WritePicture(ok, View(px), o), "");
    std::vector<uint8_t> bytes;
    ASSERT_EQ(EncodePicture(View(px), o, bytes), "");
    EXPECT_EQ(bhr::ReadBinaryFile(ok), bytes);
    EXPECT_FALSE(fs::exists(dir / "pic.png.tmp"));
    ASSERT_EQ(WritePicture(ok, View(px), o), ""); // replaces an existing file

    const fs::path missing = dir / "no_such_folder" / "pic.png";
    const std::string err = WritePicture(missing, View(px), o);
    EXPECT_NE(err.find("no_such_folder"), std::string::npos) << err;
    EXPECT_FALSE(fs::exists(missing));
    fs::remove_all(dir);
}
