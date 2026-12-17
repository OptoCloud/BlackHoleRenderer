// Corner HUD: render state, frame counter, position and attitude in the four corners.

#include "App/KeyBindings.h"
#include "App/Ui/Panels.h"
#include "App/Ui/UiState.h"
#include "App/Ui/UiView.h"
#include "App/Ui/UiHelpers.h"
#include "UI/UiKit.h"
#include "Utils/Format.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>

namespace bhr {

// ---- Corner HUD (layout B): everything in the four corners, the centre left free ---
void DrawCornerHud(const UiView& v, const HudState& hud)
{
    const auto [o, d, sc, fonts, h] = BeginHud();

    const float m = 16.0f * sc;                 // margin
    const float big = 17.0f * sc, val = 12.5f * sc, cap = 10.0f * sc, line = 16.0f * sc;
    const ImU32 cText = ui::DisplayU32(0.90f, 0.92f, 0.95f, 0.95f), cDim = ui::DisplayU32(0.62f, 0.66f, 0.72f, 0.90f);
    const ImU32 cAccent = ImGui::GetColorU32(ui::Accent());
    char buf[160];
    const double r = v.rOverM, alt = v.altOverM, lat = v.latDeg;

    // Top left: render state.
    {
        const bool tracing = RenderStateText(v, buf, sizeof(buf), false);
        float y = o.y + m;
        h.Text(fonts.title, big, ImVec2(o.x + m, y), tracing ? cAccent : cText, buf);
        y += big + 5.0f * sc;
        if (tracing)
            y = h.Progress(ImVec2(o.x + m, y), 120.0f * sc, v.traceProgress, cAccent);
        FormatTo(buf, "{} x {}", v.renderW, v.renderH);
        h.Text(fonts.mono, cap + 1.0f * sc, ImVec2(o.x + m, y), cDim, buf);
        if (v.renderLocked)
        {
            LockedText(buf, v.lockReason);
            h.Text(fonts.mono, cap + 1.0f * sc, ImVec2(o.x + m, y + line), ImGui::GetColorU32(ui::Warn()), buf);
        }
    }
    // Top right: frame counter with a small frame-time trace.
    {
        const float ms = hud.frameMs.Last();
        const float xr = o.x + d.x - m;
        float y = o.y + m;
        FormatTo(buf, "{:.1f} FPS", ms > 0.0f ? 1000.0f / ms : 0.0f);
        h.Text(fonts.title, big, ImVec2(xr, y), cText, buf, 1);
        y += big + 5.0f * sc;
        const float gw = 120.0f * sc, gh = 22.0f * sc;
        const int n = hud.frameMs.Size();
        const float top = std::max(33.4f, hud.frameMs.Max());
        ImVec2 pts[240];
        const int count = std::min(n, 240);
        for (int i = 0; i < count; ++i)
        {
            const float fv = hud.frameMs.Data()[n - count + i];
            pts[i] = ImVec2(xr - gw + gw * static_cast<float>(i) / static_cast<float>(count - 1),
                            y + gh - gh * std::min(fv / top, 1.0f));
        }
        h.dl->AddPolyline(pts, count, ImGui::GetColorU32(ImVec4(ui::Accent().x, ui::Accent().y, ui::Accent().z, 0.85f)), 0, std::max(1.0f, sc));
        y += gh + 4.0f * sc;
        FormatTo(buf, "frame {:.1f} ms   trace {:.1f} ms", ms, hud.traceMs.Last());
        h.Text(fonts.mono, cap + 1.0f * sc, ImVec2(xr, y), cDim, buf, 1);
    }
    // Keep the lower telemetry clear of the desktop instrument bays.
    const bool cabin = hud.showCockpit && hud.showCabin && !v.vrHud;
    const float lower = cabin ? o.y + m + 84*sc : o.y + d.y - m - 3.0f*line - cap - 4.0f*sc;
    const float inset = cabin ? std::max(m,d.x*.09f) : m;
    // Bottom left: position.
    {
        float y = lower;
        SpacedText(h.dl, fonts.title, cap, ImVec2(o.x + inset, y), cDim, "POSITION", cap * 0.22f);
        y += cap + 5.0f * sc;
        char q[64];
        const units::Value vr = HudDist(v, hud.distUnit, r), va = HudDist(v, hud.distUnit, alt);
        units::Format(q, sizeof(q), vr.v);
        FormatTo(buf, "r      {:>9} {}", q, vr.unit);  h.Text(fonts.mono, val, ImVec2(o.x + inset, y), cText, buf); y += line;
        units::Format(q, sizeof(q), va.v);
        FormatTo(buf, "r - r+ {:>9} {}", q, va.unit);  h.Text(fonts.mono, val, ImVec2(o.x + inset, y), cText, buf); y += line;
        FormatTo(buf, "lat    {:+9.2f} deg", lat);   h.Text(fonts.mono, val, ImVec2(o.x + inset, y), cText, buf);
    }
    // Bottom right: attitude and the key hint.
    {
        const double deg = 180.0 / PI;
        const float xr = o.x + d.x - inset;
        float y = lower;
        SpacedTextRight(h.dl, fonts.title, cap, ImVec2(xr, y), cDim, "ATTITUDE", cap * 0.22f);
        y += cap + 5.0f * sc;
        FormatTo(buf, "yaw {:+7.1f}  pitch {:+6.1f}", v.yawRad * deg, v.pitchRad * deg);
        h.Text(fonts.mono, val, ImVec2(xr, y), cText, buf, 1); y += line;
        FormatTo(buf, "roll {:+6.1f}  fov {:5.1f}", v.rollRad * deg, v.fovYRad * deg);
        h.Text(fonts.mono, val, ImVec2(xr, y), cText, buf, 1); y += line;
        const bool bright = v.now < hud.hintUntil;
        const bool freefly = v.freeFly;
        char hint[256];
        auto kn = [&v](Action act) { return ImGui::GetKeyName(v.binds->Key(act)); };
        if (!bright)
            FormatTo(hint, "{} menu", kn(Action::Menu));
        else if (freefly)
            FormatTo(hint, "{} menu   {}{}{}{} fly   wheel speed   {} orbit   {} cockpit   {} render   {} quick render   {} screenshot",
                          kn(Action::Menu), kn(Action::Forward), kn(Action::Left), kn(Action::Back), kn(Action::Right),
                          kn(Action::Orbit), kn(Action::Cockpit), kn(Action::RenderMode), kn(Action::QuickRender), kn(Action::Screenshot));
        else
            FormatTo(hint, "{} menu   drag orbit   wheel zoom   {} free-fly   {} cockpit   {} render   {} quick render   {} screenshot",
                          kn(Action::Menu), kn(Action::FreeFly), kn(Action::Cockpit), kn(Action::RenderMode), kn(Action::QuickRender),
                          kn(Action::Screenshot));
        h.Text(fonts.body, cap + 1.5f * sc, ImVec2(xr, y), ui::DisplayU32(0.9f, 0.92f, 0.95f, bright ? 0.9f : 0.45f), hint, 1);
    }
}

} // namespace bhr
