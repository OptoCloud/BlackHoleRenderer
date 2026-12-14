#include "UiKit.h"
#include "Utils/Log.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <filesystem>
#include <initializer_list>
#include <string>

namespace bhr::ui {

namespace {
Fonts s_fonts;
float s_scale = 1.0f;

float Lin(float v) { return std::pow(std::clamp(v, 0.0f, 1.0f), 2.2f); }
} // namespace

Fonts& GetFonts() { return s_fonts; }

namespace {
const char* FirstExisting(std::initializer_list<const char*> candidates)
{
    for (const char* c : candidates)
    {
        std::error_code ec;
        if (std::filesystem::exists(c, ec))
            return c;
    }
    return nullptr;
}
} // namespace

void LoadFonts()
{
    ImGuiIO& io = ImGui::GetIO();
    Fonts& f = s_fonts;
    f = {};
    // Sizes are chosen per use with PushFont(font, size); one face each is enough.
    auto add = [&](std::initializer_list<const char*> files) -> ImFont* {
        const char* path = FirstExisting(files);
        return path ? io.Fonts->AddFontFromFileTTF(path) : nullptr;
    };
    f.body = add({"Fonts/ui.ttf", "C:/Windows/Fonts/segoeui.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                  "/usr/share/fonts/TTF/DejaVuSans.ttf"});
    if (!f.body)
    {
        LOG_WARN("GUI: no UI font found, using the built-in one");
        f.body = io.Fonts->AddFontDefault();
    }
    f.bold = add({"Fonts/ui-bold.ttf", "C:/Windows/Fonts/seguisb.ttf", "C:/Windows/Fonts/segoeuib.ttf",
                  "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"});
    f.mono = add({"Fonts/mono.ttf", "C:/Windows/Fonts/CascadiaMono.ttf", "C:/Windows/Fonts/consola.ttf",
                  "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"});
    f.title = add({"Fonts/title.ttf", "C:/Windows/Fonts/bahnschrift.ttf", "C:/Windows/Fonts/segoeuil.ttf"});
    if (!f.bold) f.bold = f.body;
    if (!f.mono) f.mono = f.body;
    if (!f.title) f.title = f.body;
    io.FontDefault = f.body;
}
float  Scale() { return s_scale; }

ImVec4 Display(float r, float g, float b, float a) { return ImVec4(Lin(r), Lin(g), Lin(b), a); }
ImU32  DisplayU32(float r, float g, float b, float a) { return ImGui::ColorConvertFloat4ToU32(Display(r, g, b, a)); }
ImVec4 Accent() { return Display(0.47f, 0.76f, 1.00f); }
ImVec4 Warn()   { return Display(1.00f, 0.62f, 0.20f); }
ImVec4 Danger() { return Display(0.90f, 0.27f, 0.27f); }
ImVec4 Dim()    { return Display(0.56f, 0.60f, 0.66f); }

void ApplyStyle(float scale)
{
    s_scale = scale;
    ImGuiStyle style;                       // start from the defaults, not the previous scale
    ImGui::StyleColorsDark(&style);

    style.WindowPadding     = ImVec2(14, 12);
    style.FramePadding      = ImVec2(8, 5);
    style.ItemSpacing       = ImVec2(8, 6);
    style.ItemInnerSpacing  = ImVec2(6, 4);
    style.IndentSpacing     = 16;
    style.ScrollbarSize     = 10;
    style.GrabMinSize       = 8;
    style.WindowRounding    = 6;
    style.ChildRounding     = 5;
    style.FrameRounding     = 4;
    style.PopupRounding     = 5;
    style.GrabRounding      = 3;
    style.TabRounding       = 4;
    style.ScrollbarRounding = 6;
    style.WindowBorderSize  = 1;
    style.FrameBorderSize   = 0;
    style.PopupBorderSize   = 1;
    style.TabBarBorderSize  = 1;
    style.SeparatorTextBorderSize = 1;
    style.SeparatorTextAlign   = ImVec2(0.0f, 0.5f);
    style.SeparatorTextPadding = ImVec2(0, 4);
    style.WindowTitleAlign  = ImVec2(0.02f, 0.5f);
    style.DisabledAlpha     = 0.42f;

    ImVec4* c = style.Colors;
    const ImVec4 accent = Accent();
    auto A = [&](float a) { return ImVec4(accent.x, accent.y, accent.z, a); };
    auto W = [](float v, float a) { return ImVec4(v, v, v, a); };   // neutral, linear
    c[ImGuiCol_Text]                 = Display(0.90f, 0.92f, 0.95f);
    c[ImGuiCol_TextDisabled]         = Dim();
    c[ImGuiCol_WindowBg]             = Display(0.050f, 0.055f, 0.065f, 0.93f);
    c[ImGuiCol_ChildBg]              = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg]              = Display(0.075f, 0.082f, 0.096f, 0.98f);
    c[ImGuiCol_Border]               = W(1.0f, 0.045f);
    c[ImGuiCol_BorderShadow]         = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg]              = W(1.0f, 0.030f);
    c[ImGuiCol_FrameBgHovered]       = W(1.0f, 0.060f);
    c[ImGuiCol_FrameBgActive]        = W(1.0f, 0.095f);
    c[ImGuiCol_TitleBg]              = Display(0.050f, 0.055f, 0.065f, 1.0f);
    c[ImGuiCol_TitleBgActive]        = Display(0.070f, 0.078f, 0.092f, 1.0f);
    c[ImGuiCol_TitleBgCollapsed]     = Display(0.050f, 0.055f, 0.065f, 0.8f);
    c[ImGuiCol_MenuBarBg]            = Display(0.060f, 0.066f, 0.078f, 1.0f);
    c[ImGuiCol_ScrollbarBg]          = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab]        = W(1.0f, 0.07f);
    c[ImGuiCol_ScrollbarGrabHovered] = W(1.0f, 0.12f);
    c[ImGuiCol_ScrollbarGrabActive]  = W(1.0f, 0.18f);
    c[ImGuiCol_CheckMark]            = accent;
    c[ImGuiCol_SliderGrab]           = A(0.85f);
    c[ImGuiCol_SliderGrabActive]     = accent;
    c[ImGuiCol_Button]               = W(1.0f, 0.040f);
    c[ImGuiCol_ButtonHovered]        = W(1.0f, 0.085f);
    c[ImGuiCol_ButtonActive]         = W(1.0f, 0.130f);
    c[ImGuiCol_Header]               = A(0.16f);
    c[ImGuiCol_HeaderHovered]        = A(0.24f);
    c[ImGuiCol_HeaderActive]         = A(0.34f);
    c[ImGuiCol_Separator]            = W(1.0f, 0.045f);
    c[ImGuiCol_SeparatorHovered]     = A(0.55f);
    c[ImGuiCol_SeparatorActive]      = accent;
    c[ImGuiCol_ResizeGrip]           = W(1.0f, 0.04f);
    c[ImGuiCol_ResizeGripHovered]    = A(0.45f);
    c[ImGuiCol_ResizeGripActive]     = A(0.80f);
    c[ImGuiCol_Tab]                  = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TabHovered]           = A(0.22f);
    c[ImGuiCol_TabSelected]          = A(0.16f);
    c[ImGuiCol_TabSelectedOverline]  = accent;
    c[ImGuiCol_TabDimmed]            = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TabDimmedSelected]    = A(0.10f);
    c[ImGuiCol_PlotLines]            = accent;
    c[ImGuiCol_PlotHistogram]        = A(0.75f);
    c[ImGuiCol_TableHeaderBg]        = W(1.0f, 0.035f);
    c[ImGuiCol_TableBorderStrong]    = W(1.0f, 0.060f);
    c[ImGuiCol_TableBorderLight]     = W(1.0f, 0.030f);
    c[ImGuiCol_TableRowBgAlt]        = W(1.0f, 0.012f);
    c[ImGuiCol_TextSelectedBg]       = A(0.35f);
    c[ImGuiCol_NavCursor]            = accent;
    c[ImGuiCol_ModalWindowDimBg]     = ImVec4(0, 0, 0, 0.55f);
