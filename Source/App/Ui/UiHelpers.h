// Small helpers shared by the app's GUI files (main menu, side panel, HUD, scenarios):
// file names and paths, letter-spaced text, and the outlined HUD text.
#pragma once

#include "App/AppUtil.h"
#include "App/Ui/UiFormat.h"
#include "UI/PauseMenu.h"
#include "UI/UiKit.h"
#include "Utils/Format.h"

#include <imgui.h>

#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>

namespace bhr {

inline constexpr const char* kUserDir     = "user";
inline constexpr const char* kLastSession = "user/last_session.json";
inline constexpr const char* kRecentFile  = "user/recent.json";
inline constexpr const char* kMenuImage   = "Assets/Menu/menu_bg.png";
inline constexpr size_t      kMaxRecent   = 8;

inline std::string OpenJsonDialog(bool save)
{
    return FileDialog("Scenario", "json", save ? "scenario.json" : nullptr);
}

// Text with extra letter spacing, drawn straight into a draw list (nullptr: measure
// only). Returns the width.
inline float SpacedText(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 col, const char* text, float tracking)
{
    float x = pos.x;
    for (const char* p = text; *p; ++p)
    {
        const char ch[2] = {*p, 0};
        if (dl) dl->AddText(font, size, ImVec2(x, pos.y), col, ch);
        x += font->CalcTextSizeA(size, FLT_MAX, 0.0f, ch).x + tracking;
    }
    return x - pos.x - tracking;
}

// The same, ending at pos.x (right-aligned) or centred on it.
inline float SpacedTextRight(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 col, const char* text, float tracking)
{
    const float w = SpacedText(nullptr, font, size, ImVec2(0, 0), 0, text, tracking);
    return SpacedText(dl, font, size, ImVec2(pos.x - w, pos.y), col, text, tracking);
}

inline float SpacedTextCentered(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 col, const char* text, float tracking)
{
    const float w = SpacedText(nullptr, font, size, ImVec2(0, 0), 0, text, tracking);
    return SpacedText(dl, font, size, ImVec2(pos.x - w * 0.5f, pos.y), col, text, tracking);
}

// "LOCKED: <reason>", shown while the render is locked.
template <size_t N>
void LockedText(char (&buf)[N], const char* reason)
{
    FormatTo(buf, N, "LOCKED: {}", reason);
}

namespace ui {

// A docked, square-cornered panel window without decoration, placed at pos with the given
// size. Like ImGui::Begin, the caller always calls ImGui::End.
inline bool BeginDocked(const char* id, ImVec2 pos, ImVec2 size, ImGuiWindowFlags extra = 0)
{
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    const bool open = ImGui::Begin(id, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
                                                    | ImGuiWindowFlags_NoSavedSettings | extra);
    ImGui::PopStyleVar();
    return open;
}

} // namespace ui

inline float StatusBarHeight() { return ui::StatusBarHeight(ui::Scale()); }

// HUD drawing: drawn on the swapchain only, so it is never part of a saved render.
struct HudDraw
{
    ImDrawList* dl;
    float       sc;

    // Text with a soft dark outline so it reads over a bright disk. align: 0 left, 1 right, 2 centre.
    float Text(ImFont* font, float size, ImVec2 pos, ImU32 col, const char* text, int align = 0) const
    {
        const float w = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text).x;
        if (align == 1) pos.x -= w;
        if (align == 2) pos.x -= w * 0.5f;
        pos.x = std::round(pos.x);
        pos.y = std::round(pos.y);
        const ImU32 shadow = IM_COL32(0, 0, 0, 150);
        dl->AddText(font, size, ImVec2(pos.x + 1.0f, pos.y + 1.0f), shadow, text);
        dl->AddText(font, size, pos, col, text);
        return w;
    }

    // A thin progress line under the render-state text. Returns the y below it.
    float Progress(ImVec2 pos, float width, double fraction, ImU32 col) const
    {
        dl->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + 2.0f * sc), IM_COL32(255, 255, 255, 40));
        dl->AddRectFilled(pos, ImVec2(pos.x + width * static_cast<float>(fraction), pos.y + 2.0f * sc), col);
        return pos.y + 7.0f * sc;
    }
};

// What every HUD painter starts from: the main viewport's origin and size, the UI scale
// and fonts, and the background draw list (wrapped in HudDraw). Unpack it with
// `const auto [o, d, sc, fonts, h] = BeginHud();`.
struct HudFrame
{
    ImVec2           o, d;
    float            sc;
    const ui::Fonts& fonts;
    HudDraw          h;
};

inline HudFrame BeginHud()
{
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ui::Scale();
    return {vp->Pos, vp->Size, sc, ui::GetFonts(), HudDraw{ImGui::GetBackgroundDrawList(), sc}};
}

} // namespace bhr
