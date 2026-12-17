// App/State/WindowPacing.h: the window's saved start state (mode and size remembered,
// borderless full screen the first time, launch overrides for this run only) and the frame
// limit choice shown for any cap.

#include "App/State/WindowPacing.h"
#include "App/UserSettings.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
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
