// User settings file (App/UserSettings): the table-driven reader/writer, its robustness
// rules (missing, malformed, unknown, out-of-range and old keys), the atomic file write and
// the save-on-change debounce. Also the "post" block through the shared post JSON, with a
// settings file holding the legacy realtime-only post keys.

#include "App/UserSettings.h"
#include "App/State/VrSettingRows.h"
#include "PostProcessCore/PostSettingsJson.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>

using namespace bhr;
using json = nlohmann::json;

namespace {

struct Sample
{
    bool        on    = false;
    int         count = 3;
    float       gain  = 0.5f;
    double      rate  = 2.0;
    std::string page  = "Renderer";
    int         moved = 7;        // lives at "b.moved"; older files had it at "a.oldName"
};

std::vector<settings::Row> Rows(Sample& s)
{
    return {
        {"a", "on", &s.on},
        {"a", "count", &s.count, 0, 10},
        {"a", "gain", &s.gain, 0.0, 1.0},
        {"b", "rate", &s.rate, 0.1, 100.0},
        {"b", "page", &s.page},
        {"b", "moved", &s.moved, 0, 100, "a.oldName"},
    };
}

std::string TempPath(const char* name)
{
    const auto dir = std::filesystem::temp_directory_path() / "bhr_settings_test";
    std::filesystem::create_directories(dir);
    return (dir / name).string();
}

} // namespace

TEST(UserSettings, RoundTripKeepsEveryValue)
{
    Sample a;
    a.on = true; a.count = 9; a.gain = 0.25f; a.rate = 42.5; a.page = "Post FX"; a.moved = 55;
    json j;
    settings::Write(j, Rows(a));
    Sample b;
    EXPECT_EQ(settings::Read(j, Rows(b)), 6);
    EXPECT_EQ(b.on, true);
    EXPECT_EQ(b.count, 9);
    EXPECT_FLOAT_EQ(b.gain, 0.25f);
    EXPECT_DOUBLE_EQ(b.rate, 42.5);
    EXPECT_EQ(b.page, "Post FX");
    EXPECT_EQ(b.moved, 55);
    // Writing the read-back values gives the same document (nothing drifts per save).
    json j2;
    settings::Write(j2, Rows(b));
    EXPECT_EQ(j.dump(), j2.dump());
}

TEST(UserSettings, MissingKeysKeepDefaults)
{
    Sample s;
    EXPECT_EQ(settings::Read(json::object(), Rows(s)), 0);
    EXPECT_EQ(settings::Read(json::parse(R"({"a": {"count": 4}})"), Rows(s)), 1);
    const Sample d;
    EXPECT_EQ(s.count, 4);
    EXPECT_EQ(s.on, d.on);
    EXPECT_DOUBLE_EQ(s.rate, d.rate);
    EXPECT_EQ(s.page, d.page);
}

TEST(UserSettings, WrongTypesAndNonFiniteKeepDefaults)
{
    Sample s;
    const json j = json::parse(R"({"a": {"on": 1, "count": "five", "gain": null}, "b": {"rate": [1], "page": 3}})");
    EXPECT_EQ(settings::Read(j, Rows(s)), 0);
    const Sample d;
    EXPECT_EQ(s.on, d.on);
    EXPECT_EQ(s.count, d.count);
    EXPECT_FLOAT_EQ(s.gain, d.gain);
    EXPECT_DOUBLE_EQ(s.rate, d.rate);
    EXPECT_EQ(s.page, d.page);
    // A section that is not an object is the same as a missing one.
    EXPECT_EQ(settings::Read(json::parse(R"({"a": 5, "b": "x"})"), Rows(s)), 0);
    // nlohmann stores NaN / inf as numbers; they must not get through.
    json n;
    n["b"]["rate"] = std::numeric_limits<double>::quiet_NaN();
    n["a"]["gain"] = std::numeric_limits<double>::infinity();
    EXPECT_EQ(settings::Read(n, Rows(s)), 0);
    EXPECT_DOUBLE_EQ(s.rate, d.rate);
    EXPECT_FLOAT_EQ(s.gain, d.gain);
}

