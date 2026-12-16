// App/State/PostState: the per-frame post grade resolve and the timeline driver track.

#include "App/State/PostState.h"
#include "App/Timeline.h"

#include <gtest/gtest.h>

using namespace bhr;

namespace {

// Keys at 0 and 1 s with telemetry, 10 fps: 11 frames.
Timeline TelemetryTimeline()
{
    Timeline tl;
    tl.fps = 10.0;
    TimelineKey a;
    a.t = 0.0; a.pos = DVec3(30.0, 0.0, 0.0);
    a.hasTelemetry = true;
    a.telemetry.tidal_g = 1.0;
    TimelineKey b = a;
    b.t = 1.0; b.pos = DVec3(20.0, 0.0, 0.0);
    b.telemetry.tidal_g = 50.0;
    tl.AddKey(a);
    tl.AddKey(b);
    return tl;
}

} // namespace

TEST(PostState, AloneUsesTheFrameNumberAndOnlyRealChangesDirty)
{
    PostState s;
    (void)ResolvePost(s, false, 0.0, 7);
    EXPECT_FALSE(s.frameIn.drivers.sequence);
    EXPECT_EQ(s.frameIn.drivers.frame, 7u);
    s.dirty = false;
    // Another frame with the same settings: only the per-frame index moves, no re-grade.
    EXPECT_FALSE(ResolvePost(s, false, 0.0, 8));
    EXPECT_FALSE(s.dirty);
    s.settings.exposureEV += 1.0f;
    EXPECT_TRUE(ResolvePost(s, false, 0.0, 9));
    EXPECT_TRUE(s.dirty);
    EXPECT_FLOAT_EQ(s.resolved.exposureEV, s.settings.exposureEV);
}

TEST(PostState, TimelineDriversFollowTheSampleTime)
{
    const Timeline tl = TelemetryTimeline();
    PostState s;
    EnsurePostTrack(s, tl, BlackHoleParams{});
    ASSERT_EQ(static_cast<int>(s.track.frames.size()), tl.FrameCount());
    EXPECT_DOUBLE_EQ(s.track.fps, 10.0);
    (void)ResolvePost(s, true, 0.5, 123);     // the frame number is not used on a timeline
    EXPECT_TRUE(s.frameIn.drivers.sequence);
    EXPECT_EQ(s.frameIn.drivers.frame, 5u);   // 0.5 s at 10 fps
}

TEST(PostState, TrackIsRebuiltOnlyWhenTheTimelineChanges)
{
    Timeline tl = TelemetryTimeline();
    PostState s;
    EnsurePostTrack(s, tl, BlackHoleParams{});
    const uint64_t key = s.trackKey;
    s.track.frames.clear();                   // would be refilled by a rebuild
    EnsurePostTrack(s, tl, BlackHoleParams{});
    EXPECT_TRUE(s.track.frames.empty());      // unchanged: kept
    EXPECT_EQ(s.trackKey, key);
    TimelineKey c = tl.keys.back();
    c.t = 2.0;
    tl.AddKey(c);
    EnsurePostTrack(s, tl, BlackHoleParams{});
    EXPECT_NE(s.trackKey, key);
    EXPECT_EQ(static_cast<int>(s.track.frames.size()), tl.FrameCount());
}
