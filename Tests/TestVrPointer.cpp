// The hand pointer state machine (VR/PanelPointer.h): hover, the trigger gate, capture,
// right click, wheel, release on a lost pose, and the one-owner rule.

#include "VR/PanelPointer.h"

#include <gtest/gtest.h>

#include <array>
#include <cmath>

using namespace bhr;
using namespace bhr::vrpanel;

namespace {

constexpr uint32_t kPw = 1600, kPh = 800;

PanelView MenuPanel()
{
    PanelView p;
    p.visible = p.pointable = true;
    p.shape = Shape{1.6, 0.5, 0.0};
    p.pixelW = kPw;
    p.pixelH = kPh;
    return p;
}

std::array<PanelView, kPanelCount> Panels(const PanelView& menu = MenuPanel())
{
    std::array<PanelView, kPanelCount> a{};
    a[static_cast<size_t>(PanelId::Menu)] = menu;
    return a;
}

HandInput Pointing(double x, double y, float trigger = 0.0f)
{
    HandInput in;
    in.aimValid = true;
    in.aim.origin = DVec3(0, 0, 1.7);
    in.aim.dir = glm::normalize(DVec3(x, y, 0.0) - in.aim.origin);
    in.trigger = trigger;
    return in;
}

HandOutput Step(HandState& st, const HandInput& in, const std::array<PanelView, kPanelCount>& p, double dt = 1.0 / 90.0)
{
    return StepHand(st, in, std::span<const PanelView, kPanelCount>(p), 1, dt, Tuning{});
}

} // namespace

TEST(VrPointer, SchmittGate)
{
    const Tuning t;
    EXPECT_FALSE(SchmittStep(false, 0.59f, false, t));
    EXPECT_TRUE(SchmittStep(false, 0.6f, false, t));
    // Stays on between the release level and the press level, so a signal resting there does not chatter.
    const float mid = t.press * (1.0f - t.releaseFraction) + 0.01f;
    EXPECT_TRUE(SchmittStep(true, mid, false, t));
    EXPECT_FALSE(SchmittStep(false, mid, false, t));
    EXPECT_FALSE(SchmittStep(true, t.press * (1.0f - t.releaseFraction) - 0.01f, false, t));
    // The digital click works on its own.
    EXPECT_TRUE(SchmittStep(false, 0.0f, true, t));
    // A small press level still releases.
    Tuning small;
    small.press = 0.05f;
    EXPECT_FALSE(SchmittStep(true, 0.0f, false, small));
}

TEST(VrPointer, HoverEntersOnceAndTicks)
{
    HandState st;
    const auto panels = Panels();
    const HandOutput a = Step(st, Pointing(0.0, 0.0), panels);
    EXPECT_TRUE(a.onPanel);
    EXPECT_TRUE(a.entered);
    EXPECT_GT(a.hapticAmplitude, 0.0f);
    EXPECT_NEAR(a.pixel.x, 800.0, 1e-6);
    EXPECT_NEAR(a.pixel.y, 400.0, 1e-6);
    EXPECT_FALSE(a.left);
    const HandOutput b = Step(st, Pointing(0.1, 0.0), panels);
    EXPECT_TRUE(b.onPanel);
    EXPECT_FALSE(b.entered);
    EXPECT_EQ(b.hapticAmplitude, 0.0f);
    const HandOutput c = Step(st, Pointing(5.0, 0.0), panels);
    EXPECT_FALSE(c.onPanel);
    EXPECT_FALSE(c.left);
}

