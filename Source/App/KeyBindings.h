#pragma once

// App/KeyBindings.h - the rebindable keys: the list of actions, their current keys
// (user/keybinds.json), and the editor shown in the menus.

#include <imgui.h>

#include <string>

namespace bhr {

enum class Action : int
{
    Menu, RenderMode, QuickRender, Screenshot, Lock, Cockpit, Graphs,
    FreeFly, Orbit, Forward, Back, Left, Right, Up, Down, RollLeft, RollRight, Sprint, Fullscreen,
    Flight, Brake, Level, Stabilize, HudFrame, Adjust, Count
};

class KeyBindings
{
public:
    void Load();                    // defaults, then the user's file
    void Save() const;
    [[nodiscard]] ImGuiKey Key(Action a) const { return m_keys[static_cast<int>(a)]; }
    // True while the editor waits for a key press: the app must not act on keys then.
    [[nodiscard]] bool Rebinding() const { return m_rebind >= 0; }
    // The editor. Returns true when a key press was taken by it this frame.
    bool DrawEditor();
    // "text (Key)" with the action's CURRENT key, for buttons and checkboxes. The widget id
    // stays `text`, so rebinding a key does not reset the widget's state.
    [[nodiscard]] std::string Label(const char* text, Action a) const;

private:
    ImGuiKey m_keys[static_cast<int>(Action::Count)] = {};
    int      m_rebind = -1;         // action waiting for a key press, -1 = none
};

} // namespace bhr
