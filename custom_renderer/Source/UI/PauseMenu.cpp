#include "UI/PauseMenu.h"
#include "UI/UiKit.h"

#include <algorithm>
#include <cmath>

namespace bhr::ui {

float SideBarWidth(bool left, float viewportWidth, float scale)
{
    return std::min((left ? 320.0f : 440.0f) * scale, viewportWidth * 0.9f);
}

float StatusBarHeight(float scale) { return std::round(26.0f * scale); }

PauseAction DrawPauseMenuMain(const PauseMenuView& v)
{
    const float sc = Scale();
    const ImGuiStyle& st = ImGui::GetStyle();
    const float lineH = ImGui::GetTextLineHeight();
    const float availY = ImGui::GetContentRegionAvail().y;

    // Full layout: one button per row (11 rows), a subtitle and separated groups. When the
    // window is too short for that even with frame-high buttons (a 720p window at 200 %),
    // the compact layout pairs related buttons (8 rows), drops the subtitle and tightens
    // the spacing.
    auto fits = [&](int rows, float header, float gaps, float sy, float minH) {
        return availY - header - gaps - rows * sy >= rows * minH;
    };
    const float headerFull = ImGui::GetTextLineHeightWithSpacing() * 2.0f + st.ItemSpacing.y;
    const float gapsFull = 3.0f * (3.0f * st.ItemSpacing.y + 1.0f);
    const bool compact = !fits(11, headerFull, gapsFull, st.ItemSpacing.y, ImGui::GetFrameHeight());
    const float sy = compact ? std::max(2.0f, 3.0f * sc) : st.ItemSpacing.y;
    const int rows = compact ? 8 : 11;
    const float header = compact ? ImGui::GetTextLineHeight() + sy : headerFull;
    const float gaps = compact ? 3.0f * (1.0f + sy) : gapsFull;
    const float minH = compact ? lineH + 4.0f * sc : ImGui::GetFrameHeight();
    const float h = std::floor(std::clamp((availY - header - gaps) / rows - sy, minH, 36.0f * sc));
    const ImVec2 bsz(-FLT_MIN, h);
    const float half = (ImGui::GetContentRegionAvail().x - st.ItemSpacing.x) * 0.5f;
    const ImVec2 hsz(std::floor(half), h);

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(st.ItemSpacing.x, sy));
    PauseAction act = PauseAction::None;
    auto pick = [&](bool clicked, PauseAction a) { if (clicked) act = a; };
    auto gap = [compact] { if (!compact) ImGui::Spacing(); ImGui::Separator(); if (!compact) ImGui::Spacing(); };
    // Two buttons side by side in the compact layout, one per row otherwise.
    auto pair = [&](const char* a, PauseAction pa, const char* atip, const char* b, PauseAction pb) {
        pick(ImGui::Button(a, compact ? hsz : bsz), pa);
        if (atip && *atip) ImGui::SetItemTooltip("%s", atip);
        if (compact) ImGui::SameLine();
        pick(ImGui::Button(b, compact ? hsz : bsz), pb);
    };

    Caption("Paused");
    if (!compact)
    {
        ImGui::TextDisabled("Rendering and flight are on hold.");
        ImGui::Spacing();
    }
    pick(AccentButton(v.resume, bsz), PauseAction::Resume);
    pick(ImGui::Button(v.adjust, bsz), PauseAction::Adjust);
    ImGui::SetItemTooltip("Renderer, flight, camera, black hole, disk, objects, sky, post FX, timeline.\n"
                          "The view stays live while they are open.");
    ImGui::BeginDisabled(v.renderDisabled);
    pick(ImGui::Button(v.render, bsz), PauseAction::RenderMode);
    ImGui::EndDisabled();

    gap();
    pair("Save", PauseAction::Save, v.saveTooltip, "Save as...", PauseAction::SaveAs);
    pair("Scenario files  >", PauseAction::ScenarioFiles, "Load a scenario, recent files, file names.",
         "Presets  >", PauseAction::Presets);

    gap();
    pair("Key bindings  >", PauseAction::KeyBindings, nullptr, "Overlays  >", PauseAction::Overlays);

    gap();
    ImGui::BeginDisabled(v.exitDisabled);
    if (v.vr)
    {
        pick(ImGui::Button("Exit VR", bsz), PauseAction::ExitVR);
        ImGui::SetItemTooltip("Restarts the renderer on the desktop, at the main menu.");
    }
    else
        pick(ImGui::Button("Exit to main menu", bsz), PauseAction::ExitToMenu);
    ImGui::EndDisabled();
    pick(DangerButton("Exit to desktop", bsz), PauseAction::ExitToDesktop);
    ImGui::PopStyleVar();
    return act;
}

} // namespace bhr::ui
