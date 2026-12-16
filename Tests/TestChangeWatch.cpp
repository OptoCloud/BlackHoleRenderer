// App/State/CameraMotion and App/State/EditWatch: what restarts the trace.

#include "App/State/CameraMotion.h"
#include "App/State/EditWatch.h"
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
