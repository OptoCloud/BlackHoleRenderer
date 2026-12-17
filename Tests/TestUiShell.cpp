// GUI shell (App/UiShell): the Esc / Tab state machine, what Esc pauses and Tab does not,
// and when the playback strip and the timeline dock show. No window, no GPU.

#include "App/State/UiShell.h"

#include <gtest/gtest.h>

using namespace bhr::shell;

namespace {
State Fly()        { return {UiState::Fly, MenuKind::Adjust, 0}; }
State PauseMain()  { return {UiState::Menu, MenuKind::Pause, 0}; }
State PauseSub(int i) { return {UiState::Menu, MenuKind::Pause, i}; }
State Adjust()     { return {UiState::Menu, MenuKind::Adjust, 0}; }
State Startup()    { return {UiState::Startup, MenuKind::Adjust, 0}; }
State Render()     { return {UiState::Render, MenuKind::Adjust, 0}; }
} // namespace

TEST(UiShell, EscOpensThePauseBarAndClosesIt)
{
    EXPECT_EQ(OnEsc(Fly()), PauseMain());
    EXPECT_EQ(OnEsc(PauseMain()).ui, UiState::Fly);
    EXPECT_TRUE(Paused(OnEsc(Fly())));
    EXPECT_TRUE(SideBarOnLeft(OnEsc(Fly())));
}

TEST(UiShell, EscBacksOutOfASubmenuFirst)
{
    for (int sub = 1; sub <= 4; ++sub)
    {
        const State s = OnEsc(PauseSub(sub));
        EXPECT_EQ(s, PauseMain()) << sub;
        EXPECT_EQ(OnEsc(s).ui, UiState::Fly);
    }
}

TEST(UiShell, EscClosesAdjustmentsAndLeavesRenderMode)
{
    EXPECT_EQ(OnEsc(Adjust()).ui, UiState::Fly);
    EXPECT_EQ(OnEsc(Render()).ui, UiState::Fly);
    EXPECT_EQ(OnEsc(Startup()), Startup());          // the main menu has its own Quit
}

TEST(UiShell, TabTogglesAdjustmentsAndUnpauses)
{
    EXPECT_EQ(OnTab(Fly()), Adjust());
    EXPECT_FALSE(SideBarOnLeft(OnTab(Fly())));       // right-hand panel
    EXPECT_EQ(OnTab(Adjust()).ui, UiState::Fly);
    // From the pause bar (or one of its submenus) Tab goes to the live adjustments.
    EXPECT_EQ(OnTab(PauseMain()), Adjust());
    EXPECT_EQ(OnTab(PauseSub(3)), Adjust());
    EXPECT_FALSE(Paused(OnTab(PauseMain())));
    // Nothing on the main menu or in render mode.
    EXPECT_EQ(OnTab(Startup()), Startup());
    EXPECT_EQ(OnTab(Render()), Render());
}

TEST(UiShell, OnlyThePauseBarPauses)
{
    EXPECT_TRUE(Paused(PauseMain()));
    EXPECT_TRUE(Paused(PauseSub(2)));
    EXPECT_FALSE(Paused(Adjust()));
    EXPECT_FALSE(Paused(Fly()));
    EXPECT_FALSE(Paused(Render()));
    EXPECT_FALSE(TimeAdvances(PauseMain()));          // timeline playback stands still
    EXPECT_TRUE(TimeAdvances(Adjust()));
    EXPECT_TRUE(TimeAdvances(Fly()));
}

TEST(UiShell, CameraInputPerState)
{
    // Fly: everything.
    CameraInput c = CameraInputFor(Fly(), true, false);
    EXPECT_TRUE(c.keys);
    EXPECT_TRUE(c.mouseLook);
    // Tab: the ship keeps flying on the keyboard; the pointer belongs to the panel.
    c = CameraInputFor(Adjust(), true, false);
    EXPECT_TRUE(c.keys);
    EXPECT_FALSE(c.mouseLook);
    EXPECT_TRUE(CameraInputFor(Adjust(), false, false).orbitDrag);
    // Esc: nothing moves, in free-fly or orbit.
    for (bool freefly : {true, false})
    {
        c = CameraInputFor(PauseMain(), freefly, false);
        EXPECT_FALSE(c.keys || c.mouseLook || c.orbitDrag) << freefly;
    }
    // Render lock, render mode and the main menu: nothing either.
    c = CameraInputFor(Fly(), true, true);
    EXPECT_FALSE(c.keys || c.mouseLook || c.orbitDrag);
    c = CameraInputFor(Render(), true, false);
    EXPECT_FALSE(c.keys || c.mouseLook || c.orbitDrag);
    c = CameraInputFor(Startup(), false, false);
    EXPECT_FALSE(c.keys || c.mouseLook || c.orbitDrag);
}

