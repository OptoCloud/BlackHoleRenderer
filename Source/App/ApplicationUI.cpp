// GUI shell of the renderer app: the Startup / Fly / Menu states, the main menu
// (nothing is traced while it shows), the docked side panel, the fly-mode HUD
// with graphs, and scenarios. The per-tab panel contents live next to their
// features in Application.cpp.

#include "Application.h"
#include "UI/UiKit.h"
#include "UI/PauseMenu.h"
#include "Utils/Log.h"
#include "Physics/KerrSchild.h"
#include "AppUtil.h"
#include "UserSettings.h"
#include "PlaybackStrip.h"
#include "Assets/ExrWriter.h"
#include "ScenarioIO.h"
#include "App/Ui/UiHelpers.h"

#include <imgui.h>
#include <implot.h>
#include <nlohmann/json.hpp>
#include <nfd.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include "PostProcessCore/PostSettingsJson.h"

#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <variant>
#include <fstream>

namespace bhr {

namespace {

} // namespace

// ============================================================================
// State
// ============================================================================
void Application::SetUiState(UiState s)
{
    if (s == m_uiState)
        return;
    m_uiState = s;
    SaveSettings();
    m_firstMouse = true;     // no camera jump from the cursor mode change
    if (s == UiState::Fly)
        m_hintUntil = glfwGetTime() + 5.0;
    if (s == UiState::Startup)
        m_menuPage = MenuPage::Home;
}

void Application::ApplyShell(const shell::State& next)
{
    const shell::State cur = ShellState();
    if (next == cur)
        return;
    if (cur.ui == UiState::Render && next.ui != UiState::Render)
        ExitRenderStudio();                 // restores the preview, then leaves to Fly
    m_menuKind = next.kind;
    m_pauseSub = next.pauseSub;
    SetUiState(next.ui);
}

// ============================================================================
// Side panel (Menu state): docked to the right edge above the status bar.
// ============================================================================
bool Application::BeginSidePanel()
{
    const bool open = m_uiState == UiState::Menu;
    const float dt = std::min(m_timer.DeltaTime(), 0.05f);
    m_panelAnim = std::clamp(m_panelAnim + (open ? dt : -dt) * 7.0f, 0.0f, 1.0f);
    m_panelWidthPx = 0.0f;
    if (m_panelAnim <= 0.0f)
        return false;

    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ui::Scale();
    // The pause menu slides in from the left, the adjustments from the right.
    const bool left = shell::SideBarOnLeft(ShellState());
    const float w = ui::SideBarWidth(left, vp->Size.x, sc);
    const float e = 1.0f - (1.0f - m_panelAnim) * (1.0f - m_panelAnim);   // ease-out
    m_panelWidthPx = left ? 0.0f : w * e;       // only the right panel takes room from the view's widgets
    ImGui::SetNextWindowPos(ImVec2(left ? vp->Pos.x - w + w * e : vp->Pos.x + vp->Size.x - w * e, vp->Pos.y));
    ImGui::SetNextWindowSize(ImVec2(w, vp->Size.y - StatusBarHeight()));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##sidepanel", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();

    if (m_menuKind == MenuKind::Pause)
    {
        DrawPauseMenu();
        ImGui::End();
        return false;
    }

    ui::Caption("Adjustments");
    const char* resume = "Resume (Esc)";
    const float bw = ImGui::CalcTextSize(resume).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SameLine(ImGui::GetWindowWidth() - bw - ImGui::GetStyle().WindowPadding.x);
    if (ImGui::SmallButton(resume))
        SetUiState(UiState::Fly);

    // Search: narrows the groups below to the ones whose name or contents match.
    ImGui::SetNextItemWidth(m_panelFilter[0] ? -34.0f * sc : -FLT_MIN);
    ImGui::InputTextWithHint("##search", "Search settings (spin, bloom, timeline ...)", m_panelFilter, sizeof(m_panelFilter));
    if (m_panelFilter[0])
    {
        ImGui::SameLine();
        if (ImGui::Button("x", ImVec2(-FLT_MIN, 0)))
            m_panelFilter[0] = 0;
    }
    // Pages: one group at a time, so nothing important sits below a long scroll.
    // A search text overrides the pages and lists every matching group.
    if (!m_panelFilter[0])
    {
        const char* pages[] = {"Renderer", "Flight", "Camera", "Black Hole", "Disk", "Objects", "Sky", "Post FX", "Timeline", "Stats", "VR"};
        bool found = false;
        for (const char* p : pages)
            if (m_panelPage == p && (std::strcmp(p, "VR") != 0 || m_vr.IsActive())) found = true;
        if (!found) m_panelPage = "Renderer";
        const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        const ImGuiStyle& st = ImGui::GetStyle();
        bool first = true;
        for (const char* p : pages)
        {
            if (std::strcmp(p, "VR") == 0 && !m_vr.IsActive()) continue;
            const float bw2 = ImGui::CalcTextSize(p).x + st.FramePadding.x * 2.0f;
            if (!first)
            {
                const float next = ImGui::GetItemRectMax().x + st.ItemSpacing.x + bw2;
                if (next < right) ImGui::SameLine();
            }
            first = false;
            const bool sel = m_panelPage == p;
            if (sel) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if (ImGui::Button(p)) m_panelPage = p;
            if (sel) ImGui::PopStyleColor();
        }
    }
    ImGui::Spacing();
    // The page scrolls if it must; the header, the search box and the page row stay put.
    ImGui::BeginChild("##groups", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_None);
    return true;
}

void Application::EndSidePanel()
{
    ImGui::EndChild();
    ImGui::End();
}

// One collapsible group of the inspector. With a search text, only groups whose
// name or keyword list matches are shown, and they are opened.
bool Application::PageIs(const char* name) const
{
    return m_panelFilter[0] != 0 || m_panelPage == name;
}

bool Application::BeginPanelGroup(const char* name, const char* pages)
{
    struct Keys { const char* name; const char* words; };
    static const Keys keys[] = {
        {"Flight",     "flight thrusters thrust gravity rcs stabilised spin damping time rate hud reference prograde ship"},
        {"Renderer",   "render mode quality progressive preview full draft final debug view exposure bloom lock analytic shadow background job gpu share budget size offscreen"},
        {"Black Hole", "mass spin influence step supersample ssaa disk inner outer temperature emission thickness scattering plasma ring gain contrast opacity winding gap sun object mesh shape star companion sky exposure dust nebula hover observer velocity isco horizon"},
        {"VR",         "headset fps target budget density world scale recenter panel hud controller turn"},
        {"Camera",     "pose position rotation yaw pitch roll fov orbit telemetry speed tidal copy"},
        {"Timeline",   "keys playhead playback record loop fps spline sequence frames file"},
        {"Sky",        "layout equirect cubemap faces procedural starfield regenerate"},
        {"Post FX",    "tonemap aces agx exposure gamma bloom flare aperture blades diffraction ghosts anamorphic grain point lights"},
        {"Stats",      "fps frame gpu passes timing"},
    };
    auto lower = [](std::string s) { for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch))); return s; };
    if (m_panelFilter[0])
    {
        const std::string f = lower(m_panelFilter);
        std::string hay = lower(name);
        for (const Keys& k : keys)
            if (std::strcmp(k.name, name) == 0) hay += std::string(" ") + k.words;
        // Every word typed has to appear somewhere in the group's name or keywords.
        size_t start = 0;
        while (start < f.size())
        {
            size_t end = f.find(' ', start);
            if (end == std::string::npos) end = f.size();
            if (end > start && hay.find(f.substr(start, end - start)) == std::string::npos)
                return false;
            start = end + 1;
        }
        ImGui::SetNextItemOpen(true, ImGuiCond_Always);
    }
    else
    {
        // No search: only the chosen page, without a header.
        bool mine = m_panelPage == name;
        if (!mine && pages)
        {
            const std::string list = std::string("|") + pages + "|";
            mine = list.find("|" + m_panelPage + "|") != std::string::npos;
        }
        if (!mine)
            return false;
        ImGui::PushID(name);
        return true;
    }

    ImGui::PushFont(ui::GetFonts().bold, 0.0f);
    const bool open = ImGui::CollapsingHeader(name);
    ImGui::PopFont();
    if (!open)
        return false;
    ImGui::PushID(name);      // groups repeat labels (Exposure EV, Tonemap, Bloom ...)
    ImGui::Spacing();
    return true;
}

void Application::EndPanelGroup()
{
    ImGui::Spacing();
    ImGui::PopID();
}

// ============================================================================
// Key bindings
// ============================================================================
void Application::DrawKeybindsEditor()
{
    if (m_binds.DrawEditor())
        m_inputFrame = ImGui::GetFrameCount();      // that press was for the editor, not for the app
}

void Application::ShowToast(std::string text, double seconds)
{
    m_toast = std::move(text);
    m_toastUntil = glfwGetTime() + seconds;
}

} // namespace bhr
