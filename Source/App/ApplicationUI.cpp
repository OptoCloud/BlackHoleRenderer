// GUI shell of the renderer app: switching between the Startup / Fly / Menu / Render
// states, the key bindings editor and toasts. The GUI itself lives in Ui/ (main menu,
// side panel, pause menu, render mode, HUD, timeline, stats), the files it reads and
// writes in SettingsIO.cpp and ScenarioIO.cpp, and the per-tab panel contents next to
// their features in Application.cpp.

#include "Application.h"

#include <imgui.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <string>
#include <utility>

namespace bhr {

// ============================================================================
// State
// ============================================================================
void Application::SetUiState(UiState s)
{
    if (s == m_shell.ui)
        return;
    m_shell.ui = s;
    SaveSettings();
    m_input.firstMouse = true;     // no camera jump from the cursor mode change
    if (s == UiState::Fly)
        m_hud.hintUntil = glfwGetTime() + 5.0;
    if (s == UiState::Startup)
        m_shellUi.menuPage = MenuPage::Home;
}

void Application::ApplyShell(const shell::State& next)
{
    const shell::State cur = ShellState();
    if (next == cur)
        return;
    if (cur.ui == UiState::Render && next.ui != UiState::Render)
        ExitRenderStudio();                 // restores the preview, then leaves to Fly
    m_shell.kind = next.kind;
    m_shell.pauseSub = next.pauseSub;
    SetUiState(next.ui);
}

// ============================================================================
// Key bindings
// ============================================================================
void Application::DrawKeybindsEditor()
{
    if (m_binds.DrawEditor())
        m_input.inputFrame = ImGui::GetFrameCount();      // that press was for the editor, not for the app
}

void Application::ShowToast(std::string text, double seconds)
{
    m_hud.toast = std::move(text);
    m_hud.toastUntil = glfwGetTime() + seconds;
}

} // namespace bhr
