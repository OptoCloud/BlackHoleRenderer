// The desktop pointer step (App/State/DesktopInput.h): motion since the last frame, the
// wheel consumed once, no jump after a re-seed, and who may steer the camera.

#include "App/State/DesktopInput.h"

#include <gtest/gtest.h>

using namespace bhr;

TEST(DesktopInput, FirstSampleSeedsTheOriginWithoutMotion)
{
    DesktopInput in;
    const MouseStep s = StepMouse(in, {100.0, 50.0}, {});
    EXPECT_EQ(s.dx, 0.0);
    EXPECT_EQ(s.dy, 0.0);
    EXPECT_FALSE(in.firstMouse);
    const MouseStep t = StepMouse(in, {103.0, 46.0}, {});
    EXPECT_EQ(t.dx, 3.0);
    EXPECT_EQ(t.dy, -4.0);
    EXPECT_TRUE(t.cameraInput);
}

TEST(DesktopInput, WheelTicksAreConsumedOnceAndWithheldFromTheGui)
{
    DesktopInput in;
    in.scrollDelta = 2.0;
    EXPECT_EQ(StepMouse(in, {}, {}).scroll, 2.0);
    EXPECT_EQ(StepMouse(in, {}, {}).scroll, 0.0);

    in.scrollDelta = 3.0;
    EXPECT_EQ(StepMouse(in, {}, {.uiMouse = true}).scroll, 0.0);   // over the GUI: dropped
    EXPECT_EQ(in.scrollDelta, 0.0);
}

TEST(DesktopInput, SimulatedHeadsetIgnoresTheMouse)
{
    DesktopInput in;
    in.scrollDelta = 1.0;
    (void)StepMouse(in, {0.0, 0.0}, {});
    in.scrollDelta = 1.0;
    const MouseStep s = StepMouse(in, {40.0, 30.0}, {.simVR = true});
    EXPECT_EQ(s.dx, 0.0);
    EXPECT_EQ(s.dy, 0.0);
    EXPECT_EQ(s.scroll, 0.0);
    EXPECT_EQ(in.lastMouseX, 40.0);   // the origin still follows the pointer
}

TEST(DesktopInput, NoCameraInputReseedsSoResumingDoesNotJump)
{
    DesktopInput in;
    (void)StepMouse(in, {0.0, 0.0}, {});
    EXPECT_FALSE(StepMouse(in, {10.0, 0.0}, {.cameraInput = false}).cameraInput);
    EXPECT_TRUE(in.firstMouse);
    const MouseStep s = StepMouse(in, {500.0, 300.0}, {});   // pointer moved a lot meanwhile
    EXPECT_EQ(s.dx, 0.0);
    EXPECT_EQ(s.dy, 0.0);
}

TEST(DesktopInput, BlockedLookZeroesMotionButKeepsTheWheel)
{
    DesktopInput in;
    (void)StepMouse(in, {0.0, 0.0}, {});
    in.scrollDelta = 1.0;
    const MouseStep s = StepMouse(in, {7.0, 9.0}, {.lookBlocked = true});
    EXPECT_EQ(s.dx, 0.0);
    EXPECT_EQ(s.dy, 0.0);
    EXPECT_EQ(s.scroll, 1.0);
    EXPECT_TRUE(s.cameraInput);
    EXPECT_TRUE(in.firstMouse);
}