TEST(UserSettings, OutOfRangeIsClampedAndIntegersRounded)
{
    Sample s;
    settings::Read(json::parse(R"({"a": {"count": 99, "gain": -3}, "b": {"rate": 1e9}})"), Rows(s));
    EXPECT_EQ(s.count, 10);
    EXPECT_FLOAT_EQ(s.gain, 0.0f);
    EXPECT_DOUBLE_EQ(s.rate, 100.0);
    settings::Read(json::parse(R"({"a": {"count": 2.6}})"), Rows(s));
    EXPECT_EQ(s.count, 3);
}

TEST(UserSettings, UnknownKeysAreIgnoredAndDropped)
{
    Sample s;
    const json j = json::parse(R"({"a": {"count": 4, "future": true}, "zzz": {"x": 1}})");
    EXPECT_EQ(settings::Read(j, Rows(s)), 1);
    json out;
    settings::Write(out, Rows(s));
    EXPECT_FALSE(out.contains("zzz"));
    EXPECT_FALSE(out["a"].contains("future"));
}

TEST(UserSettings, OldKeyIsReadWhenTheNewOneIsMissing)
{
    Sample s;
    settings::Read(json::parse(R"({"a": {"oldName": 12}})"), Rows(s));
    EXPECT_EQ(s.moved, 12);
    // The current key wins over the old one.
    settings::Read(json::parse(R"({"a": {"oldName": 12}, "b": {"moved": 30}})"), Rows(s));
    EXPECT_EQ(s.moved, 30);
    // And only the current key is written.
    json out;
    settings::Write(out, Rows(s));
    EXPECT_EQ(out["b"]["moved"], 30);
    EXPECT_FALSE(out["a"].contains("oldName"));
}

TEST(UserSettings, MalformedFileIsIgnored)
{
    const std::string path = TempPath("malformed.json");
    {
        std::ofstream f(path, std::ios::trunc);
        f << "{ \"a\": { \"count\": 4 ";       // cut off
    }
    std::string warn;
    const json j = settings::LoadFile(path, &warn);
    EXPECT_TRUE(j.is_null());
    EXPECT_FALSE(warn.empty());
    Sample s;
    EXPECT_EQ(settings::Read(j, Rows(s)), 0);
    EXPECT_EQ(s.count, Sample().count);

    {
        std::ofstream f(path, std::ios::trunc);
        f << "[1, 2, 3]";                       // valid JSON, not an object
    }
    warn.clear();
    EXPECT_TRUE(settings::LoadFile(path, &warn).is_null());
    EXPECT_FALSE(warn.empty());

    // A missing file is not an error: no warning, defaults.
    warn.clear();
    EXPECT_TRUE(settings::LoadFile(TempPath("does_not_exist.json"), &warn).is_null());
    EXPECT_TRUE(warn.empty());
}

TEST(UserSettings, SaveFileReplacesAtomically)
{
    const std::string path = TempPath("sub/settings.json");
    std::filesystem::remove_all(std::filesystem::path(path).parent_path());
    Sample a;
    a.count = 6;
    json j;
    settings::Write(j, Rows(a));
    ASSERT_TRUE(settings::SaveFile(path, j));       // creates the directory
    a.count = 8;
    settings::Write(j, Rows(a));
    ASSERT_TRUE(settings::SaveFile(path, j));       // replaces the existing file
    EXPECT_FALSE(std::filesystem::exists(path + ".tmp"));
    Sample b;
    settings::Read(settings::LoadFile(path), Rows(b));
    EXPECT_EQ(b.count, 8);
}