TEST(VrPointer, PressDragOffTheEdgeAndRelease)
{
    HandState st;
    const auto panels = Panels();
    Step(st, Pointing(0.0, 0.0), panels);
    const HandOutput press = Step(st, Pointing(0.5, 0.0, 1.0f), panels);
    EXPECT_TRUE(press.left);
    EXPECT_GT(press.hapticAmplitude, 0.0f);
    // Sweep off the panel: still captured, the pixel pinned to the edge.
    const HandOutput off = Step(st, Pointing(3.0, 0.0, 1.0f), panels);
    EXPECT_TRUE(off.onPanel);
    EXPECT_TRUE(off.left);
    EXPECT_FALSE(off.hasHit);
    EXPECT_GT(off.pixel.x, 1599.0);
    EXPECT_LT(off.pixel.x, 1600.0);
    // Release while off the panel: delivered at the last pixel.
    const HandOutput rel = Step(st, Pointing(3.0, 0.0, 0.0f), panels);
    EXPECT_TRUE(rel.onPanel);
    EXPECT_FALSE(rel.left);
    EXPECT_FALSE(rel.right);
    EXPECT_GT(rel.pixel.x, 1599.0);
    const HandOutput after = Step(st, Pointing(3.0, 0.0, 0.0f), panels);
    EXPECT_FALSE(after.onPanel);
}

TEST(VrPointer, NoPressWhenTheTriggerWasAlreadyHeldBeforeEntering)
{
    HandState st;
    const auto panels = Panels();
    Step(st, Pointing(5.0, 0.0, 1.0f), panels);
    const HandOutput in = Step(st, Pointing(0.0, 0.0, 1.0f), panels);
    EXPECT_TRUE(in.onPanel);
    EXPECT_FALSE(in.left);
    EXPECT_FALSE(in.right);
}

TEST(VrPointer, TriggerHysteresisHoldsTheButton)
{
    HandState st;
    const auto panels = Panels();
    Step(st, Pointing(0.0, 0.0, 0.7f), panels);
    EXPECT_TRUE(Step(st, Pointing(0.0, 0.0, 0.45f), panels).left);    // below press, above release
    EXPECT_FALSE(Step(st, Pointing(0.0, 0.0, 0.3f), panels).left);
}

TEST(VrPointer, ThumbOnTheStickMakesARightClickLatchedForThePress)
{
    HandState st;
    const auto panels = Panels();
    Step(st, Pointing(0.0, 0.0), panels);
    HandInput press = Pointing(0.0, 0.0, 1.0f);
    press.thumbTouch = true;
    const HandOutput a = Step(st, press, panels);
    EXPECT_TRUE(a.right);
    EXPECT_FALSE(a.left);
    HandInput lifted = Pointing(0.0, 0.0, 1.0f);
    lifted.thumbTouch = false;
    const HandOutput b = Step(st, lifted, panels);
    EXPECT_TRUE(b.right);
    EXPECT_FALSE(b.left);
}

TEST(VrPointer, LostPoseWhilePressedReleasesOnce)
{
    HandState st;
    const auto panels = Panels();
    Step(st, Pointing(0.2, 0.1), panels);
    Step(st, Pointing(0.2, 0.1, 1.0f), panels);
    HandInput lost;
    lost.aimValid = false;
    lost.trigger = 1.0f;
    const HandOutput rel = Step(st, lost, panels);
    EXPECT_TRUE(rel.onPanel);
    EXPECT_FALSE(rel.left);
    EXPECT_NEAR(rel.pixel.x, 800.0 + 0.2 / 1.6 * 1600.0, 1e-6);
    const HandOutput next = Step(st, lost, panels);
    EXPECT_FALSE(next.onPanel);
}

TEST(VrPointer, NearestOfTwoPanelsWins)
{
    auto panels = Panels();
    PanelView hud = MenuPanel();
    hud.trackingFromPanel[3] = DVec4(0, 0, 0.4, 1.0);     // in front of the menu
    panels[static_cast<size_t>(PanelId::Hud)] = hud;
    HandState st;
    const HandOutput o = Step(st, Pointing(0.0, 0.0), panels);
    EXPECT_EQ(o.panel, PanelId::Hud);
    EXPECT_NEAR(o.hitDistance, 1.3, 1e-9);
}

TEST(VrPointer, APanelOnTheHandIgnoresThatHandsRay)
{
    auto panels = Panels();
    panels[static_cast<size_t>(PanelId::Menu)].anchorHand = 1;
    HandState st;
    EXPECT_FALSE(Step(st, Pointing(0.0, 0.0), panels).onPanel);        // Step() steps hand 1
    const HandOutput other = StepHand(st, Pointing(0.0, 0.0), std::span<const PanelView, kPanelCount>(panels), 0, 0.01, Tuning{});
    EXPECT_TRUE(other.onPanel);
}

