// App/State/TimelinePlayer: the timeline transport (play, loop, stop, seek, record) and
// applying a sample to an explicit camera and parameter set.

#include "App/State/TimelinePlayer.h"
#include "Scene/Camera.h"

#include <gtest/gtest.h>

using namespace bhr;

namespace {

// Two keys, 0 s and 4 s, moving along x.
Timeline TwoKeys()
{
    Timeline tl;
    TimelineKey a;
    a.t = 0.0; a.pos = DVec3(10.0, 0.0, 0.0); a.fovY = 1.0;
    TimelineKey b = a;
    b.t = 4.0; b.pos = DVec3(20.0, 0.0, 0.0);
    b.params.spin = 0.3;
    tl.AddKey(a);
    tl.AddKey(b);
    return tl;
}

} // namespace

TEST(TimelinePlayer, PlaysAndStopsAtTheEnd)
{
    const Timeline tl = TwoKeys();
    TimelinePlayer p;
    TogglePlay(p, tl.Duration());
    EXPECT_TRUE(p.playing);
    PlayerStep s = Advance(p, tl, 1.5, 0.0);
    EXPECT_TRUE(s.apply);
    EXPECT_DOUBLE_EQ(s.t, 1.5);
    s = Advance(p, tl, 3.0, 0.0);               // past the end, no loop
    EXPECT_TRUE(s.apply);
    EXPECT_DOUBLE_EQ(s.t, 4.0);
    EXPECT_FALSE(p.playing);
    s = Advance(p, tl, 1.0, 0.0);               // stopped: nothing to show
    EXPECT_FALSE(s.apply);
    TogglePlay(p, tl.Duration());               // from the end it starts over
    EXPECT_TRUE(p.playing);
    EXPECT_DOUBLE_EQ(p.playhead, 0.0);
}

TEST(TimelinePlayer, LoopWraps)
{
    const Timeline tl = TwoKeys();
    TimelinePlayer p;
    p.loop = true;
    TogglePlay(p, tl.Duration());
    const PlayerStep s = Advance(p, tl, 5.0, 0.0);
    EXPECT_TRUE(p.playing);
    EXPECT_DOUBLE_EQ(s.t, 1.0);
}

TEST(TimelinePlayer, EmptyTimelineDoesNotPlay)
{
    const Timeline tl;
    TimelinePlayer p;
    p.playing = true;
    EXPECT_FALSE(Advance(p, tl, 0.5, 0.0).apply);
    EXPECT_DOUBLE_EQ(p.playhead, 0.0);
}

TEST(TimelinePlayer, SeekAndStopPause)
{
    TimelinePlayer p;
    p.playing = true;
    Seek(p, 2.5);
    EXPECT_FALSE(p.playing);
    EXPECT_DOUBLE_EQ(p.playhead, 2.5);
    p.playing = true;
    StopAt0(p);
    EXPECT_FALSE(p.playing);
    EXPECT_DOUBLE_EQ(p.playhead, 0.0);
}

TEST(TimelinePlayer, RecordAddsAKeyEveryInterval)
{
    const Timeline tl;
    TimelinePlayer p;
    p.recording      = true;
    p.recordInterval = 0.25;
    p.recordStart    = 100.0;   // wall clock when recording began
    p.recordOffset   = 2.0;     // appended after an existing timeline
    PlayerStep s = Advance(p, tl, 0.0, 100.0);
    EXPECT_TRUE(s.addKey);
    EXPECT_DOUBLE_EQ(s.t, 2.0);
    s = Advance(p, tl, 0.0, 100.1);             // too soon for the next key
    EXPECT_FALSE(s.addKey);
    EXPECT_NEAR(p.playhead, 2.1, 1e-12);       // 100.1 - 100 is not exact in double
    s = Advance(p, tl, 0.0, 100.3);
    EXPECT_TRUE(s.addKey);
    EXPECT_FALSE(s.apply);                      // recording never plays back
}

TEST(TimelinePlayer, ApplySamplePosesTheGivenCameraAndParams)
{
    const Timeline tl = TwoKeys();
    TimelinePlayer p;
    Camera cam;
    BlackHoleParams params;
    params.spin = 0.9;
    ApplySample(p, tl, 4.0, cam, params);
    EXPECT_NEAR(cam.GetWorldPosition().x, 20.0, 1e-9);
    EXPECT_DOUBLE_EQ(params.spin, 0.3);         // the timeline animates the parameters
    EXPECT_DOUBLE_EQ(p.sampleTime, 4.0);

    Timeline still = TwoKeys();
    still.animateParams = false;
    params.spin = 0.9;
    ApplySample(p, still, 4.0, cam, params);
    EXPECT_DOUBLE_EQ(params.spin, 0.9);         // left alone
}

TEST(TimelinePlayer, TelemetryOnlyWhileTheCameraStaysAtTheSample)
{
    Timeline tl = TwoKeys();
    TimelinePlayer p;
    p.sampleHasTelemetry = true;
    p.samplePos = DVec3(15.0, 0.0, 0.0);
    EXPECT_EQ(SampleTelemetryAt(p, tl, DVec3(15.0, 0.0, 0.0)), &p.sampleTelemetry);
    EXPECT_EQ(SampleTelemetryAt(p, tl, DVec3(15.001, 0.0, 0.0)), nullptr);   // the user moved
    p.sampleHasTelemetry = false;
    EXPECT_EQ(SampleTelemetryAt(p, tl, DVec3(15.0, 0.0, 0.0)), nullptr);
}
