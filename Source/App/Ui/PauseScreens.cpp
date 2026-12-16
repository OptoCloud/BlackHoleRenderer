// Pause menu (Esc) and its submenus: scenario files, presets, overlays.

#include "App/AppUtil.h"
#include "App/KeyBindings.h"
#include "App/Presets.h"
#include "App/State/DesktopInput.h"
#include "App/State/UiShell.h"
#include "App/Ui/Panels.h"
#include "App/Ui/UiCommands.h"
#include "App/Ui/UiHelpers.h"
#include "App/Ui/UiState.h"
#include "App/Ui/UiView.h"
#include "UI/PauseMenu.h"
#include "UI/UiKit.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace bhr {

// ---------------------------------------------------------------------------
// Pause menu (Esc): contents of the side bar. Session actions as wide buttons, the
// rest behind submenus. The adjustment pages are on Tab.
// ---------------------------------------------------------------------------
void DrawKeybindsEditor(KeyBindings& binds, DesktopInput& input)
{
    if (binds.DrawEditor())
        input.inputFrame = ImGui::GetFrameCount();      // that press was for the editor, not for the app
}

void DrawPauseMenu(const UiView& v, shell::State& shellState, StartupUI& startup, HudState& hud, KeyBindings& binds,
                   DesktopInput& input, UiCommands& cmds)
{
    auto saveTo = [&cmds](const std::string& path) { (void)cmds.Push(cmd::SaveScenario{path, cmd::Report::Toast}); };

    if (shellState.pauseSub != 0)
    {
        const char* titles[] = {"", "Scenario files", "Presets", "Key bindings", "Overlays"};
        if (ImGui::Button("< Back"))
            shellState.pauseSub = 0;
        ImGui::SameLine();
        ui::Caption(titles[std::clamp(shellState.pauseSub, 0, 4)]);
        ImGui::Spacing();
        ImGui::BeginChild("##pausesub", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_None);
        if (shellState.pauseSub == 3) DrawKeybindsEditor(binds, input);
        else                 DrawScenarioPanel(v, shellState.pauseSub == 1 ? 1 : shellState.pauseSub == 2 ? 2 : 3, startup, hud, binds, cmds);
        ImGui::EndChild();
        return;
    }

    const std::string resume = binds.Label("Resume", Action::Menu);
    const std::string adjust = binds.Label("Adjustments", Action::Adjust);
    const std::string render = binds.Label("Render mode", Action::RenderMode);
    ui::PauseMenuView view;
    view.resume = resume.c_str();
    view.adjust = adjust.c_str();
    view.render = render.c_str();
    view.saveTooltip = startup.savePath;
    view.renderDisabled = v.jobActive || v.vrActive;
    view.exitDisabled = v.renderLocked;
    view.vr = v.vrActive;
    switch (ui::DrawPauseMenuMain(view))
    {
        case ui::PauseAction::None: break;
        case ui::PauseAction::Resume:     (void)cmds.Push(cmd::ApplyShell{shell::OnEsc(shellState)}); break;
        case ui::PauseAction::Adjust:     (void)cmds.Push(cmd::ApplyShell{shell::OnTab(shellState)}); break;
        case ui::PauseAction::RenderMode: (void)cmds.Push(cmd::EnterRenderStudio{}); break;
        case ui::PauseAction::Save:       saveTo(TrimPath(startup.savePath)); break;
        case ui::PauseAction::SaveAs:
        {
            const std::string path = OpenJsonDialog(true);
            if (!path.empty())
            {
                CopyTo(startup.savePath, path);
                saveTo(path);
            }
            break;
        }
        case ui::PauseAction::ScenarioFiles: shellState.pauseSub = 1; break;
        case ui::PauseAction::Presets:       shellState.pauseSub = 2; break;
        case ui::PauseAction::KeyBindings:   shellState.pauseSub = 3; break;
        case ui::PauseAction::Overlays:      shellState.pauseSub = 4; break;
        case ui::PauseAction::ExitVR:        (void)cmds.Push(cmd::Relaunch{VrLaunch::Off}); break;
        case ui::PauseAction::ExitToMenu:    (void)cmds.Push(cmd::ExitToMenu{}); break;
        case ui::PauseAction::ExitToDesktop: (void)cmds.Push(cmd::Quit{}); break;
    }
}

// Bodies of the pause menu's submenus: 1 scenario files, 2 presets, 3 overlays.
void DrawScenarioPanel(const UiView& v, int part, StartupUI& startup, HudState& hud, const KeyBindings& binds, UiCommands& cmds)
{
    if (part == 1)
    {
    ImGui::TextWrapped("A scenario stores the black hole, disk, sky and object settings, the camera pose "
                       "and the render settings in one file.");

    ImGui::SeparatorText("Save");
    ImGui::InputText("File##save", startup.savePath, sizeof(startup.savePath));
    auto save = [&cmds](const std::string& path) { (void)cmds.Push(cmd::SaveScenario{path, cmd::Report::Status}); };
    if (ImGui::Button("Save scenario"))
        save(TrimPath(startup.savePath));
    ImGui::SameLine();
    if (ImGui::Button("Save as..."))
    {
        const std::string path = OpenJsonDialog(true);
        if (!path.empty())
        {
            CopyTo(startup.savePath, path);
            save(path);
        }
    }

    ImGui::SeparatorText("Load");
    ImGui::BeginDisabled(v.renderLocked);
    ImGui::InputText("File##load", startup.loadPath, sizeof(startup.loadPath));
    auto load = [&cmds](const std::string& path) { (void)cmds.Push(cmd::LoadScenario{path}); };
    if (ImGui::Button("Load scenario") && startup.loadPath[0])
        load(TrimPath(startup.loadPath));
    ImGui::SameLine();
    if (ImGui::Button("Browse..."))
    {
        const std::string path = OpenJsonDialog(false);
        if (!path.empty())
        {
            CopyTo(startup.loadPath, path);
            load(path);
        }
    }
    if (!startup.recents.empty())
    {
        ImGui::Spacing();
        ImGui::TextDisabled("Recent");
        for (size_t i = 0; i < startup.recents.size(); ++i)
        {
            const std::string path = startup.recents[i];
            const std::string title = FileStem(path) + "##recent" + std::to_string(i);
            if (ui::ListRow(title.c_str(), path.c_str()))
            {
                load(path);
                break;      // one per frame (the load reorders the list)
            }
        }
    }

    ImGui::EndDisabled();
    }
    else if (part == 2)
    {
    ImGui::BeginDisabled(v.renderLocked);
    for (int i = 0; i < PresetCount(); ++i)
        if (ui::ListRow(PresetName(i), PresetNote(i)))
            (void)cmds.Push(cmd::ApplyPreset{i});   // also reports "Preset: <name>"
    ImGui::EndDisabled();

    }
    else
    {
    ImGui::Checkbox(binds.Label("Graphs", Action::Graphs).c_str(), &hud.showStats);
    }
    if (!startup.status.empty())
    {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", startup.status.c_str());
    }

}

} // namespace bhr