TEST(VrPointer, HiddenOrUnpointablePanelsAreIgnored)
{
    auto panels = Panels();
    panels[0].pointable = false;
    HandState st;
    const HandOutput a = Step(st, Pointing(0.0, 0.0), panels);
    EXPECT_FALSE(a.onPanel);
    EXPECT_FALSE(a.beamVisible);
    panels[0].pointable = true;
    panels[0].visible = false;
    EXPECT_FALSE(Step(st, Pointing(0.0, 0.0), panels).onPanel);
}

TEST(VrPointer, PanelHidingEndsAPress)
{
    auto panels = Panels();
    HandState st;
    Step(st, Pointing(0.0, 0.0), panels);
    EXPECT_TRUE(Step(st, Pointing(0.0, 0.0, 1.0f), panels).left);
    panels[0].visible = false;
    const HandOutput rel = Step(st, Pointing(0.0, 0.0, 1.0f), panels);
    EXPECT_FALSE(rel.left);
    EXPECT_TRUE(rel.onPanel);
}

TEST(VrPointer, WheelFollowsTheStickPerSecondNotPerFrame)
{
    const auto panels = Panels();
    for (const int frames : {60, 7, 240})
    {
        HandState st;
        HandInput in = Pointing(0.0, 0.0);
        in.stick.y = 1.0f;
        int total = 0;
        for (int i = 0; i < frames; ++i)
            total += Step(st, in, panels, 1.0 / frames).wheel;
        EXPECT_NEAR(total, 9, 1) << frames;
    }
    HandState st;
    HandInput in = Pointing(0.0, 0.0);
    in.stick.y = -1.0f;
    int total = 0;
    for (int i = 0; i < 60; ++i)
        total += Step(st, in, panels, 1.0 / 60.0).wheel;
    EXPECT_NEAR(total, -9, 1);
    in.stick.y = 0.1f;                  // inside the dead zone
    EXPECT_EQ(Step(st, in, panels).wheel, 0);
}

TEST(VrPointer, NoWheelWhileHeldDownOrOffThePanel)
{
    const auto panels = Panels();
    HandState st;
    HandInput in = Pointing(5.0, 0.0);
    in.stick.y = 1.0f;
    int total = 0;
    for (int i = 0; i < 90; ++i)
        total += Step(st, in, panels).wheel;
    EXPECT_EQ(total, 0);
}

TEST(VrPointer, BeamShowsWhileAPanelIsUpAndShortensAtTheHit)
{
    auto panels = Panels();
    HandState st;
    const HandOutput far = Step(st, Pointing(5.0, 0.0), panels);
    EXPECT_TRUE(far.beamVisible);
    EXPECT_DOUBLE_EQ(far.beamLength, Tuning{}.beamLengthM);
    HandInput close = Pointing(0.0, 0.0);
    close.aim.origin = DVec3(0, 0, 0.1);
    const HandOutput near = Step(st, close, panels);
    EXPECT_NEAR(near.beamLength, 0.1, 1e-9);
}

TEST(VrPointer, OwnerRule)
{
    std::array<HandOutput, 2> o{};
    EXPECT_EQ(PickMouseOwner(o, 1), 1);
    o[0].onPanel = true;
    EXPECT_EQ(PickMouseOwner(o, 1), 0);               // only the left hand is on a panel
    o[1].onPanel = true;
    EXPECT_EQ(PickMouseOwner(o, 1), 1);               // both: the previous owner keeps it
    o[0].entered = true;
    EXPECT_EQ(PickMouseOwner(o, 1), 0);               // the hand that moved on last takes it
    o[1].left = true;
    EXPECT_EQ(PickMouseOwner(o, 1), 1);               // a held button beats that
    o[1].left = false;
    o[0].entered = false;
    o[0].left = true;
    EXPECT_EQ(PickMouseOwner(o, 1), 0);               // the other hand pressing takes it when the owner holds nothing
    o[1].left = true;
    EXPECT_EQ(PickMouseOwner(o, 1), 1);               // the presser keeps it
}
