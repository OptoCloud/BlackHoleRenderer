// App/State/PostState: the per-frame post grade resolve and the timeline driver track.

#include "App/State/PostState.h"
#include "App/Timeline.h"

#include <gtest/gtest.h>

#include <vector>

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

// A failed readback (empty) must not grade a black frame and mark it clean: nothing is
// graded, the output keeps the previous grade and dirty stays set so the next frame retries.
TEST(PostState, FailedReadbackGradesNothingAndStaysDirty)
{
    PostState s;
    ASSERT_TRUE(s.cpu.Init(4, 2));
    std::vector<uint16_t> lit(4 * 2 * 4, 0x3C00);          // 1.0 everywhere
    ASSERT_TRUE(GradeReadback(s, lit, 7));
    EXPECT_FALSE(s.dirty);
    const std::vector<geo::Half4> graded(s.cpu.OutputBuffer(), s.cpu.OutputBuffer() + 8);
    ASSERT_NE(graded[0].x, 0);                             // a lit frame grades to non-black

    s.dirty = true;                                        // a new convergence
    EXPECT_FALSE(GradeReadback(s, {}, 8));                 // the readback failed
    EXPECT_TRUE(s.dirty);
    EXPECT_EQ(s.resolved.frameIndex, 7u);
    for (size_t i = 0; i < graded.size(); ++i)
        EXPECT_EQ(s.cpu.OutputBuffer()[i].x, graded[i].x) << i;

    std::vector<uint16_t> partial(lit.size() - 4, 0);      // not a whole frame: refused too
    EXPECT_FALSE(GradeReadback(s, partial, 9));
    EXPECT_TRUE(s.dirty);
}
