// Corner HUD: render state, frame counter, position and attitude in the four corners.

#include "App/Application.h"
#include "App/Ui/UiHelpers.h"
#include "UI/UiKit.h"

#include <imgui.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdio>

namespace bhr {

// ---- Corner HUD (layout B): everything in the four corners, the centre left free ---
void Application::DrawCornerHud()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 o = vp->Pos, d = vp->Size;
    const float sc = ui::Scale();
    const ui::Fonts& fonts = ui::GetFonts();
    const HudDraw h{ImGui::GetBackgroundDrawList(), sc};

    const float m = 16.0f * sc;                 // margin
    const float big = 17.0f * sc, val = 12.5f * sc, cap = 10.0f * sc, line = 16.0f * sc;
    const ImU32 cText = ui::DisplayU32(0.90f, 0.92f, 0.95f, 0.95f), cDim = ui::DisplayU32(0.62f, 0.66f, 0.72f, 0.90f);
    const ImU32 cAccent = ImGui::GetColorU32(ui::Accent());
    char buf[160];
    double r, alt, lat;
    HudValues(r, alt, lat);

    // Top left: render state.
    {
        const bool tracing = RenderStateText(buf, sizeof(buf), false);
        float y = o.y + m;
        h.Text(fonts.title, big, ImVec2(o.x + m, y), tracing ? cAccent : cText, buf);
        y += big + 5.0f * sc;
        if (tracing)
            y = h.Progress(ImVec2(o.x + m, y), 120.0f * sc, m_tile.GetProgress(), cAccent);
        const auto ext = m_renderer.GetRenderExtent();
        std::snprintf(buf, sizeof(buf), "%u x %u", ext.width, ext.height);
        h.Text(fonts.mono, cap + 1.0f * sc, ImVec2(o.x + m, y), cDim, buf);
        if (RenderLocked())
        {
            std::snprintf(buf, sizeof(buf), "LOCKED: %s", LockReason());
            h.Text(fonts.mono, cap + 1.0f * sc, ImVec2(o.x + m, y + line), ImGui::GetColorU32(ui::Warn()), buf);
        }
    }
    // Top right: frame counter with a small frame-time trace.
    {
        const float ms = m_histFrameMs.Last();
        const float xr = o.x + d.x - m;
        float y = o.y + m;
        std::snprintf(buf, sizeof(buf), "%.1f FPS", ms > 0.0f ? 1000.0f / ms : 0.0f);
        h.Text(fonts.title, big, ImVec2(xr, y), cText, buf, 1);
        y += big + 5.0f * sc;
        const float gw = 120.0f * sc, gh = 22.0f * sc;
        const int n = m_histFrameMs.Size();
        const float top = std::max(33.4f, m_histFrameMs.Max());
        ImVec2 pts[240];
        const int count = std::min(n, 240);
        for (int i = 0; i < count; ++i)
        {
            const float v = m_histFrameMs.Data()[n - count + i];
            pts[i] = ImVec2(xr - gw + gw * static_cast<float>(i) / static_cast<float>(count - 1),
                            y + gh - gh * std::min(v / top, 1.0f));
        }
        h.dl->AddPolyline(pts, count, ImGui::GetColorU32(ImVec4(ui::Accent().x, ui::Accent().y, ui::Accent().z, 0.85f)), 0, std::max(1.0f, sc));
        y += gh + 4.0f * sc;
        std::snprintf(buf, sizeof(buf), "frame %.1f ms   trace %.1f ms", ms, m_histTraceMs.Last());
        h.Text(fonts.mono, cap + 1.0f * sc, ImVec2(xr, y), cDim, buf, 1);
    }
    // Bottom left: position.
    {
        float y = o.y + d.y - m - 3.0f * line - cap - 4.0f * sc;
        SpacedText(h.dl, fonts.title, cap, ImVec2(o.x + m, y), cDim, "POSITION", cap * 0.22f);
        y += cap + 5.0f * sc;
        char q[64];
        const units::Value vr = HudDist(r), va = HudDist(alt);
        units::Format(q, sizeof(q), vr.v);
        std::snprintf(buf, sizeof(buf), "r      %9s %s", q, vr.unit);  h.Text(fonts.mono, val, ImVec2(o.x + m, y), cText, buf); y += line;
        units::Format(q, sizeof(q), va.v);
        std::snprintf(buf, sizeof(buf), "r - r+ %9s %s", q, va.unit);  h.Text(fonts.mono, val, ImVec2(o.x + m, y), cText, buf); y += line;
        std::snprintf(buf, sizeof(buf), "lat    %+9.2f deg", lat);   h.Text(fonts.mono, val, ImVec2(o.x + m, y), cText, buf);
    }
    // Bottom right: attitude and the key hint.
    {
        const double deg = 180.0 / PI;
        const float xr = o.x + d.x - m;
        float y = o.y + d.y - m - 3.0f * line - cap - 4.0f * sc;
        const float cw = SpacedText(nullptr, fonts.title, cap, ImVec2(0, 0), 0, "ATTITUDE", cap * 0.22f);
        SpacedText(h.dl, fonts.title, cap, ImVec2(xr - cw, y), cDim, "ATTITUDE", cap * 0.22f);
        y += cap + 5.0f * sc;
        std::snprintf(buf, sizeof(buf), "yaw %+7.1f  pitch %+6.1f", m_camera.GetYaw() * deg, m_camera.GetPitch() * deg);
        h.Text(fonts.mono, val, ImVec2(xr, y), cText, buf, 1); y += line;
        std::snprintf(buf, sizeof(buf), "roll %+6.1f  fov %5.1f", m_camera.GetRoll() * deg, m_camera.GetFovY() * deg);
        h.Text(fonts.mono, val, ImVec2(xr, y), cText, buf, 1); y += line;
        const bool bright = glfwGetTime() < m_hintUntil;
        const bool freefly = m_camera.GetMode() == CameraMode::FreeFly;
        char hint[256];
        auto kn = [this](Action act) { return ImGui::GetKeyName(Key(act)); };
        if (!bright)
            std::snprintf(hint, sizeof(hint), "%s menu", kn(Action::Menu));
        else if (freefly)
            std::snprintf(hint, sizeof(hint), "%s menu   %s%s%s%s fly   wheel speed   %s orbit   %s cockpit   %s render   %s quick render   %s screenshot",
                          kn(Action::Menu), kn(Action::Forward), kn(Action::Left), kn(Action::Back), kn(Action::Right),
                          kn(Action::Orbit), kn(Action::Cockpit), kn(Action::RenderMode), kn(Action::QuickRender), kn(Action::Screenshot));
        else
            std::snprintf(hint, sizeof(hint), "%s menu   drag orbit   wheel zoom   %s free-fly   %s cockpit   %s render   %s quick render   %s screenshot",
                          kn(Action::Menu), kn(Action::FreeFly), kn(Action::Cockpit), kn(Action::RenderMode), kn(Action::QuickRender),
                          kn(Action::Screenshot));
        h.Text(fonts.body, cap + 1.5f * sc, ImVec2(xr, y), ui::DisplayU32(0.9f, 0.92f, 0.95f, bright ? 0.9f : 0.45f), hint, 1);
    }
}

} // namespace bhr
