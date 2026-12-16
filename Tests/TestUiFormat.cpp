// Window-free helpers of the app's GUI (App/Ui/UiFormat.h): durations, tick steps, file
// names and output paths; and the post settings block shared by the user settings file and
// scenario files (App/ScenarioIO.h).

#include "App/ScenarioIO.h"
#include "App/Ui/UiFormat.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cctype>
#include <cstring>
#include <filesystem>
#include <string>

using namespace bhr;

TEST(UiFormat, FormatMinSecIsWholeMinutesAndSeconds)
{
    EXPECT_EQ(FormatMinSec(0.0), "0:00");
    EXPECT_EQ(FormatMinSec(59.9), "0:59");      // truncated, not rounded
    EXPECT_EQ(FormatMinSec(60.0), "1:00");
    EXPECT_EQ(FormatMinSec(754.0), "12:34");
    EXPECT_EQ(FormatMinSec(-5.0), "0:00");
}

TEST(UiFormat, NiceStepIsOneTwoOrFiveTimesAPowerOfTen)
{
    EXPECT_DOUBLE_EQ(NiceStep(1.0), 1.0);
    EXPECT_DOUBLE_EQ(NiceStep(0.03), 0.02);
    EXPECT_DOUBLE_EQ(NiceStep(4.0), 5.0);
    EXPECT_DOUBLE_EQ(NiceStep(8.0), 10.0);
    EXPECT_DOUBLE_EQ(NiceStep(1200.0), 1000.0);
    EXPECT_DOUBLE_EQ(NiceStep(0.0), 1.0);       // degenerate input still gives a usable step
    EXPECT_DOUBLE_EQ(NiceStep(-3.0), 1.0);
}

TEST(UiFormat, CopyToTruncatesAndTerminates)
{
    char small[6];
    CopyTo(small, "renders/a.exr");
    EXPECT_STREQ(small, "rende");
    char big[32];
    CopyTo(big, "scene.json");
    EXPECT_STREQ(big, "scene.json");
    CopyTo(big, "");
    EXPECT_STREQ(big, "");
}

TEST(UiFormat, StampIsDateUnderscoreTime)
{
    const std::string s = Stamp();
    ASSERT_EQ(s.size(), 15u);
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (i == 8) EXPECT_EQ(s[i], '_');
        else        EXPECT_TRUE(std::isdigit(static_cast<unsigned char>(s[i]))) << s;
    }
}

TEST(UiFormat, FileStemDropsFolderAndExtension)
{
    EXPECT_EQ(FileStem("scenarios/edge_on.json"), "edge_on");
    EXPECT_EQ(FileStem("plain"), "plain");
}

TEST(UiFormat, ResolveOutPathKeepsATypedPathElseStampsOne)
{
    EXPECT_EQ(ResolveOutPath("out/still.exr", "renders", ".exr"), "out/still.exr");
    const std::string p = ResolveOutPath("", "screenshots", "_view.exr");
    EXPECT_EQ(p.rfind("screenshots/", 0), 0u) << p;
    EXPECT_EQ(p.size(), std::strlen("screenshots/") + 15 + std::strlen("_view.exr")) << p;
    EXPECT_EQ(p.substr(p.size() - 9), "_view.exr");
}

TEST(UiFormat, EnsureParentDirCreatesTheFolder)
{
    const auto root = std::filesystem::temp_directory_path() / "bhr_uiformat_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    EnsureParentDir((root / "a" / "b" / "x.exr").string());
    EXPECT_TRUE(std::filesystem::is_directory(root / "a" / "b"));
    EnsureParentDir("no_folder.exr");               // no parent: nothing to do, no throw
    std::filesystem::remove_all(root, ec);
}

TEST(ScenarioPostJson, RoundTripKeepsTheSwitchAndTheGrade)
{
    post::PostProcessSettings a;
    a.exposureEV = 1.25f;
    a.gamma = 2.0f;
    const nlohmann::json j = PostToJson(true, a);
    ASSERT_TRUE(j.contains("on"));
    EXPECT_TRUE(j["on"].get<bool>());

    bool on = false;
    post::PostProcessSettings b;
    PostFromJson(j, on, b);
    EXPECT_TRUE(on);
    EXPECT_FLOAT_EQ(b.exposureEV, 1.25f);
    EXPECT_FLOAT_EQ(b.gamma, 2.0f);
}

TEST(ScenarioPostJson, BadInputKeepsCurrentValues)
{
    bool on = true;
    post::PostProcessSettings s;
    s.exposureEV = -0.5f;
    PostFromJson(nlohmann::json::array({1, 2}), on, s);             // not an object
    EXPECT_TRUE(on);
    EXPECT_FLOAT_EQ(s.exposureEV, -0.5f);
    PostFromJson(nlohmann::json{{"on", "yes"}}, on, s);              // wrongly typed switch
    EXPECT_TRUE(on);
    EXPECT_FLOAT_EQ(s.exposureEV, -0.5f);
}
