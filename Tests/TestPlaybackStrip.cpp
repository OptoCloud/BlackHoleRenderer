// Timeline-playback strip (App/PlaybackStrip): small, at the bottom, clear of the
// centre of the frame, event names that never overlap. Also the key "name" in timeline files.

#include "App/Ui/PlaybackStrip.h"
#include "App/Timeline.h"

#include <gtest/gtest.h>

#include <filesystem>

using namespace bhr;
using namespace bhr::playback;

namespace {
StripInput Input(float w, float h, float scale, int cells)
{
    StripInput in;
    in.viewW = w;
    in.viewH = h;
    in.scale = scale;
    in.duration = 60.0;
    in.playhead = 21.0;
    in.keyTimes = {0.0, 10.0, 20.0, 21.5, 23.0, 40.0, 60.0};
    in.keyNames = {"LAUNCH", "", "PERIAPSIS", "ISCO CROSSING", "PHOTON SPHERE", "", "ESCAPE"};
    in.cells = cells;
    return in;
}
} // namespace

// "Size it down hard": at 720p and 1080p, at scale 1 and 2 where the window allows, the
// strip stays in a band at the bottom (top at 86 % of the height or lower), within the middle
// 40 % of the width, and the middle of the frame is untouched.
TEST(PlaybackStrip, SmallAndAtTheBottom)
{
    struct Case { float w, h, scale; };
    for (const Case c : {Case{1280, 720, 1.0f}, Case{1920, 1080, 1.0f}, Case{1920, 1080, 1.5f}, Case{2560, 1440, 2.0f}})
    {
        for (int cells : {0, 3})
        {
            SCOPED_TRACE(std::to_string(c.w) + "x" + std::to_string(c.h) + " @" + std::to_string(c.scale) + " cells " + std::to_string(cells));
            const StripLayout L = LayoutStrip(Input(c.w, c.h, c.scale, cells));
            EXPECT_GE(L.top, c.h * 0.86f);
            EXPECT_LE(L.bottom, c.h);
            EXPECT_GE(L.left, c.w * 0.30f);
            EXPECT_LE(L.right, c.w * 0.70f);
            EXPECT_LE(L.bottom - L.top, 0.14f * c.h);
        }
    }
}

TEST(PlaybackStrip, ThinMarksAndSmallNumerals)
{
    const StripLayout L = LayoutStrip(Input(1280, 720, 1.0f, 3));
    EXPECT_LE(L.lineThickness, 1.0f);
    EXPECT_LE(L.keyRadius, 2.0f);
    EXPECT_LE(L.headRadius, 4.0f);
    EXPECT_LE(L.valueSize, 14.0f);
    EXPECT_LE(L.tplusSize, 11.0f);
    EXPECT_LE(L.labelSize, 9.0f);
    // Numerals sit above the T+ readout, which sits above the line.
    EXPECT_LT(L.captionY + L.captionSize, L.tplusY);
    EXPECT_LT(L.tplusY + L.tplusSize, L.lineY);
    ASSERT_EQ(L.cellX.size(), 3u);
    EXPECT_FLOAT_EQ(L.cellX[1], (L.lineX0 + L.lineX1) * 0.5f);
}

TEST(PlaybackStrip, PlayheadAndKeysOnTheLine)
{
    const StripLayout L = LayoutStrip(Input(1280, 720, 1.0f, 0));
    ASSERT_EQ(L.keyX.size(), 7u);
    EXPECT_FLOAT_EQ(L.keyX.front(), L.lineX0);
    EXPECT_FLOAT_EQ(L.keyX.back(), L.lineX1);
    EXPECT_NEAR(L.headX, L.lineX0 + (L.lineX1 - L.lineX0) * 21.0f / 60.0f, 1e-3f);
    EXPECT_EQ(FormatTPlus(65.25), "T+ 01:05.2");
    EXPECT_EQ(FormatTPlus(-1.0), "T+ 00:00.0");
}

TEST(PlaybackStrip, EventNamesNeverOverlapAndTheNearestWins)
{
    const StripLayout L = LayoutStrip(Input(1280, 720, 1.0f, 0));
    ASSERT_FALSE(L.labels.empty());
    for (size_t i = 1; i < L.labels.size(); ++i)
        EXPECT_GT(L.labels[i].x, L.labels[i - 1].x + L.labels[i - 1].w) << i;
    // Unnamed keys get no label; the key nearest the playhead (21.5 s) always has its name.
    bool nearest = false;
    for (const StripLabel& lab : L.labels)
    {
        EXPECT_FALSE(lab.key == 1 || lab.key == 5);
        nearest = nearest || lab.key == 3;
        EXPECT_GE(lab.x, L.lineX0);
        EXPECT_LE(lab.x + lab.w, L.lineX1 + 0.5f);
        EXPECT_EQ(lab.passed, Input(1280, 720, 1.0f, 0).keyTimes[lab.key] <= 21.0);
    }
    EXPECT_TRUE(nearest);
}

TEST(PlaybackStrip, KeyNamesRoundTripInTimelineFiles)
{
    Timeline tl;
    TimelineKey a, b;
    a.t = 0.0;
    a.name = "launch";
    b.t = 5.0;
    tl.AddKey(a);
    tl.AddKey(b);
    const std::string path = (std::filesystem::temp_directory_path() / "bhr_named_keys.json").string();
    std::string err;
    ASSERT_TRUE(tl.Save(path, err)) << err;
    Timeline back;
    ASSERT_TRUE(back.Load(path, BlackHoleParams{}, err)) << err;
    ASSERT_EQ(back.keys.size(), 2u);
    EXPECT_EQ(back.keys[0].name, "launch");
    EXPECT_EQ(back.keys[1].name, "");
}
