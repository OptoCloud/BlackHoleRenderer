// App/State/CameraMotion and App/State/EditWatch: what restarts the trace.

#include "App/State/CameraMotion.h"
#include "App/State/EditWatch.h"
#include "App/State/PreviewHold.h"
#include "BlackHole/BlackHoleParams.h"

#include <gtest/gtest.h>

using namespace bhr;

TEST(CameraMotion, FirstFrameThenOnlyRealMoves)
{
    CameraMotion m;
    Mat4 vp(1.0f);
    EXPECT_TRUE(CameraMoved(m, vp));    // nothing to compare with yet
    EXPECT_FALSE(CameraMoved(m, vp));   // the same view
    Mat4 nudged = vp;
    nudged[3][0] += 1e-6f;              // below the 1e-5 threshold: noise, not a move
    EXPECT_FALSE(CameraMoved(m, nudged));
    Mat4 moved = vp;
    moved[3][0] += 1e-3f;
    EXPECT_TRUE(CameraMoved(m, moved));
    EXPECT_FALSE(CameraMoved(m, moved)); // remembered
    m.havePrev = false;                  // a resize or scenario load forgets the view
    EXPECT_TRUE(CameraMoved(m, moved));
}

TEST(EditWatch, FirstCallThenOnlyEdits)
{
    EditWatch<GpuBlackHole> w;
    BlackHoleParams p;
    EXPECT_TRUE(Edited(w, SceneChangeKey(ToGpu(p))));
    EXPECT_FALSE(Edited(w, SceneChangeKey(ToGpu(p))));
    p.spin = 0.5;
    EXPECT_TRUE(Edited(w, SceneChangeKey(ToGpu(p))));
    EXPECT_FALSE(Edited(w, SceneChangeKey(ToGpu(p))));
}

TEST(EditWatch, NearStarBufferAddressIsNotAnEdit)
{
    EditWatch<GpuBlackHole> w;
    GpuBlackHole g = ToGpu(BlackHoleParams{});
    g.starfieldNear = Vec4(10.0f, 8.0f, 1234.0f, 1.0f);
    EXPECT_TRUE(Edited(w, SceneChangeKey(g)));
    g.starfieldNear.z = 5678.0f;        // the stars were rebuilt into another buffer slot
    g.starfieldNear.w = 2.0f;
    EXPECT_FALSE(Edited(w, SceneChangeKey(g)));
    g.starfieldNear.x = 20.0f;          // a different near-star radius is an edit
    EXPECT_TRUE(Edited(w, SceneChangeKey(g)));
}

TEST(CameraMotion, SlowDriftAddsUp)
{
    CameraMotion m;
    Mat4 vp(1.0f);
    EXPECT_TRUE(CameraMoved(m, vp));
    int moves = 0;
    for (int i = 1; i <= 100; ++i)      // 4e-6 per frame: each step is noise, the sum is not
    {
        vp[3][0] += 4e-6f;
        moves += CameraMoved(m, vp) ? 1 : 0;
    }
    EXPECT_GE(moves, 1);
    EXPECT_LE(moves, 40);
}

TEST(PreviewHold, SettlesAfterTwoFullDensityFramesAndWakesOnEveryChange)
{
    PreviewHoldState s;
    PreviewHoldIn in{.steps = 384};
    ASSERT_TRUE(PreviewKeyChanged(s, in));                 // first frame: unknown key
    in.needsReset = true;
    EXPECT_FALSE(PreviewSettled(s, in));
    PreviewTraced(s, false, 0.25f);
    in.needsReset = false;
    EXPECT_FALSE(PreviewKeyChanged(s, in));
    EXPECT_FALSE(PreviewSettled(s, in));                   // refining, not at full density
    PreviewTraced(s, false, 1.0f);
    EXPECT_FALSE(PreviewSettled(s, in));                   // one full frame
    PreviewTraced(s, false, 1.0f);
    EXPECT_TRUE(PreviewSettled(s, in));                    // two: rest
    EXPECT_TRUE(PreviewSettled(s, in));                    // and stays rested

    auto wakes = [&](PreviewHoldIn w) {
        PreviewHoldState t = s;
        t.fullFrames = 5;
        const bool keyChanged = PreviewKeyChanged(t, w);
        if (keyChanged)
            w.needsReset = true;                           // the caller restarts the tracer
        return !PreviewSettled(t, w) && t.fullFrames == 0;
    };
    PreviewHoldIn w = in;
    w.cameraMoved = true;   EXPECT_TRUE(wakes(w));
    w = in; w.paramsChanged = true; EXPECT_TRUE(wakes(w));
    w = in; w.needsReset = true;    EXPECT_TRUE(wakes(w));   // resize, mode flip, invalidate
    w = in; w.steps = 512;          EXPECT_TRUE(wakes(w));   // the step slider
    w = in; w.farCamera = true;     EXPECT_TRUE(wakes(w));   // float32 <-> far float64
    w = in; w.hold = false;         EXPECT_TRUE(wakes(w));   // setting off: trace every frame
    w.paused = true;                EXPECT_FALSE(wakes(w));  // Esc pause rests the GPU
}

TEST(PreviewHold, CameraMovingFrameDoesNotCountAsFull)
{
    PreviewHoldState s;
    PreviewTraced(s, false, 1.0f);
    PreviewTraced(s, true, 1.0f);
    EXPECT_EQ(s.fullFrames, 0u);
}