TEST(UiShell, PlaybackStripOnlyWhileATimelinePlaysInFlight)
{
    OverlayInputs in;
    in.s = Fly();
    in.realtime = true;
    in.playing = true;
    in.timelineEmpty = false;
    EXPECT_TRUE(PlaybackOverlayVisible(in));

    OverlayInputs x = in; x.playing = false;        EXPECT_FALSE(PlaybackOverlayVisible(x));
    x = in; x.timelineEmpty = true;                  EXPECT_FALSE(PlaybackOverlayVisible(x));
    x = in; x.realtime = false;                      EXPECT_FALSE(PlaybackOverlayVisible(x));   // a full render is on screen
    x = in; x.jobActive = true;                      EXPECT_FALSE(PlaybackOverlayVisible(x));
    x = in; x.s = PauseMain();                       EXPECT_FALSE(PlaybackOverlayVisible(x));
    x = in; x.s = Adjust();                          EXPECT_FALSE(PlaybackOverlayVisible(x));   // the dock shows instead
    x = in; x.panelOpening = true;                   EXPECT_FALSE(PlaybackOverlayVisible(x));
    x = in; x.s = Render();                          EXPECT_FALSE(PlaybackOverlayVisible(x));
}

TEST(UiShell, TimelineDockOnlyWithTheAdjustments)
{
    OverlayInputs in;
    in.s = Adjust();
    EXPECT_TRUE(TimelineDockVisible(in));
    in.jobActive = true;
    EXPECT_FALSE(TimelineDockVisible(in));
    in.jobActive = false;
    // Never with the pause bar, so the two cannot overlap at any window size.
    for (int sub = 0; sub <= 4; ++sub)
    {
        in.s = PauseSub(sub);
        EXPECT_FALSE(TimelineDockVisible(in)) << sub;
    }
    in.s = Fly();
    EXPECT_FALSE(TimelineDockVisible(in));
}

// Every key sequence from Fly ends in a consistent state: a submenu only inside the pause
// bar, and Esc gets back to Fly in one press (two from a submenu).
TEST(UiShell, AnyKeySequenceStaysConsistent)
{
    for (int code = 0; code < (1 << 10); ++code)
    {
        State s = Fly();
        for (int i = 0; i < 10; ++i)
        {
            s = (code >> i) & 1 ? OnTab(s) : OnEsc(s);
            if (s.pauseSub != 0)
                EXPECT_TRUE(Paused(s));
            EXPECT_TRUE(s.ui == UiState::Fly || s.ui == UiState::Menu);
        }
        int presses = 0;
        while (s.ui != UiState::Fly && presses < 3) { s = OnEsc(s); ++presses; }
        EXPECT_EQ(s.ui, UiState::Fly);
        EXPECT_LE(presses, 1);
        EXPECT_EQ(OnEsc(OnEsc(PauseSub(code % 4 + 1))).ui, UiState::Fly);   // a submenu: two
    }
}

// The last session is the desktop's: written only from an interactive desktop session that
// entered the render, after the settings were read. A VR run asks before VR shuts down (the
// shutdown order once cleared the flag first and every VR run overwrote the desktop session).
TEST(UiShell, OnlyAnInteractiveDesktopSessionSavesTheSession)
{
    for (const State& s : {Fly(), PauseMain(), Adjust(), Render()})
    {
        EXPECT_TRUE(SavesSession(s, false, false, true));
        EXPECT_FALSE(SavesSession(s, true, false, true));    // headless job, BHR_SHOT
        EXPECT_FALSE(SavesSession(s, false, true, true));    // VR run
        EXPECT_FALSE(SavesSession(s, false, false, false));  // start-up failed before the load
    }
    EXPECT_FALSE(SavesSession(Startup(), false, false, true));   // quit from the main menu
}