#ifdef IMGUI_HAS_DOCK
    c[ImGuiCol_DockingPreview]       = A(0.45f);
    c[ImGuiCol_DockingEmptyBg]       = ImVec4(0, 0, 0, 0);
#endif

    style.ScaleAllSizes(scale);
    style.FontSizeBase = 16.0f;
    style.FontScaleDpi = scale;
    ImGui::GetStyle() = style;
}

namespace {
bool ColoredButton(const char* label, const ImVec2& size, const ImVec4& base)
{
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(base.x, base.y, base.z, 0.55f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(base.x, base.y, base.z, 0.75f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(base.x, base.y, base.z, 0.95f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return pressed;
}
} // namespace

bool AccentButton(const char* label, const ImVec2& size) { return ColoredButton(label, size, Accent()); }
bool DangerButton(const char* label, const ImVec2& size) { return ColoredButton(label, size, Danger()); }

void Caption(const char* text)
{
    // Spaced capitals: "RENDER JOB" reads as a label, not as body text.
    std::string s;
    for (const char* p = text; *p; ++p)
    {
        s += static_cast<char>(std::toupper(static_cast<unsigned char>(*p)));
        if (p[1]) s += ' ';
    }
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 0.72f);
    ImGui::TextColored(Accent(), "%s", s.c_str());
    ImGui::PopFont();
}

bool ListRow(const char* title, const char* note, bool selected)
{
    const ImGuiStyle& st = ImGui::GetStyle();
    const bool two = note && *note;
    const float lineH = ImGui::GetTextLineHeight();
    const float noteH = two ? lineH * 0.86f : 0.0f;
    const float h = lineH + noteH + st.FramePadding.y * 2.0f + (two ? 2.0f * s_scale : 0.0f);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::PushID(title);
    const bool clicked = ImGui::Selectable("##row", selected, 0, ImVec2(0, h));
    ImGui::PopID();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float x = pos.x + st.FramePadding.x + 4.0f * s_scale;
    if (selected)
        dl->AddRectFilled(ImVec2(pos.x, pos.y + 4.0f * s_scale), ImVec2(pos.x + 2.5f * s_scale, pos.y + h - 4.0f * s_scale),
                          ImGui::GetColorU32(Accent()));
    // Hide the "##id" part of a title.
    const char* end = title;
    while (*end && !(end[0] == '#' && end[1] == '#')) ++end;
    dl->AddText(ImVec2(x, pos.y + st.FramePadding.y), ImGui::GetColorU32(selected ? Accent() : st.Colors[ImGuiCol_Text]), title, end);
    if (two)
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 0.86f, ImVec2(x, pos.y + st.FramePadding.y + lineH + 2.0f * s_scale),
                    ImGui::GetColorU32(Dim()), note);
    return clicked;
}

void Readout(const char* fmt, ...)
{
    if (s_fonts.mono) ImGui::PushFont(s_fonts.mono, ImGui::GetStyle().FontSizeBase * 0.88f);
    va_list args;
    va_start(args, fmt);
    ImGui::TextV(fmt, args);
    va_end(args);
    if (s_fonts.mono) ImGui::PopFont();
}

void History::Push(float v)
{
    if (m_data.empty()) return;
    std::rotate(m_data.begin(), m_data.begin() + 1, m_data.end());
    m_data.back() = v;
}

float History::Max() const
{
    float m = 0.0f;
    for (float v : m_data) m = std::max(m, v);
    return m;
}

} // namespace bhr::ui
