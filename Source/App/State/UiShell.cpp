#include "App/State/UiShell.h"

namespace bhr::shell {

bool operator==(const State& a, const State& b)
{
    return a.ui == b.ui && a.kind == b.kind && a.pauseSub == b.pauseSub;
}

State OnEsc(const State& s)
{
    State n = s;
    switch (s.ui)
    {
        case UiState::Startup:
            break;
        case UiState::Render:
            n.ui = UiState::Fly;
            break;
        case UiState::Fly:
            n.ui = UiState::Menu;
            n.kind = MenuKind::Pause;
            n.pauseSub = 0;
            break;
        case UiState::Menu:
            if (s.kind == MenuKind::Pause && s.pauseSub != 0)
                n.pauseSub = 0;                     // back out of a submenu first
            else
                n.ui = UiState::Fly;
            break;
    }
    return n;
}

State OnTab(const State& s)
{
    State n = s;
    if (s.ui == UiState::Fly || (s.ui == UiState::Menu && s.kind == MenuKind::Pause))
    {
        n.ui = UiState::Menu;
        n.kind = MenuKind::Adjust;
        n.pauseSub = 0;
    }
    else if (s.ui == UiState::Menu)
        n.ui = UiState::Fly;
    return n;
}

CameraInput CameraInputFor(const State& s, bool freefly, bool renderLocked)
{
    CameraInput in;
    if (s.ui == UiState::Startup || s.ui == UiState::Render || renderLocked || Paused(s))
        return in;                                  // nothing moves
    const bool adjust = s.ui == UiState::Menu;      // Tab: the panel has the pointer
    if (freefly)
    {
        in.keys = true;
        in.mouseLook = !adjust;
    }
    else
        in.orbitDrag = true;                        // the GUI still takes the pointer over its panel
    return in;
}

bool PlaybackOverlayVisible(const OverlayInputs& in)
{
    return in.s.ui == UiState::Fly && !in.panelOpening && !in.jobActive && in.realtime && in.playing && !in.timelineEmpty;
}

bool TimelineDockVisible(const OverlayInputs& in)
{
    return in.s.ui == UiState::Menu && in.s.kind == MenuKind::Adjust && !in.jobActive;
}

} // namespace bhr::shell
