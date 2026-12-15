// Pause menu (Esc) and its submenus: scenario files, presets, overlays.

#include "App/Application.h"
#include "App/Ui/UiHelpers.h"
#include "UI/UiKit.h"

#include <imgui.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "App/AppUtil.h"
#include "UI/PauseMenu.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>

namespace bhr {

// ---------------------------------------------------------------------------
// Pause menu (Esc): contents of the side bar. Session actions as wide buttons, the
// rest behind submenus. The adjustment pages are on Tab.
// ---------------------------------------------------------------------------
void Application::DrawPauseMenu()
{
    auto saveTo = [this](const std::string& path) {
        std::string err;
        if (SaveScenario(path, err)) { ShowToast("Saved " + path, 3.5); AddRecent(path); }
        else                         ShowToast("Save failed: " + err, 3.5);
    };

    if (m_pauseSub != 0)
    {
        const char* titles[] = {"", "Scenario files", "Presets", "Key bindings", "Overlays"};
        if (ImGui::Button("< Back"))
            m_pauseSub = 0;
        ImGui::SameLine();
        ui::Caption(titles[std::clamp(m_pauseSub, 0, 4)]);
        ImGui::Spacing();
        ImGui::BeginChild("##pausesub", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_None);
        if (m_pauseSub == 3) DrawKeybindsEditor();
        else                 DrawScenarioPanel(m_pauseSub == 1 ? 1 : m_pauseSub == 2 ? 2 : 3);
        ImGui::EndChild();
        return;
    }

    const std::string resume = m_binds.Label("Resume", Action::Menu);
    const std::string adjust = m_binds.Label("Adjustments", Action::Adjust);
    const std::string render = m_binds.Label("Render mode", Action::RenderMode);
    ui::PauseMenuView view;
    view.resume = resume.c_str();
    view.adjust = adjust.c_str();
    view.render = render.c_str();
    view.saveTooltip = m_startup.savePath;
    view.renderDisabled = JobActive() || m_vr.IsActive();
    view.exitDisabled = RenderLocked();
    view.vr = m_vr.IsActive();
    switch (ui::DrawPauseMenuMain(view))
    {
        case ui::PauseAction::None: break;
        case ui::PauseAction::Resume:     ApplyShell(shell::OnEsc(ShellState())); break;
        case ui::PauseAction::Adjust:     ApplyShell(shell::OnTab(ShellState())); break;
        case ui::PauseAction::RenderMode: EnterRenderStudio(); break;
        case ui::PauseAction::Save:       saveTo(TrimPath(m_startup.savePath)); break;
        case ui::PauseAction::SaveAs:
        {
            const std::string path = OpenJsonDialog(true);
            if (!path.empty())
            {
                std::snprintf(m_startup.savePath, sizeof(m_startup.savePath), "%s", path.c_str());
                saveTo(path);
            }
            break;
        }
        case ui::PauseAction::ScenarioFiles: m_pauseSub = 1; break;
        case ui::PauseAction::Presets:       m_pauseSub = 2; break;
        case ui::PauseAction::KeyBindings:   m_pauseSub = 3; break;
        case ui::PauseAction::Overlays:      m_pauseSub = 4; break;
        case ui::PauseAction::ExitVR:
            m_relaunch = true;
            m_relaunchVR = VRRequest::Off;
            glfwSetWindowShouldClose(m_window.GetHandle(), GLFW_TRUE);
            break;
        case ui::PauseAction::ExitToMenu:
        {
            SaveSession();
            std::error_code ec;
            m_startup.hasLastSession = std::filesystem::exists(kLastSession, ec);
            m_startup.status.clear();
            SetUiState(UiState::Startup);
            break;
        }
        case ui::PauseAction::ExitToDesktop:
            glfwSetWindowShouldClose(m_window.GetHandle(), GLFW_TRUE);
            break;
    }
}

// Bodies of the pause menu's submenus: 1 scenario files, 2 presets, 3 overlays.
void Application::DrawScenarioPanel(int part)
{
    if (part == 1)
    {
    ImGui::TextWrapped("A scenario stores the black hole, disk, sky and object settings, the camera pose "
                       "and the render settings in one file.");

    ImGui::SeparatorText("Save");
    ImGui::InputText("File##save", m_startup.savePath, sizeof(m_startup.savePath));
    auto save = [this](const std::string& path) {
        std::string err;
        if (SaveScenario(path, err)) { m_startup.status = "Saved " + path; AddRecent(path); }
        else                         m_startup.status = "Save failed: " + err;
    };
    if (ImGui::Button("Save scenario"))
        save(TrimPath(m_startup.savePath));
    ImGui::SameLine();
    if (ImGui::Button("Save as..."))
    {
        const std::string path = OpenJsonDialog(true);
        if (!path.empty())
        {
            std::snprintf(m_startup.savePath, sizeof(m_startup.savePath), "%s", path.c_str());
            save(path);
        }
    }

    ImGui::SeparatorText("Load");
    ImGui::BeginDisabled(RenderLocked());
    ImGui::InputText("File##load", m_startup.loadPath, sizeof(m_startup.loadPath));
    auto load = [this](const std::string& path) {
        std::string err;
        if (LoadScenario(path, err)) { m_startup.status = "Loaded " + path; AddRecent(path); }
        else                         m_startup.status = "Load failed: " + err;
    };
    if (ImGui::Button("Load scenario") && m_startup.loadPath[0])
        load(TrimPath(m_startup.loadPath));
    ImGui::SameLine();
    if (ImGui::Button("Browse..."))
    {
        const std::string path = OpenJsonDialog(false);
        if (!path.empty())
        {
            std::snprintf(m_startup.loadPath, sizeof(m_startup.loadPath), "%s", path.c_str());
            load(path);
        }
    }
    if (!m_startup.recents.empty())
    {
        ImGui::Spacing();
        ImGui::TextDisabled("Recent");
        for (size_t i = 0; i < m_startup.recents.size(); ++i)
        {
            const std::string path = m_startup.recents[i];
            const std::string title = FileStem(path) + "##recent" + std::to_string(i);
            if (ui::ListRow(title.c_str(), path.c_str()))
            {
                load(path);
                break;      // the list was reordered
            }
        }
    }

    ImGui::EndDisabled();
    }
    else if (part == 2)
    {
    ImGui::BeginDisabled(RenderLocked());
    for (int i = 0; i < PresetCount(); ++i)
        if (ui::ListRow(PresetName(i), PresetNote(i)))
        {
            ApplyPreset(i);
            m_startup.status = std::string("Preset: ") + PresetName(i);
        }
    ImGui::EndDisabled();

    }
    else
    {
    ImGui::Checkbox(m_binds.Label("Graphs", Action::Graphs).c_str(), &m_showStats);
    }
    if (!m_startup.status.empty())
    {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", m_startup.status.c_str());
    }

}

} // namespace bhr
