// Output mode choice (Platform/OutputMode.h) and the pure parts of display detection
// (Platform/DisplayInfo.h): every setting against HDR on / off / unknown displays and
// surfaces with and without the deep formats, the hysteresis, and the window-to-display
// match. No OS or Vulkan calls.

#include <gtest/gtest.h>

#include "Platform/DisplayInfo.h"
#include "Platform/OutputMode.h"

#include <vulkan/vulkan_core.h>

#include <string>
#include <vector>

namespace {

using bhr::DisplayInfo;
using bhr::DisplayRect;
using bhr::OutputChoice;
using bhr::OutputMode;
using bhr::OutputModeSetting;
using bhr::SurfaceFormat;
namespace vkfmt = bhr::vkfmt;

static_assert(vkfmt::kB8G8R8A8Unorm == VK_FORMAT_B8G8R8A8_UNORM);
static_assert(vkfmt::kB8G8R8A8Srgb == VK_FORMAT_B8G8R8A8_SRGB);
static_assert(vkfmt::kA2R10G10B10Unorm == VK_FORMAT_A2R10G10B10_UNORM_PACK32);
static_assert(vkfmt::kA2B10G10R10Unorm == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
static_assert(vkfmt::kR16G16B16A16Sfloat == VK_FORMAT_R16G16B16A16_SFLOAT);
static_assert(vkfmt::kSrgbNonlinear == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
static_assert(vkfmt::kExtendedSrgbLinear == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT);
static_assert(vkfmt::kHdr10St2084 == VK_COLOR_SPACE_HDR10_ST2084_EXT);

constexpr SurfaceFormat kSdr8{vkfmt::kB8G8R8A8Srgb, vkfmt::kSrgbNonlinear};
constexpr SurfaceFormat kSdr8Unorm{vkfmt::kB8G8R8A8Unorm, vkfmt::kSrgbNonlinear};
constexpr SurfaceFormat kSdr10{vkfmt::kA2B10G10R10Unorm, vkfmt::kSrgbNonlinear};
constexpr SurfaceFormat kSdr10Argb{vkfmt::kA2R10G10B10Unorm, vkfmt::kSrgbNonlinear};
constexpr SurfaceFormat kSdr16{vkfmt::kR16G16B16A16Sfloat, vkfmt::kSrgbNonlinear};
constexpr SurfaceFormat kScRgb{vkfmt::kR16G16B16A16Sfloat, vkfmt::kExtendedSrgbLinear};
constexpr SurfaceFormat kHdr10{vkfmt::kA2B10G10R10Unorm, vkfmt::kHdr10St2084};
constexpr SurfaceFormat kHdr10Argb{vkfmt::kA2R10G10B10Unorm, vkfmt::kHdr10St2084};

// What an NVIDIA driver with the colour space extension typically lists.
const std::vector<SurfaceFormat> kAll{kSdr8, kSdr8Unorm, kSdr10, kSdr16, kScRgb, kHdr10};
const std::vector<SurfaceFormat> kOnly8{kSdr8, kSdr8Unorm};

DisplayInfo Display(bool hdr)
{
    DisplayInfo d;
    d.name = hdr ? "OLED" : "Office";
    d.hdrActive = hdr;
    d.colourSpace = hdr ? DisplayInfo::ColourSpace::Hdr10St2084 : DisplayInfo::ColourSpace::SrgbNonlinear;
    return d;
}

const DisplayInfo kHdrOn = Display(true);
const DisplayInfo kHdrOff = Display(false);

struct Case
{
    const char*                setting;
    const DisplayInfo*         display;
    std::vector<SurfaceFormat> formats;
    OutputMode                 mode;
    SurfaceFormat              surface;
    const char*                reasonHas;
};

void Check(const Case& c, size_t index)
{
    const auto setting = bhr::ParseOutputModeSetting(c.setting);
    ASSERT_TRUE(setting) << c.setting;
    const OutputChoice r = bhr::ChooseOutputMode(*setting, c.display, c.formats);
    EXPECT_EQ(r.mode, c.mode) << "case " << index << " (" << c.setting << "): " << r.reason;
    EXPECT_EQ(r.surface, c.surface) << "case " << index << ": " << r.reason;
    EXPECT_NE(r.reason.find(c.reasonHas), std::string::npos)
        << "case " << index << ": reason '" << r.reason << "' lacks '" << c.reasonHas << "'";
}

TEST(OutputMode, AutoPicksHdrOnlyWhenTheDisplayHasHdrActive)
{
    const std::vector<Case> cases{
        // HDR on: scRGB first, HDR10 when scRGB is missing, deepest SDR when neither is listed.
        {"auto", &kHdrOn, kAll, OutputMode::ScRgb16, kScRgb, "scRGB"},
        {"auto", &kHdrOn, {kSdr8, kSdr10, kHdr10}, OutputMode::Hdr10, kHdr10, "HDR10"},
        {"auto", &kHdrOn, {kSdr8, kHdr10Argb}, OutputMode::Hdr10, kHdr10Argb, "HDR10"},
        {"auto", &kHdrOn, {kSdr8, kSdr10}, OutputMode::Sdr10, kSdr10, "no HDR pair"},
        {"auto", &kHdrOn, kOnly8, OutputMode::Sdr8, kSdr8, "no HDR pair"},
        // HDR off: never HDR, even when the surface lists every HDR pair.
        {"auto", &kHdrOff, kAll, OutputMode::Sdr10, kSdr10, "not active"},
        {"auto", &kHdrOff, {kSdr8, kScRgb, kHdr10}, OutputMode::Sdr8, kSdr8, "not active"},
        {"auto", &kHdrOff, {kSdr8, kSdr16, kScRgb}, OutputMode::Sdr16, kSdr16, "fp16"},
        {"auto", &kHdrOff, {kSdr8, kSdr10Argb}, OutputMode::Sdr10, kSdr10Argb, "10-bit"},
        // Unknown display (detection failed, not Windows): SDR.
        {"auto", nullptr, kAll, OutputMode::Sdr10, kSdr10, "unknown"},
        {"auto", nullptr, kOnly8, OutputMode::Sdr8, kSdr8, "unknown"},
    };
    for (size_t i = 0; i < cases.size(); ++i) Check(cases[i], i);
}

TEST(OutputMode, SdrSettingsNeverPickHdr)
{
    const std::vector<Case> cases{
        {"sdr", &kHdrOn, kAll, OutputMode::Sdr10, kSdr10, "setting sdr"},
        {"sdr", &kHdrOff, kAll, OutputMode::Sdr10, kSdr10, "setting sdr"},
        {"sdr", &kHdrOn, {kSdr16, kScRgb}, OutputMode::Sdr16, kSdr16, "fp16"},
        {"SDR", nullptr, kOnly8, OutputMode::Sdr8, kSdr8, "8-bit"},
        {"sdr8", &kHdrOn, kAll, OutputMode::Sdr8, kSdr8, "sdr8"},
        {"sdr8", &kHdrOff, kAll, OutputMode::Sdr8, kSdr8, "sdr8"},
    };
    for (size_t i = 0; i < cases.size(); ++i) Check(cases[i], i);
}

TEST(OutputMode, ExplicitHdrSettingsNeedAnHdrDisplayAndAListedPair)
{
    const std::vector<Case> cases{
        // Forced when possible.
        {"scrgb", &kHdrOn, kAll, OutputMode::ScRgb16, kScRgb, "setting scrgb"},
        {"hdr10", &kHdrOn, kAll, OutputMode::Hdr10, kHdr10, "setting hdr10"},
        // Requested pair missing: the other HDR pair, then SDR.
        {"hdr10", &kHdrOn, {kSdr8, kScRgb}, OutputMode::ScRgb16, kScRgb, "not listed"},
        {"scrgb", &kHdrOn, {kSdr8, kHdr10}, OutputMode::Hdr10, kHdr10, "not listed"},
        {"scrgb", &kHdrOn, {kSdr8, kSdr10}, OutputMode::Sdr10, kSdr10, "no HDR pair"},
        // No HDR on the display: the SDR choice, with the reason.
        {"scrgb", &kHdrOff, kAll, OutputMode::Sdr10, kSdr10, "HDR is not active"},
        {"hdr10", &kHdrOff, kAll, OutputMode::Sdr10, kSdr10, "HDR is not active"},
        {"hdr10", nullptr, kAll, OutputMode::Sdr10, kSdr10, "display unknown"},
        {"hdr10", &kHdrOff, kOnly8, OutputMode::Sdr8, kSdr8, "HDR is not active"},
    };
    for (size_t i = 0; i < cases.size(); ++i) Check(cases[i], i);
}

TEST(OutputMode, EmptySurfaceListStillGivesTheHistoricalSwapchain)
{
    for (const char* s : {"auto", "sdr", "sdr8", "scrgb", "hdr10"})
        for (const DisplayInfo* d : {&kHdrOn, &kHdrOff, static_cast<const DisplayInfo*>(nullptr)})
        {
            const OutputChoice r = bhr::ChooseOutputMode(*bhr::ParseOutputModeSetting(s), d, {});
            EXPECT_EQ(r.mode, OutputMode::Sdr8) << s;
            EXPECT_EQ(r.surface, kSdr8) << s;
        }
    const OutputChoice r = bhr::ChooseOutputMode(OutputModeSetting::Auto, &kHdrOff, {});
    EXPECT_NE(r.reason.find("not listed either"), std::string::npos) << r.reason;
}

TEST(OutputMode, AutoNeverPicksHdrWithoutActiveHdr)
{
    // Every subset of the format list, on an SDR and an unknown display.
    const std::vector<SurfaceFormat> pool{kSdr8, kSdr10, kSdr16, kScRgb, kHdr10, kHdr10Argb};
    for (unsigned mask = 0; mask < (1u << pool.size()); ++mask)
    {
        std::vector<SurfaceFormat> formats;
        for (size_t i = 0; i < pool.size(); ++i)
            if (mask & (1u << i)) formats.push_back(pool[i]);
        for (const DisplayInfo* d : {&kHdrOff, static_cast<const DisplayInfo*>(nullptr)})
            for (const auto s : {OutputModeSetting::Auto, OutputModeSetting::Sdr, OutputModeSetting::ScRgb,
                                 OutputModeSetting::Hdr10})
                EXPECT_FALSE(bhr::IsHdr(bhr::ChooseOutputMode(s, d, formats).mode)) << "mask " << mask;
    }
}

TEST(OutputMode, SettingNamesRoundTrip)
{
    for (const auto s : {OutputModeSetting::Auto, OutputModeSetting::Sdr, OutputModeSetting::Sdr8,
                         OutputModeSetting::ScRgb, OutputModeSetting::Hdr10})
        EXPECT_EQ(bhr::ParseOutputModeSetting(bhr::ToString(s)), s);
    EXPECT_EQ(bhr::ParseOutputModeSetting("HDR10"), OutputModeSetting::Hdr10);
    EXPECT_FALSE(bhr::ParseOutputModeSetting("hdr"));
    EXPECT_FALSE(bhr::ParseOutputModeSetting(""));
}

TEST(OutputMode, FindSurfaceFormatPrefersAbgr)
{
    EXPECT_EQ(bhr::FindSurfaceFormat(OutputMode::Hdr10, std::vector{kHdr10Argb, kHdr10}), kHdr10);
    EXPECT_EQ(bhr::FindSurfaceFormat(OutputMode::Sdr10, std::vector{kSdr10Argb}), kSdr10Argb);
    // The colour space has to match too.
    EXPECT_FALSE(bhr::FindSurfaceFormat(OutputMode::ScRgb16, std::vector{kSdr16}));
    EXPECT_FALSE(bhr::FindSurfaceFormat(OutputMode::Sdr16, std::vector{kScRgb}));
}

OutputChoice Choice(OutputMode m)
{
    OutputChoice c;
    c.mode = m;
    c.surface = *bhr::FindSurfaceFormat(m, kAll);
    c.reason = std::string(bhr::ToString(m));
    return c;
}

TEST(OutputModeHysteresis, FirstDetectionIsTakenAtOnce)
{
    bhr::OutputModeHysteresis h;
    EXPECT_FALSE(h.Current());
    EXPECT_TRUE(h.Feed(Choice(OutputMode::Sdr10)));
    ASSERT_TRUE(h.Current());
    EXPECT_EQ(h.Current()->mode, OutputMode::Sdr10);
    EXPECT_FALSE(h.Feed(Choice(OutputMode::Sdr10)));
}

TEST(OutputModeHysteresis, SwitchNeedsTwoIdenticalDetectionsInARow)
{
    bhr::OutputModeHysteresis h;
    h.Feed(Choice(OutputMode::Sdr10));
    EXPECT_FALSE(h.Feed(Choice(OutputMode::ScRgb16)));
    EXPECT_EQ(h.Current()->mode, OutputMode::Sdr10);
    EXPECT_TRUE(h.Feed(Choice(OutputMode::ScRgb16)));
    EXPECT_EQ(h.Current()->mode, OutputMode::ScRgb16);
    EXPECT_FALSE(h.Feed(Choice(OutputMode::ScRgb16)));
}

TEST(OutputModeHysteresis, FlappingNeverSwitches)
{
    bhr::OutputModeHysteresis h;
    h.Feed(Choice(OutputMode::Sdr10));
    for (int i = 0; i < 10; ++i)
    {
        // A window dragged across a monitor edge: alternating detections.
        EXPECT_FALSE(h.Feed(Choice(OutputMode::ScRgb16)));
        EXPECT_FALSE(h.Feed(Choice(OutputMode::Sdr10)));
    }
    // Two different new modes in a row do not add up either.
    EXPECT_FALSE(h.Feed(Choice(OutputMode::ScRgb16)));
    EXPECT_FALSE(h.Feed(Choice(OutputMode::Hdr10)));
    EXPECT_EQ(h.Current()->mode, OutputMode::Sdr10);
    EXPECT_TRUE(h.Feed(Choice(OutputMode::Hdr10)));
    EXPECT_EQ(h.Current()->mode, OutputMode::Hdr10);
}

TEST(OutputModeHysteresis, ReasonAloneIsNoChange)
{
    bhr::OutputModeHysteresis h;
    h.Feed(Choice(OutputMode::Sdr10));
    OutputChoice same = Choice(OutputMode::Sdr10);
    same.reason = "other words";
    EXPECT_FALSE(h.Feed(same));
    EXPECT_FALSE(h.Feed(same));
}

TEST(OutputModeHysteresis, ConfirmationCountIsHonoured)
{
    bhr::OutputModeHysteresis h(3);
    h.Feed(Choice(OutputMode::Sdr8));
    EXPECT_FALSE(h.Feed(Choice(OutputMode::Sdr10)));
    EXPECT_FALSE(h.Feed(Choice(OutputMode::Sdr10)));
    EXPECT_TRUE(h.Feed(Choice(OutputMode::Sdr10)));
}

DisplayInfo At(const char* name, DisplayRect r)
{
    DisplayInfo d;
    d.name = name;
    d.desktop = r;
    return d;
}

TEST(DisplayInfo, WindowBelongsToTheDisplayHoldingItsCentre)
{
    const std::vector<DisplayInfo> ds{At("left", {-1920, 0, 0, 1080}), At("main", {0, 0, 3840, 2160})};
    EXPECT_EQ(bhr::DisplayForRect(ds, {100, 100, 900, 700})->name, "main");
    EXPECT_EQ(bhr::DisplayForRect(ds, {-1000, 100, -200, 700})->name, "left");
    // Straddling: the centre decides, not the larger part's origin.
    EXPECT_EQ(bhr::DisplayForRect(ds, {-700, 100, 500, 700})->name, "left");
    EXPECT_EQ(bhr::DisplayForRect(ds, {-500, 100, 700, 700})->name, "main");
}

TEST(DisplayInfo, CentreInAGapFallsBackToTheLargestOverlap)
{
    // Two displays with a gap between them (different heights).
    const std::vector<DisplayInfo> ds{At("a", {0, 0, 1000, 500}), At("b", {1000, 0, 2000, 1000})};
    // Centre (900, 700) is below "a" and left of "b"; "b" holds more of the window.
    EXPECT_EQ(bhr::DisplayForRect(ds, {700, 400, 1100, 1000})->name, "b");
    EXPECT_EQ(bhr::DisplayForRect(ds, {800, 450, 1000, 950}), &ds[0]);
    EXPECT_EQ(bhr::DisplayForRect(ds, {-500, -500, -10, -10}), nullptr);
    EXPECT_EQ(bhr::DisplayForRect({}, {0, 0, 10, 10}), nullptr);
}

TEST(DisplayInfo, TableNamesEveryFieldAndUnknowns)
{
    EXPECT_NE(bhr::FormatDisplayTable({}).find("no displays"), std::string::npos);
    DisplayInfo d = Display(true);
    d.deviceName = "\\\\.\\DISPLAY1";
    d.peakNits = 1000.0f;
    d.sdrWhiteNits = 240.0f;
    d.bitsPerColour = 10;
    d.advancedColourEnabled = true;
    const std::string t = bhr::FormatDisplayTable(std::vector{d});
    for (const char* s : {"OLED", "DISPLAY1", "HDR active:            yes", "HDR10", "peak nits:             1000",
                          "SDR white nits:        240", "bits per colour:       10", "full-frame peak nits:  unknown",
                          "enabled yes", "supported unknown"})
        EXPECT_NE(t.find(s), std::string::npos) << "missing '" << s << "' in\n" << t;
}

} // namespace