// A start-up that fails before the settings were read must not replace the user's file
// with the defaults: the file is written only after it was loaded.
TEST(UserSettings, FileNeverLoadedIsNeverWritten)
{
    const std::string path = TempPath("gate/settings.json");
    std::filesystem::remove_all(std::filesystem::path(path).parent_path());
    Sample user;
    user.count = 9;
    json mine;
    settings::Write(mine, Rows(user));
    ASSERT_TRUE(settings::SaveFile(path, mine));

    Sample defaults;
    json fresh;
    settings::Write(fresh, Rows(defaults));
    settings::File file(path);
    EXPECT_FALSE(file.Loaded());
    EXPECT_FALSE(file.Save(fresh));                 // not loaded: nothing written
    Sample onDisk;
    settings::Read(settings::LoadFile(path), Rows(onDisk));
    EXPECT_EQ(onDisk.count, 9);

    Sample loaded;
    settings::Read(file.Load(), Rows(loaded));
    EXPECT_TRUE(file.Loaded());
    EXPECT_EQ(loaded.count, 9);
    loaded.count = 4;
    json changed;
    settings::Write(changed, Rows(loaded));
    EXPECT_TRUE(file.Save(changed));
    Sample after;
    settings::Read(settings::LoadFile(path), Rows(after));
    EXPECT_EQ(after.count, 4);

    settings::File missing(TempPath("gate/none/settings.json"));
    EXPECT_TRUE(missing.Load().is_null());          // a missing file counts as loaded
    EXPECT_TRUE(missing.Save(changed));
}

// A hand-edited file with a syntax error is kept as .bad, not overwritten by the next save.
TEST(UserSettings, BrokenFileIsKeptAsBadNotOverwritten)
{
    const std::string path = TempPath("bad/settings.json");
    std::filesystem::remove_all(std::filesystem::path(path).parent_path());
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    const std::string broken = "{ \"a\": { \"count\": 4, } }";   // trailing comma
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << broken;
    }
    settings::File file(path);
    std::string warn;
    EXPECT_TRUE(file.Load(&warn).is_null());
    EXPECT_NE(warn.find("settings.json.bad"), std::string::npos) << warn;
    ASSERT_TRUE(std::filesystem::exists(path + ".bad"));
    std::ifstream kept(path + ".bad", std::ios::binary);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(kept), {}), broken);

    Sample defaults;
    json fresh;
    settings::Write(fresh, Rows(defaults));
    EXPECT_TRUE(file.Save(fresh));                    // a new file; the broken one stays .bad
    std::ifstream again(path + ".bad", std::ios::binary);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(again), {}), broken);
}

TEST(UserSettings, SaveKeepsKeysThisVersionDoesNotKnow)
{
    const std::string path = TempPath("merge/settings.json");
    std::filesystem::remove_all(std::filesystem::path(path).parent_path());
    ASSERT_TRUE(settings::SaveFile(path, json::parse(R"({"a": {"count": 4, "future": true}, "zzz": {"x": 1}})")));
    settings::File file(path);
    Sample s;
    settings::Read(file.Load(), Rows(s));
    EXPECT_TRUE(file.Has("a", "count"));
    EXPECT_TRUE(file.Has("zzz", "x"));
    EXPECT_FALSE(file.Has("a", "on"));
    s.count = 5;
    json out;
    settings::Write(out, Rows(s));
    ASSERT_TRUE(file.Save(out));
    const json disk = settings::LoadFile(path);
    EXPECT_EQ(disk["a"]["count"], 5);
    EXPECT_EQ(disk["a"]["future"], true);
    EXPECT_EQ(disk["zzz"]["x"], 1);
    EXPECT_EQ(disk["b"]["rate"], s.rate);
}

