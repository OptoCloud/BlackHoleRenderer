// App/State/WindowPacing.h: the window's saved start state (mode and size remembered,
// borderless full screen the first time, launch overrides for this run only) and the frame
// limit choice shown for any cap.

#include "App/State/WindowPacing.h"
#include "App/UserSettings.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <limits>
#include <string>

using namespace bhr;

namespace {

std::string TempPath(const char* name)
{
    return (std::filesystem::temp_directory_path() / "bhr_window_pacing" / name).string();
}

} // namespace

TEST(WindowPacing, FirstRunIsBorderlessFullScreen)
{
    const SavedWindow none = ReadSavedWindow(TempPath("missing/settings.json"));
    EXPECT_TRUE(none.fullscreen);
    const WindowStart s = DecideWindowStart(none, false, false);
    EXPECT_TRUE(s.fullscreen);
    EXPECT_FALSE(s.size.has_value());
}

TEST(WindowPacing, SavedModeAndSizeAreRestored)
{
    const std::string path = TempPath("saved/settings.json");
    ASSERT_TRUE(settings::SaveFile(path, nlohmann::json::parse(
        R"({"window": {"fullscreen": false, "width": 1600, "height": 900}})")));
    const SavedWindow w = ReadSavedWindow(path);
    EXPECT_FALSE(w.fullscreen);
    const WindowStart s = DecideWindowStart(w, false, false);
    EXPECT_FALSE(s.fullscreen);
    ASSERT_TRUE(s.size.has_value());
    EXPECT_EQ(s.size->width, 1600);
    EXPECT_EQ(s.size->height, 900);

    // Launch overrides win for this run: BHR_WINDOWED keeps a window, --size its size.
    EXPECT_FALSE(DecideWindowStart(SavedWindow{}, true, false).fullscreen);
    EXPECT_FALSE(DecideWindowStart(w, false, true).size.has_value());
    // A size too small to use is not restored.
    EXPECT_FALSE(DecideWindowStart(SavedWindow{false, 100, 50}, false, false).size.has_value());
}

TEST(WindowPacing, FrameLimitComboShowsAnyCap)
{
    EXPECT_EQ(FrameLimitIndex(60), 2u);
    EXPECT_EQ(FrameLimitLabel(FrameLimitIndex(60), 60), "60 fps");
    EXPECT_EQ(FrameLimitLabel(FrameLimitIndex(0), 0), "Off (vsync only)");
    // BHR_FPS_CAP=75 used to show "60 fps": now its own entry.
    EXPECT_EQ(FrameLimitIndex(75), kFrameLimits.size());
    EXPECT_EQ(FrameLimitLabel(FrameLimitIndex(75), 75), "Custom (75 fps)");
}

TEST(WindowPacing, FarSkyUsesHalfThePeriodWithinTheFrameLimits)
{
    WindowPacing pacing;
    EXPECT_DOUBLE_EQ(FramePeriod(pacing, false, 14.0), 0.028);
    EXPECT_DOUBLE_EQ(FramePeriod(pacing, false, 6.0), 0.026);  // smooth one short sample
    EXPECT_DOUBLE_EQ(FramePeriod(pacing, false, 0.0), 1.0 / 60.0);  // held or another mode
    EXPECT_DOUBLE_EQ(FramePeriod(pacing, false, 4.0), 1.0 / 60.0);
    EXPECT_DOUBLE_EQ(FramePeriod(pacing, false, 0.0), 1.0 / 60.0);
    EXPECT_DOUBLE_EQ(FramePeriod(pacing, false, 1000.0), 1.0 / 30.0);
    pacing.fpsCap = 20;
    EXPECT_DOUBLE_EQ(FramePeriod(pacing, false, 25.0), 1.0 / 20.0);
}

TEST(WindowPacing, FarSkyRespectsOptOutAndMissingTiming)
{
    WindowPacing pacing;
    EXPECT_DOUBLE_EQ(FramePeriod(pacing, true, 14.0), 0.0);
    pacing.fpsCap = 0;
    EXPECT_DOUBLE_EQ(FramePeriod(pacing, false, 14.0), 0.0);
    pacing.fpsCap = 75;
    pacing.paceFarSky = false;
    EXPECT_DOUBLE_EQ(FramePeriod(pacing, false, 14.0), 1.0 / 75.0);
    pacing.paceFarSky = true;
    EXPECT_DOUBLE_EQ(FramePeriod(pacing, false, std::numeric_limits<double>::quiet_NaN()), 1.0 / 75.0);
    EXPECT_DOUBLE_EQ(FramePeriod(pacing, false, -1.0), 1.0 / 75.0);
}
