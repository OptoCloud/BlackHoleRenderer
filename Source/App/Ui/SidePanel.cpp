// Side panel (Menu state): docked to the right edge above the status bar (the pause
// menu on the left), with the page row, the search box and the panel groups.

#include "App/Application.h"
#include "App/Ui/Panels.h"
#include "VR/VRSystem.h"
#include "App/Ui/UiHelpers.h"
#include "UI/UiKit.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

namespace bhr {

// ============================================================================
// Side panel (Menu state): docked to the right edge above the status bar.
// ============================================================================
bool Application::BeginSidePanel(const UiView& view)
{
    const bool open = m_shell.ui == UiState::Menu;
    const float dt = std::min(m_timer.DeltaTime(), 0.05f);
    m_panel.anim = std::clamp(m_panel.anim + (open ? dt : -dt) * 7.0f, 0.0f, 1.0f);
    m_panel.widthPx = 0.0f;
    if (m_panel.anim <= 0.0f)
        return false;

    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ui::Scale();
    // The pause menu slides in from the left, the adjustments from the right.
    const bool left = shell::SideBarOnLeft(ShellState());
    const float w = ui::SideBarWidth(left, vp->Size.x, sc);
    const float e = 1.0f - (1.0f - m_panel.anim) * (1.0f - m_panel.anim);   // ease-out
    m_panel.widthPx = left ? 0.0f : w * e;       // only the right panel takes room from the view's widgets
    ui::BeginDocked("##sidepanel", ImVec2(left ? vp->Pos.x - w + w * e : vp->Pos.x + vp->Size.x - w * e, vp->Pos.y),
                    ImVec2(w, vp->Size.y - StatusBarHeight()));

    if (m_shell.kind == MenuKind::Pause)
    {
        DrawPauseMenu(view, m_shell, m_startup, m_hud, m_binds, m_input, m_uiCmds);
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
    ImGui::SetNextItemWidth(m_panel.filter[0] ? -34.0f * sc : -FLT_MIN);
    ImGui::InputTextWithHint("##search", "Search settings (spin, bloom, timeline ...)", m_panel.filter, sizeof(m_panel.filter));
    if (m_panel.filter[0])
    {
        ImGui::SameLine();
        if (ImGui::Button("x", ImVec2(-FLT_MIN, 0)))
            m_panel.filter[0] = 0;
    }
    // Pages: one group at a time, so nothing important sits below a long scroll.
    // A search text overrides the pages and lists every matching group.
    if (!m_panel.filter[0])
    {
        const char* pages[] = {"Renderer", "Flight", "Camera", "Black Hole", "Disk", "Objects", "Sky", "Post FX", "Timeline", "Stats", "VR"};
        bool found = false;
        for (const char* p : pages)
            if (m_panel.page == p && (std::strcmp(p, "VR") != 0 || m_vr->IsActive())) found = true;
        if (!found) m_panel.page = "Renderer";
        const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        const ImGuiStyle& st = ImGui::GetStyle();
        bool first = true;
        for (const char* p : pages)
        {
            if (std::strcmp(p, "VR") == 0 && !m_vr->IsActive()) continue;
            const float bw2 = ImGui::CalcTextSize(p).x + st.FramePadding.x * 2.0f;
            if (!first)
            {
                const float next = ImGui::GetItemRectMax().x + st.ItemSpacing.x + bw2;
                if (next < right) ImGui::SameLine();
            }
            first = false;
            const bool sel = m_panel.page == p;
            if (sel) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if (ImGui::Button(p)) m_panel.page = p;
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
    return m_panel.filter[0] != 0 || m_panel.page == name;
}

bool Application::BeginPanelGroup(const char* name, const char* pages)
{
    struct Keys { const char* name; const char* words; };
    static const Keys keys[] = {
        {"Flight",     "flight thrusters thrust gravity rcs stabilised spin damping time rate hud reference prograde ship"},
        {"Renderer",   "render mode quality progressive preview full draft final debug view exposure dither banding bloom lock analytic shadow background job gpu share budget size offscreen"},
        {"Black Hole", "mass spin influence step supersample ssaa disk inner outer temperature emission thickness scattering plasma ring gain contrast opacity winding gap sun object mesh shape star companion sky exposure dust nebula hover observer velocity isco horizon"},
        {"VR",         "headset fps target budget density world scale recenter panel hud controller turn"},
        {"Camera",     "pose position rotation yaw pitch roll fov orbit telemetry speed tidal copy"},
        {"Timeline",   "keys playhead playback record loop fps spline sequence frames file"},
        {"Sky",        "layout equirect cubemap faces procedural starfield regenerate"},
        {"Post FX",    "tonemap aces agx exposure gamma bloom flare aperture blades diffraction ghosts anamorphic grain point lights"},
        {"Stats",      "fps frame gpu passes timing"},
    };
    auto lower = [](std::string s) { for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch))); return s; };
    if (m_panel.filter[0])
    {
        const std::string f = lower(m_panel.filter);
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
        bool mine = m_panel.page == name;
        if (!mine && pages)
        {
            const std::string list = std::string("|") + pages + "|";
            mine = list.find("|" + m_panel.page + "|") != std::string::npos;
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

void Application::DrawNearestStars()
{
    if (!ImGui::TreeNode("Nearest stars"))
        return;
    const auto stars = m_nearStars.Nearest(m_scene.nav.GalaxyModelPositionPc(), m_scene.nav.GalaxyToTierMatrix(), 8);
    if (stars.empty())
        ImGui::TextDisabled("No generated stars here (outside the galaxy, or the starfield is off).");
    for (size_t i = 0; i < stars.size(); ++i)
    {
        const universe::NearStarInfo& s = stars[i];
        char dist[48];
        if (s.distPc < 0.01)
            std::snprintf(dist, sizeof(dist), "%.1f AU", s.distPc * universe::kAuPerPc);
        else
            std::snprintf(dist, sizeof(dist), "%.2f pc (%.2f ly)", s.distPc, s.distPc * 3.26156);
        ImGui::PushID(static_cast<int>(i));
        ImGui::Text("%s  %c  %.3g Lsun  %.0f K", universe::StarDesignation(s.id).c_str(), s.cls, s.lum, s.temp);
        ImGui::SameLine();
        ImGui::TextDisabled("%s", dist);
        ImGui::SameLine();
        if (ImGui::SmallButton("Fly to"))
            FlyToStar(s);
        ImGui::PopID();
    }
    ImGui::TreePop();
}

} // namespace bhr