// A launch-time override (an environment variable applied after the file was read) never
// reaches the file: load, apply the override, poll the autosave, the bytes are unchanged.
// A value the user then changes is saved as usual.
TEST(UserSettings, LaunchOverridesAreNeverAutosaved)
{
    const std::string path = TempPath("pins/settings.json");
    std::filesystem::remove_all(std::filesystem::path(path).parent_path());
    Sample user;
    user.count = 9;
    json mine;
    settings::Write(mine, Rows(user));
    ASSERT_TRUE(settings::SaveFile(path, mine));
    const auto bytes = [&] {
        std::ifstream f(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), {});
    };
    const std::string before = bytes();

    settings::File file(path);
    Sample s;
    settings::Read(file.Load(), Rows(s));
    const auto text = [&](const std::vector<settings::Pin>& pins) {
        json j;
        settings::Write(j, Rows(s));
        settings::ApplyPins(j, pins);
        return j;
    };
    const json loaded = text({});
    s.count = 2;                                       // BHR_SOMETHING=2 at launch
    s.rate  = 50.0;
    const std::vector<settings::Pin> pins = settings::DiffLeaves(loaded, text({}));
    ASSERT_EQ(pins.size(), 2u);
    EXPECT_EQ(pins[0].path, (std::vector<std::string>{"a", "count"}));

    settings::Autosave autosave(0.5);
    autosave.MarkWritten(text(pins).dump());
    for (double t = 0.0; t < 5.0; t += 0.25)
        EXPECT_FALSE(autosave.Poll(t, text(pins).dump())) << t;
    EXPECT_EQ(bytes(), before);
    EXPECT_EQ(text(pins)["a"]["count"], 9);            // the file keeps the user's value

    s.count = 6;                                       // the user moves the slider
    EXPECT_FALSE(autosave.Poll(10.0, text(pins).dump()));
    ASSERT_TRUE(autosave.Poll(11.0, text(pins).dump()));
    ASSERT_TRUE(file.Save(text(pins)));
    const json disk = settings::LoadFile(path);
    EXPECT_EQ(disk["a"]["count"], 6);
    EXPECT_EQ(disk["b"]["rate"], user.rate);           // still overridden: the stored value
}

TEST(UserSettings, AutosaveWaitsUntilTheValueRests)
{
    settings::Autosave a(1.0);
    a.MarkWritten("A");
    EXPECT_FALSE(a.Poll(0.0, "A"));                 // unchanged: nothing to do
    EXPECT_FALSE(a.Poll(1.0, "B"));                 // changed: wait
    EXPECT_FALSE(a.Poll(1.5, "C"));                 // still changing (a dragged slider)
    EXPECT_FALSE(a.Poll(2.2, "C"));                 // 0.7 s at rest
    EXPECT_TRUE(a.Poll(2.6, "C"));                  // 1.1 s at rest: write
    a.MarkWritten("C");
    EXPECT_FALSE(a.Poll(10.0, "C"));
    // Changed and changed back before the debounce: nothing is written.
    EXPECT_FALSE(a.Poll(11.0, "D"));
    EXPECT_FALSE(a.Poll(11.5, "C"));
    EXPECT_FALSE(a.Pending());
    EXPECT_FALSE(a.Poll(20.0, "C"));
}

// A settings file from an older version (legacy realtime post keys "bloom", "grain",
// "tonemap" as an int): every section still loads, and the post block goes through the
// shared reader.
TEST(UserSettings, LegacyRealtimeKeysFileStillLoads)
{
    const json j = json::parse(R"({
      "flight": {"gravity": false, "hudFrame": 1, "mouse": 4.0, "on": false, "thrust": 0.02},
      "hud": {"cockpit": true, "corner": true, "graphs": true, "page": "Disk"},
      "post": {"bloom": true, "bloomIntensity": 0.5, "exposureEV": -0.51, "grain": false,
               "grainStrength": 0.04, "on": true, "tonemap": 2}
    })");
    bool cockpit = false;
    std::string page;
    float thrust = 1.0f;
    const std::vector<settings::Row> rows = {
        {"hud", "cockpit", &cockpit}, {"hud", "page", &page}, {"flight", "thrust", &thrust, 0.0005, 2.0}};
    EXPECT_EQ(settings::Read(j, rows), 3);
    EXPECT_TRUE(cockpit);
    EXPECT_EQ(page, "Disk");
    EXPECT_NEAR(thrust, 0.02f, 1e-7f);

    post::PostProcessSettings ps;
    post::PostSettingsFromJson(j["post"], ps);
    EXPECT_NEAR(ps.exposureEV, -0.51f, 1e-6f);
    EXPECT_TRUE(ps.bloomEnable);
    EXPECT_FALSE(ps.grainEnable);
    // And it round-trips in the current form.
    post::PostProcessSettings back;
    post::PostSettingsFromJson(post::PostSettingsToJson(ps), back);
    EXPECT_TRUE(back == ps);
}

