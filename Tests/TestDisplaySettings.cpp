// TestDisplaySettings.cpp - the desktop output's settings (App/State/DisplaySettings.h): when
// the output dither runs (auto = 8-bit outputs only), paper white and peak from the setting
// or the monitor, the environment overrides, the names the settings file stores, and that a
// settings file without the display keys keeps the defaults.

#include <gtest/gtest.h>

#include "App/State/DisplaySettings.h"
#include "App/UserSettings.h"

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

using namespace bhr;

namespace {

TEST(DisplaySettings, DitherAutoRunsOnlyOnEightBitOutputs)
{
    EXPECT_EQ(EffectiveDither(1.0f, DitherMode::Auto, true), 1.0f);
    EXPECT_EQ(EffectiveDither(1.0f, DitherMode::Auto, false), 0.0f);
    EXPECT_EQ(EffectiveDither(0.5f, DitherMode::On, false), 0.5f);
    EXPECT_EQ(EffectiveDither(0.5f, DitherMode::On, true), 0.5f);
    EXPECT_EQ(EffectiveDither(1.0f, DitherMode::Off, true), 0.0f);
    EXPECT_EQ(EffectiveDither(0.0f, DitherMode::Auto, true), 0.0f);   // strength 0 stays off
}

TEST(DisplaySettings, DefaultsAreAuto)
{
    const DisplaySettings s;
    EXPECT_EQ(s.mode, OutputModeSetting::Auto);
    EXPECT_EQ(s.dither, DitherMode::Auto);
    EXPECT_EQ(s.paperWhiteNits, 0.0f);
    EXPECT_EQ(s.peakNits, 0.0f);
    EXPECT_EQ(s.uiWhite, 1.0f);
}

TEST(DisplaySettings, PaperWhiteAndPeakComeFromTheSettingThenTheMonitor)
{
    DisplaySettings s;
    DisplayInfo d;
    d.sdrWhiteNits = 240.0f;
    d.peakNits     = 800.0f;
    EXPECT_EQ(PaperWhiteNits(s, &d), 240.0f);
    EXPECT_EQ(PeakNits(s, &d), 800.0f);
    EXPECT_EQ(PaperWhiteNits(s, nullptr), 80.0f);   // unknown monitor: the sRGB reference white
    EXPECT_EQ(PeakNits(s, nullptr), 0.0f);
    DisplayInfo none;                                // a monitor that reports nothing
    EXPECT_EQ(PaperWhiteNits(s, &none), 80.0f);
    s.paperWhiteNits = 160.0f;
    s.peakNits       = 1000.0f;
    EXPECT_EQ(PaperWhiteNits(s, &d), 160.0f);
    EXPECT_EQ(PeakNits(s, &d), 1000.0f);
}

TEST(DisplaySettings, EnvironmentOverridesWin)
{
    DisplaySettings s;
    s.mode           = OutputModeSetting::Hdr10;
    s.paperWhiteNits = 100.0f;
    EXPECT_EQ(ApplyDisplayEnv(s, {}).mode, OutputModeSetting::Hdr10);   // nothing set: unchanged
    const DisplayEnv env{OutputModeSetting::Sdr8, 203.0f, 600.0f};
    const DisplaySettings e = ApplyDisplayEnv(s, env);
    EXPECT_EQ(e.mode, OutputModeSetting::Sdr8);
    EXPECT_EQ(e.paperWhiteNits, 203.0f);
    EXPECT_EQ(e.peakNits, 600.0f);
}

TEST(DisplaySettings, NamesRoundTrip)
{
    for (DitherMode m : {DitherMode::Auto, DitherMode::On, DitherMode::Off})
        EXPECT_EQ(ParseDitherMode(ToString(m)), m);
    EXPECT_EQ(ParseDitherMode("AUTO"), DitherMode::Auto);
    EXPECT_FALSE(ParseDitherMode("sometimes").has_value());
    for (OutputModeSetting m : {OutputModeSetting::Auto, OutputModeSetting::Sdr, OutputModeSetting::Sdr8,
                                OutputModeSetting::ScRgb, OutputModeSetting::Hdr10})
        EXPECT_EQ(ParseOutputModeSetting(ToString(m)), m);
}

// An old settings file (no display keys beyond the dither strength) loads with the defaults;
// the rows as App/SettingsIO.cpp declares them.
TEST(DisplaySettings, OldSettingsFileKeepsTheDefaults)
{
    float strength = 1.0f;
    DisplaySettings s;
    std::string modeName = "auto", ditherName = "auto";
    const std::vector<settings::Row> rows = {
        {"display", "dither", &strength, 0.0, 2.0},
        {"display", "ditherMode", &ditherName},
        {"display", "hdrMode", &modeName},
        {"display", "paperWhite", &s.paperWhiteNits, 0.0, kPaperWhiteMax},
        {"display", "peakNits", &s.peakNits, 0.0, kPeakNitsMax},
        {"display", "uiWhite", &s.uiWhite, 0.25, 4.0},
    };
    const nlohmann::json old = nlohmann::json::parse(R"({"display": {"dither": 0.5}})");
    EXPECT_EQ(settings::Read(old, rows), 1);
    EXPECT_EQ(strength, 0.5f);
    EXPECT_EQ(ParseOutputModeSetting(modeName), OutputModeSetting::Auto);
    EXPECT_EQ(ParseDitherMode(ditherName), DitherMode::Auto);
    EXPECT_EQ(s.paperWhiteNits, 0.0f);
    EXPECT_EQ(s.uiWhite, 1.0f);

    const nlohmann::json now = nlohmann::json::parse(
        R"({"display": {"hdrMode": "scrgb", "ditherMode": "off", "paperWhite": 240, "peakNits": 99999, "uiWhite": 0.8}})");
    settings::Read(now, rows);
    EXPECT_EQ(ParseOutputModeSetting(modeName), OutputModeSetting::ScRgb);
    EXPECT_EQ(ParseDitherMode(ditherName), DitherMode::Off);
    EXPECT_EQ(s.paperWhiteNits, 240.0f);
    EXPECT_EQ(s.peakNits, kPeakNitsMax);   // clamped to the row's range
    EXPECT_FLOAT_EQ(s.uiWhite, 0.8f);
}

TEST(DisplaySettings, StatusLineNamesTheOutput)
{
    EXPECT_EQ(OutputStatusLine(OutputMode::Sdr8, 80.0f), "SDR 8-bit sRGB");
    EXPECT_EQ(OutputStatusLine(OutputMode::Sdr10, 80.0f), "SDR 10-bit sRGB");
    EXPECT_EQ(OutputStatusLine(OutputMode::ScRgb16, 240.0f), "HDR scRGB fp16, paper white 240 nits");
    EXPECT_EQ(OutputStatusLine(OutputMode::Hdr10, 203.0f), "HDR10 PQ 10-bit, paper white 203 nits");
}

} // namespace
