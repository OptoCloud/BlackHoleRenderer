// TestExportSettings.cpp - the display picture's export settings (App/State/ExportSettings.h):
// clamping and the fallbacks of an impossible combination, the "export" rows of the settings
// file (unknown names, out-of-range and non-finite values), the options a picture is written
// with (an HDR output takes over the screenshot), the headroom, the file name beside the EXR,
// the preview's CPU display transform against the closed form, and a picture written with
// those options read back with the format's own decoder.

#include "App/State/ExportSettings.h"
#include "App/UserSettings.h"
#include "Assets/ImageReadBack.h"
#include "Utils/FileIO.h"

#include <fmt/format.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <vector>

using namespace bhr;
using bhr::image::ColorSpace;
using bhr::image::PictureFormat;
using json = nlohmann::json;

namespace {

// Load `j` into fresh settings the way the app does: gather, read the rows, scatter.
PictureExportSettings LoadFrom(const json& j, PictureExportSettings s = {})
{
    PictureExportKeys keys;
    GatherPictureExport(s, keys);
    std::vector<settings::Row> rows;
    AppendPictureExportRows(rows, s, keys);
    (void)settings::Read(j, rows);
    ScatterPictureExport(keys, s);
    return s;
}

} // namespace

TEST(ExportSettings, DefaultsArePng16SrgbAtBt2408Levels)
{
    const PictureExportSettings s;
    EXPECT_EQ(s.format, PictureFormat::Png);
    EXPECT_EQ(s.color, ColorSpace::Srgb);
    EXPECT_FLOAT_EQ(s.paperWhiteNits, 203.0f);
    EXPECT_FLOAT_EQ(s.peakNits, 1000.0f);
    EXPECT_TRUE(s.hdrFollowsDisplay);
    const PictureExportSettings t = Sanitized(s);
    EXPECT_EQ(t.format, s.format);
    EXPECT_EQ(t.color, s.color);
}

TEST(ExportSettings, SanitizedClampsNitsAndKeepsPeakAbovePaperWhite)
{
    PictureExportSettings s;
    s.paperWhiteNits = 1.0f;
    s.peakNits = 1e9f;
    PictureExportSettings t = Sanitized(s);
    EXPECT_FLOAT_EQ(t.paperWhiteNits, static_cast<float>(kExportPaperWhite.lo));
    EXPECT_FLOAT_EQ(t.peakNits, static_cast<float>(kExportPeak.hi));

    s.paperWhiteNits = 800.0f;
    s.peakNits = 100.0f;   // below paper white
    t = Sanitized(s);
    EXPECT_FLOAT_EQ(t.paperWhiteNits, 800.0f);
    EXPECT_FLOAT_EQ(t.peakNits, 800.0f);

    s.paperWhiteNits = std::numeric_limits<float>::quiet_NaN();
    s.peakNits = std::numeric_limits<float>::infinity();
    t = Sanitized(s);
    EXPECT_FLOAT_EQ(t.paperWhiteNits, 203.0f);
    EXPECT_FLOAT_EQ(t.peakNits, 1000.0f);
}

TEST(ExportSettings, ImpossibleCombinationsFallBack)
{
    PictureExportSettings s;
    s.format = PictureFormat::Tiff;
    s.color = ColorSpace::Rec2020Pq;   // TIFF has no PQ tag
    EXPECT_EQ(Sanitized(s).color, ColorSpace::Srgb);
    EXPECT_EQ(Sanitized(s).format, PictureFormat::Tiff);

    s.format = PictureFormat::Png;
    s.color = ColorSpace::ScRgb;       // float only
    EXPECT_EQ(Sanitized(s).color, ColorSpace::Srgb);

    s.format = PictureFormat::Avif;
    s.color = ColorSpace::Rec2020Hlg;
    const PictureExportSettings t = Sanitized(s);
    if (image::IsAvailable(PictureFormat::Avif))
    {
        EXPECT_EQ(t.format, PictureFormat::Avif);
        EXPECT_EQ(t.color, ColorSpace::Rec2020Hlg);
    }
    else
    {
        EXPECT_EQ(t.format, PictureFormat::Png);   // PNG carries HLG through cICP
        EXPECT_EQ(t.color, ColorSpace::Rec2020Hlg);
    }
}

