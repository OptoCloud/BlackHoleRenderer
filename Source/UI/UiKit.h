#pragma once

// Look and small widgets shared by the renderer app's ImGui panels: fonts, the
// style, colours, and a few controls ImGui does not have (accent / danger
// buttons, two-line list rows, mono readouts, a scrolling plot buffer).

#include <imgui.h>

#include <vector>

namespace bhr::ui {

struct Fonts
{
    ImFont* body  = nullptr;   // proportional UI text (default font)
    ImFont* bold  = nullptr;
    ImFont* mono  = nullptr;   // numeric readouts that rely on column alignment
    ImFont* title = nullptr;   // DIN-style display face: titles and HUD numerals
};
Fonts& GetFonts();
// Adds the app's faces to the current context's atlas and fills GetFonts() (the GUI
// backend at start-up; the offscreen GUI tests). A file next to the executable
// (Fonts/...) wins over the system fonts; the built-in font is the last resort.
void   LoadFonts();
float  Scale();                // monitor content scale the style was built for

// The swapchain is sRGB and ImGui writes vertex colours as-is, so a colour meant
// as a display (sRGB) value has to be handed to ImGui linearised. All colours
// below, and Display(), already are.
ImVec4 Display(float r, float g, float b, float a = 1.0f);
ImU32  DisplayU32(float r, float g, float b, float a = 1.0f);
ImVec4 Accent();
ImVec4 Warn();
ImVec4 Danger();
ImVec4 Dim();

void ApplyStyle(float scale);

bool AccentButton(const char* label, const ImVec2& size = ImVec2(0, 0));
bool DangerButton(const char* label, const ImVec2& size = ImVec2(0, 0));
// Small spaced capitals in the accent colour: section captions.
void Caption(const char* text);
// Two-line selectable row (title + dim note) for pickers.
bool ListRow(const char* title, const char* note, bool selected = false);
// ImGui::Text in the mono font.
void Readout(const char* fmt, ...) IM_FMTARGS(1);

// Fixed-length history for plots (newest last).
class History
{
public:
    explicit History(int capacity = 240) : m_data(static_cast<size_t>(capacity), 0.0f) {}
    void Push(float v);
    const float* Data() const { return m_data.data(); }
    int   Size() const { return static_cast<int>(m_data.size()); }
    float Max() const;
    float Last() const { return m_data.empty() ? 0.0f : m_data.back(); }

private:
    std::vector<float> m_data;
};

} // namespace bhr::ui