// A hand-edited post block with broken entries must not throw (the app reads it at start).
TEST(UserSettings, MalformedPostBlockDoesNotThrow)
{
    const json j = json::parse(R"({"exposureEV": "bright", "tonemap": 99, "flareLights": [5, {"uv": ["a", 0], "color": [1, 1, 1]},
                                   {"uv": [0.5, 0.5], "color": [1, null, 1]}, {"uv": [0.25, 0.75], "color": [1, 2, 3]}],
                                   "apertureBlades": 500})");
    post::PostProcessSettings ps;
    const post::PostProcessSettings d;
    EXPECT_NO_THROW(post::PostSettingsFromJson(j, ps));
    EXPECT_FLOAT_EQ(ps.exposureEV, d.exposureEV);
    EXPECT_EQ(static_cast<int>(ps.tonemap), 3);                  // clamped to the last tonemapper
    EXPECT_EQ(ps.apertureBlades, 16);
    ASSERT_EQ(ps.flareLightCount, 1);                            // only the valid entry
    EXPECT_FLOAT_EQ(ps.flareLightUV[0].x, 0.25f);
}

TEST(UserSettings, VrRigPersistsAndLaunchOverridesStayLocal)
{
    VrSettings vr;
    bool flight = false;
    std::vector<settings::Row> rows{{"flight", "on", &flight}};
    AppendVrSettingsRows(rows, vr);
    const auto snapshot = [&] {
        json j;
        settings::Write(j, rows);
        return j;
    };
    // An older file has no world scale. A launch override should leave
    // its default intact while a panel adjustment is saved.
    const json saved = {{"vr", {{"maxSteps", 8}, {"weakFieldM", 250.0}, {"turnRate", 360.0}}}};
    ASSERT_EQ(settings::Read(saved, rows), 3);
    const auto before = snapshot();
    flight = true;
    vr.worldScale = 10.0f;
    const auto pins = settings::DiffLeaves(before, snapshot());
    vr.panelDistM = 2.0f;
    vr.panelWidthM = 1.25f;
    auto updated = snapshot();
    settings::ApplyPins(updated, pins);
    EXPECT_EQ(updated["flight"]["on"], false);
    EXPECT_EQ(updated["vr"]["worldScale"], 1.0f);
    vr = VrSettings{};
    settings::Read(updated, rows);
    EXPECT_FLOAT_EQ(vr.panelDistM, 2.0f);
    EXPECT_FLOAT_EQ(vr.panelWidthM, 1.25f);
    EXPECT_EQ(vr.maxSteps, 8);
    EXPECT_FLOAT_EQ(vr.weakFieldM, 250.0f);
    EXPECT_FLOAT_EQ(vr.turnRate, 360.0f);
    vr.worldScale = 3.0f;
    updated = snapshot();
    settings::ApplyPins(updated, pins);
    EXPECT_EQ(updated["vr"]["worldScale"], 3.0f);
}

TEST(UserSettings, VrRigClampsHandEditedValues)
{
    VrSettings vr;
    std::vector<settings::Row> rows;
    AppendVrSettingsRows(rows, vr);
    const json j = {{"vr", {{"panelWidthM", -1}, {"panelDistM", 20}, {"worldScale", 0},
                            {"maxSteps", 1}, {"weakFieldM", -5}, {"turnRate", 500}}}};
    ASSERT_EQ(settings::Read(j, rows), 6);
    EXPECT_FLOAT_EQ(vr.panelWidthM, 0.6f);
    EXPECT_FLOAT_EQ(vr.panelDistM, 4.0f);
    EXPECT_FLOAT_EQ(vr.worldScale, 0.01f);
    EXPECT_EQ(vr.maxSteps, 8);
    EXPECT_FLOAT_EQ(vr.weakFieldM, kVrWeakFieldAuto);
    EXPECT_FLOAT_EQ(vr.turnRate, 360.0f);
}