TEST(ExportSettings, SettingsRowsRoundTripByName)
{
    PictureExportSettings a;
    a.format = PictureFormat::Jxl;
    a.color = ColorSpace::DisplayP3;
    a.paperWhiteNits = 250.0f;
    a.peakNits = 4000.0f;
    a.hdrFollowsDisplay = false;
    PictureExportKeys keys;
    GatherPictureExport(a, keys);
    std::vector<settings::Row> rows;
    AppendPictureExportRows(rows, a, keys);
    json j;
    settings::Write(j, rows);
    EXPECT_EQ(j["export"]["format"], "jxl");
    EXPECT_EQ(j["export"]["colorSpace"], "display-p3");

    const PictureExportSettings b = LoadFrom(j);
    EXPECT_EQ(b.format, a.format);
    EXPECT_EQ(b.color, a.color);
    EXPECT_FLOAT_EQ(b.paperWhiteNits, 250.0f);
    EXPECT_FLOAT_EQ(b.peakNits, 4000.0f);
    EXPECT_FALSE(b.hdrFollowsDisplay);
}

TEST(ExportSettings, SettingsLoadClampsAndIgnoresUnknownNames)
{
    const json j = json::parse(R"({"export": {"format": "bmp", "colorSpace": "rec2020-pq",
                                               "paperWhite": 5, "peakNits": 99999, "hdrFollowsDisplay": "yes"}})");
    PictureExportSettings start;
    start.format = PictureFormat::Tiff;
    const PictureExportSettings s = LoadFrom(j, start);
    EXPECT_EQ(s.format, PictureFormat::Tiff);        // "bmp" is unknown: the current format stays
    EXPECT_EQ(s.color, ColorSpace::Srgb);            // PQ cannot be tagged in TIFF
    EXPECT_FLOAT_EQ(s.paperWhiteNits, static_cast<float>(kExportPaperWhite.lo));
    EXPECT_FLOAT_EQ(s.peakNits, static_cast<float>(kExportPeak.hi));
    EXPECT_TRUE(s.hdrFollowsDisplay);                // wrongly typed: the default stays
}

TEST(ExportSettings, HdrOutputTakesOverTheScreenshot)
{
    PictureExportSettings s;   // PNG sRGB
    image::PictureOptions o = PictureOptionsFor(s);
    EXPECT_EQ(o.format, PictureFormat::Png);
    EXPECT_EQ(o.color, ColorSpace::Srgb);
    EXPECT_FLOAT_EQ(PictureHeadroom(o), 1.0f);

    o = PictureOptionsFor(s, HdrDisplayLevels{.paperWhiteNits = 240.0f, .peakNits = 1200.0f});
    EXPECT_EQ(o.format, PictureFormat::Png);
    EXPECT_EQ(o.color, ColorSpace::Rec2020Pq);
    EXPECT_DOUBLE_EQ(o.levels.paperWhiteNits, 240.0);
    EXPECT_DOUBLE_EQ(o.levels.peakNits, 1200.0);
    EXPECT_FLOAT_EQ(PictureHeadroom(o), 5.0f);

    s.format = PictureFormat::Tiff;   // no PQ in TIFF: the HDR screenshot is a PNG
    o = PictureOptionsFor(s, HdrDisplayLevels{});
    EXPECT_EQ(o.format, PictureFormat::Png);
    EXPECT_EQ(o.color, ColorSpace::Rec2020Pq);

    s.format = PictureFormat::Jxl;
    s.hdrFollowsDisplay = false;      // the setting wins
    s.color = ColorSpace::DisplayP3;
    o = PictureOptionsFor(s, HdrDisplayLevels{});
    EXPECT_EQ(o.format, PictureFormat::Jxl);
    EXPECT_EQ(o.color, ColorSpace::DisplayP3);
}

TEST(ExportSettings, LinearTiffAndJxlAreFloat)
{
    PictureExportSettings s;
    s.format = PictureFormat::Tiff;
    s.color = ColorSpace::LinearRec2020;
    EXPECT_TRUE(PictureOptionsFor(s).floatSamples);
    s.color = ColorSpace::Srgb;
    EXPECT_FALSE(PictureOptionsFor(s).floatSamples);
    s.format = PictureFormat::Jxl;
    s.color = ColorSpace::ScRgb;
    EXPECT_TRUE(PictureOptionsFor(s).floatSamples);
    s.format = PictureFormat::Png;
    s.color = ColorSpace::LinearRec709;   // PNG: 16-bit integers, clamped
    EXPECT_FALSE(PictureOptionsFor(s).floatSamples);
}

TEST(ExportSettings, PictureFileSitsBesideTheExr)
{
    EXPECT_EQ(std::filesystem::path(image::PicturePathBeside("screenshots/20261217_101500_view.exr", PictureFormat::Png)),
              std::filesystem::path("screenshots/20261217_101500_view.png"));
    EXPECT_EQ(std::filesystem::path(image::PicturePathBeside("out/frame_00042.EXR", PictureFormat::Tiff)),
              std::filesystem::path("out/frame_00042.tif"));
    EXPECT_EQ(image::PicturePathBeside("render.exr", PictureFormat::Jxl), "render.jxl");
    EXPECT_EQ(image::PicturePathBeside("render.exr", PictureFormat::Avif), "render.avif");
    EXPECT_EQ(image::PicturePathBeside("noext", PictureFormat::Png), "noext.png");
    EXPECT_EQ(image::PicturePathBeside("a.b.exr", PictureFormat::Png), "a.b.png");
}

