// TestLegacyFiles.cpp - files written by the v1.0.0 release (Tests/Fixtures/v1.0.0): the user
// settings, a scenario and a timeline still load, key fields survive, and skyStarfield=false
// (a switch that no longer exists) is read without changing anything else.

#include "App/ScenarioIO.h"
#include "App/Timeline.h"
#include "App/UserSettings.h"
#include "BlackHole/BlackHoleParams.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace bhr;
using json = nlohmann::json;

namespace {

std::string Fixture(const char* name)
{
    return std::string(BHR_TEST_FIXTURE_DIR) + "/v1.0.0/" + name;
}

json ReadJson(const char* name)
{
    std::ifstream in(Fixture(name), std::ios::binary);
    EXPECT_TRUE(in.good()) << name;
    return json::parse(in);
}

} // namespace

TEST(LegacyFiles, SettingsV1Loads)
{
    std::string warning;
    const json j = settings::LoadFile(Fixture("settings.json"), &warning);
    ASSERT_TRUE(j.is_object()) << warning;

    bool cockpit = false;
    std::string page;
    float thrust = 1.0f;
    int maxSteps = 0, width = 0, previewQuality = 0;
    double targetFps = 0.0;
    const std::vector<settings::Row> rows = {
        {"hud", "cockpit", &cockpit}, {"hud", "page", &page}, {"flight", "thrust", &thrust, 0.0005, 2.0},
        {"vr", "maxSteps", &maxSteps, 16, 192}, {"vr", "targetFps", &targetFps, 24.0, 240.0},
        {"render", "width", &width, 0, 16384}, {"preview", "quality", &previewQuality, 0, 3}};
    EXPECT_EQ(settings::Read(j, rows), 7);
    EXPECT_TRUE(cockpit);
    EXPECT_EQ(page, "Disk");
    EXPECT_FLOAT_EQ(thrust, 0.02f);
    EXPECT_EQ(maxSteps, 96);
    EXPECT_DOUBLE_EQ(targetFps, 90.0);
    EXPECT_EQ(width, 1920);
    EXPECT_EQ(previewQuality, 2);

    bool postOn = false;
    post::PostProcessSettings ps;
    ASSERT_TRUE(j.contains("post"));
    PostFromJson(j["post"], postOn, ps);
    EXPECT_TRUE(postOn);
}

TEST(LegacyFiles, ScenarioV1Loads)
{
    const json root = ReadJson("scenario.json");
    ASSERT_TRUE(root.contains("params"));
    EXPECT_EQ(root["scenario"].get<int>(), 1);

    BlackHoleParams p;
    ASSERT_TRUE(Timeline::ParamsFromJsonText(root["params"].dump(), p));
    EXPECT_DOUBLE_EQ(p.spin, 0.9);
    EXPECT_FLOAT_EQ(p.diskOuterRadius, 18.0f);
    EXPECT_FLOAT_EQ(p.skyExposureEV, 1.5f);
    EXPECT_EQ(p.starfieldSeed, 7);
    EXPECT_TRUE(p.starEnabled);
    EXPECT_FALSE(p.sunEnabled);
    EXPECT_EQ(p.maxSteps, 4096);
    EXPECT_FLOAT_EQ(p.objColor[1], 0.25f);
    EXPECT_FALSE(p.skyStarfield);   // read as saved; the renderer ignores it

    EXPECT_NEAR(root["camera"]["pos"][1].get<double>(), -42.0, 0.0);
    EXPECT_EQ(root["camera"]["mode"].get<std::string>(), "orbit");
    EXPECT_EQ(root["render"]["progressiveQuality"].get<int>(), 2);
    EXPECT_EQ(root["sky"]["layout"].get<int>(), 0);

    // The writer's own output reads back the same fields.
    BlackHoleParams q;
    ASSERT_TRUE(Timeline::ParamsFromJsonText(Timeline::ParamsToJsonText(p), q));
    EXPECT_DOUBLE_EQ(q.spin, p.spin);
    EXPECT_EQ(q.starfieldSeed, p.starfieldSeed);
    EXPECT_EQ(q.maxSteps, p.maxSteps);
}

TEST(LegacyFiles, TimelineV1LoadsAndRoundTrips)
{
    Timeline tl;
    std::string err;
    ASSERT_TRUE(tl.Load(Fixture("timeline.json"), BlackHoleParams{}, err)) << err;
    EXPECT_EQ(tl.fps, 24.0);
    ASSERT_EQ(tl.keys.size(), 2u);
    EXPECT_EQ(tl.keys[1].t, 5.0);
    EXPECT_EQ(tl.keys[1].name, "close");
    EXPECT_DOUBLE_EQ(tl.keys[1].pos.y, -30.0);
    EXPECT_DOUBLE_EQ(tl.keys[0].params.spin, 0.9);
    EXPECT_DOUBLE_EQ(tl.keys[1].params.spin, 0.5);
    EXPECT_FLOAT_EQ(tl.keys[1].params.skyExposureEV, 2.0f);
    EXPECT_FALSE(tl.keys[0].params.skyStarfield);

    const std::string out =
        (std::filesystem::temp_directory_path() / "bhr_test_legacy_timeline.json").string();
    ASSERT_TRUE(tl.Save(out, err)) << err;
    Timeline back;
    ASSERT_TRUE(back.Load(out, BlackHoleParams{}, err)) << err;
    std::filesystem::remove(out);
    ASSERT_EQ(back.keys.size(), 2u);
    EXPECT_EQ(back.fps, 24.0);
    EXPECT_DOUBLE_EQ(back.keys[1].params.spin, 0.5);
    EXPECT_EQ(back.keys[1].name, "close");
}
