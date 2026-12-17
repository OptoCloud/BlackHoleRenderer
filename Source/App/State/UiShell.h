#pragma once

// App/State/UiShell.h - the GUI shell's state machine and visibility rules, with no ImGui, GLFW or
// renderer dependency, so the tests can walk every transition. Application keeps the state
// and does the side effects (cursor mode, saving, leaving render mode); the decisions are here.
//
//   Startup  the main menu; nothing is traced.
//   Fly      the view takes input; HUD overlays.
//   Menu     a side bar is open:
//              Pause  (Esc)  on the LEFT; rendering and movement stop (no tracing once the
//                            picture has settled, ship and timeline playback stand still,
//                            no camera input at all).
//              Adjust (Tab)  on the RIGHT; the view stays live, the ship keeps flying on the
//                            keyboard; the pointer belongs to the panel (no mouse look).
//   Render   render mode (R): a full-quality render is set up, traced and graded.
//
// Keys:  Esc  Fly -> Pause; Pause submenu -> Pause main list; Pause / Adjust -> Fly;
//             Render -> Fly (leaving render mode); nothing on the main menu.
//        Tab  Fly -> Adjust; Adjust -> Fly; Pause -> Adjust (live again); nothing elsewhere.

namespace bhr::shell {

enum class UiState { Startup, Fly, Menu, Render };
enum class MenuKind { Pause, Adjust };

struct State
{
    UiState  ui       = UiState::Startup;
    MenuKind kind     = MenuKind::Adjust;
    int      pauseSub = 0;          // pause menu page: 0 the main list, >0 a submenu
};

bool operator==(const State& a, const State& b);

// A focused text field or an open popup takes Esc / Tab first (the caller checks that).
State OnEsc(const State& s);
State OnTab(const State& s);

inline bool Paused(const State& s) { return s.ui == UiState::Menu && s.kind == MenuKind::Pause; }

// What the camera may take from the user this frame.
struct CameraInput
{
    bool keys      = false;   // free-fly movement / thrust keys (and the flight simulation runs)
    bool mouseLook = false;   // mouse deltas turn the free-fly camera or the ship
    bool orbitDrag = false;   // orbit camera drag and wheel (where the GUI leaves the pointer)
};
CameraInput CameraInputFor(const State& s, bool freefly, bool renderLocked);

// Whether the timeline playhead advances and the preview may trace (an unsettled
// preview still finishes refining before it holds).
inline bool TimeAdvances(const State& s) { return !Paused(s); }

// What the view draws over the picture.
struct OverlayInputs
{
    State s;
    bool  jobActive     = false;
    bool  realtime      = false;  // the progressive preview (or sky only) is on screen
    bool  playing       = false;  // timeline playback
    bool  timelineEmpty = true;
    bool  panelOpening  = false;  // a side bar is still sliding (open or closed)
};
bool PlaybackOverlayVisible(const OverlayInputs& in);   // the small playback strip (layout A)
bool TimelineDockVisible(const OverlayInputs& in);      // the transport dock (layout C)

// The pause bar is on the left, the adjustments on the right.
inline bool SideBarOnLeft(const State& s) { return s.kind == MenuKind::Pause; }

// Whether the last session (what "continue" on the main menu loads) is written: only an
// interactive desktop session that entered the render, after the user's settings were read
// (a start-up that failed before that has nothing to keep). Never a scripted run and never a
// VR run: the caller asks whether VR is active before it shuts VR down.
inline bool SavesSession(const State& s, bool scripted, bool vrActive, bool settingsLoaded)
{
    return s.ui != UiState::Startup && !scripted && !vrActive && settingsLoaded;
}

} // namespace bhr::shell