TEST(ExportSettings, CpuDisplayTransformIsExposureThenReinhard)
{
    std::vector<float> px = {0.0f, 1.0f, 3.0f, 0.5f, 100.0f, 0.25f, 2.0f, 0.0f};
    const std::vector<float> in = px;
    ApplyExposureReinhard(px, 1.0f, 1.0f);
    for (size_t i = 0; i < px.size(); ++i)
    {
        if (i % 4 == 3) { EXPECT_EQ(px[i], 1.0f); continue; }
        const double x = 2.0 * in[i];
        EXPECT_NEAR(px[i], x / (x + 1.0), 1e-6) << i;
    }
    px = in;
    ApplyExposureReinhard(px, 0.0f, 4.0f);   // HDR: x / (1 + x / h), asymptote h
    EXPECT_NEAR(px[2], 3.0 / (1.0 + 3.0 / 4.0), 1e-6);
    EXPECT_NEAR(px[4], 100.0 / (1.0 + 25.0), 1e-5);
    EXPECT_LT(px[4], 4.0f);
}

// A manual check of files the app wrote: BHR_PICTURE_CHECK="a.png;b.jxl" decodes each with
// the format's own library and prints its size, depth, tags and sample range. Skipped
// without the variable.
TEST(ExportSettings, DecodeFilesNamedInTheEnvironment)
{
    const char* list = std::getenv("BHR_PICTURE_CHECK");
    if (list == nullptr || *list == '\0')
        GTEST_SKIP() << "set BHR_PICTURE_CHECK to a ';'-separated list of pictures";
    std::string rest = list;
    while (!rest.empty())
    {
        const size_t cut = rest.find(';');
        const std::string path = rest.substr(0, cut);
        rest = cut == std::string::npos ? std::string() : rest.substr(cut + 1);
        if (path.empty())
            continue;
        const auto format = image::PictureFormatFromPath(path);
        ASSERT_TRUE(format.has_value()) << path;
        image::DecodedPicture d;
        ASSERT_EQ(image::DecodePicture(ReadBinaryFile(path), *format, d), "") << path;
        const auto [lo, hi] = std::minmax_element(d.samples.begin(), d.samples.end());
        fmt::print("{}: {}x{}, {}-bit {}, tag {}, icc {} bytes, samples {} .. {}, intensity target {}\n", path, d.width,
                   d.height, d.bits, d.isFloat ? "float" : "int", d.tagged ? image::Info(*d.tagged).key : "none",
                   d.icc.size(), d.samples.empty() ? 0.0f : *lo, d.samples.empty() ? 0.0f : *hi, d.intensityTarget);
        EXPECT_GT(d.width, 0);
    }
}

// What F12 writes on an SDR and on an HDR output, read back with libpng: the tags and the
// codes of paper white (1.0) and of black.
TEST(ExportSettings, ScreenshotPictureReadsBackWithItsTag)
{
    const std::vector<float> px = {1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    const image::LinearImageView view{.width = 2, .height = 1, .channels = 4, .pixels = px};
    const auto dir = std::filesystem::temp_directory_path() / "bhr_export_settings_test";
    std::filesystem::create_directories(dir);
    const PictureExportSettings s;

    struct Case { std::optional<HdrDisplayLevels> hdr; ColorSpace tag; double whiteCode; };
    const double pqWhite = std::floor(image::PqEncode(203.0) * 65535.0 + 0.5);
    for (const Case& c : {Case{std::nullopt, ColorSpace::Srgb, 65535.0},
                          Case{HdrDisplayLevels{.paperWhiteNits = 203.0f, .peakNits = 1000.0f}, ColorSpace::Rec2020Pq, pqWhite}})
    {
        const image::PictureOptions o = PictureOptionsFor(s, c.hdr);
        const std::string path = image::PicturePathBeside((dir / "shot_view.exr").string(), o.format);
        ASSERT_EQ(image::WritePicture(path, view, o), "");
        const std::vector<uint8_t> bytes = ReadBinaryFile(path);
        image::DecodedPicture d;
        ASSERT_EQ(image::DecodePicture(bytes, o.format, d), "");
        EXPECT_EQ(d.width, 2);
        EXPECT_EQ(d.bits, 16);
        ASSERT_TRUE(d.tagged.has_value());
        EXPECT_EQ(*d.tagged, c.tag);
        ASSERT_EQ(d.samples.size(), 6u);
        EXPECT_NEAR(d.samples[0], c.whiteCode, 1.0);
        EXPECT_EQ(d.samples[3], 0.0f);
    }
    std::filesystem::remove_all(dir);
}
