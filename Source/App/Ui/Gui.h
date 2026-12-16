#pragma once

// App/Ui/Gui.h - the GUI's own state: what the menus, panels and HUD keep between frames
// (pages, fields, toasts, history graphs), the key bindings, the main-menu background and
// the frame's command queue. The application owns one (by pointer, so ImGui stays out of
// App/Application.h) and hands its parts to the panels; nothing outside the GUI and the
// application's input and command steps reads it.

#include "App/KeyBindings.h"
#include "App/Ui/SkyUi.h"
#include "App/Ui/UiCommands.h"
#include "App/Ui/UiState.h"
#include "UI/GuiTexture.h"

namespace bhr {

struct Gui
{
    StartupUI       startup;
    ShellUiState    shellUi;        // main-menu page, render-mode step
    FilesUiState    files;          // scene-mesh path field
    HudState        hud;
    SidePanelState  panel;
    TimelineUiState timelineUi;     // file fields of the Timeline group
    SkyUIState      sky;            // the Sky panel
    GuiTexture      menuBg;         // main-menu background still
    KeyBindings     binds;          // user/keybinds.json
    UiCommands      cmds;           // what the GUI asked for this frame (run after the GUI)
};

} // namespace bhr
