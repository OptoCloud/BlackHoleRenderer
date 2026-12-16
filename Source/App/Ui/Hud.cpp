// The HUD: what is drawn over the view in each state, the status bar, the full-render
// progress, and the values the HUD widgets share. Drawn on the swapchain only, so it is
// never part of a saved render.
//   Flying:     corner HUD (always, small), cockpit overlay (H), and a small
//               playback strip while a timeline plays.
//   Menu open:  status bar and the timeline dock (the inspector is the side panel).
//   Any time:   frame graphs (F3).

#include "App/Application.h"
#include "App/Ui/Panels.h"
#include "App/Ui/UiHelpers.h"
#include "Physics/KerrSchild.h"
#include "UI/UiKit.h"

#include <imgui.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bhr {

void Application::HudValues(double& rOverM, double& altOverM, double& latDeg) const
{
    const BlackHoleParams& bp = TracedBody();
    const DVec3  rel = m_scene.camera.GetWorldPosition() - bp.center;
    const double r   = physics::KerrRadius<double>(rel, bp.spin);
    rOverM   = r / bp.mass;
    altOverM = (r - bp.OuterHorizon()) / bp.mass;
    latDeg   = r > 0.0 ? 90.0 - std::acos(std::clamp(rel.z / r, -1.0, 1.0)) * 180.0 / PI : 0.0;
}

units::Value Application::HudDist(double inM) const
{
    return units::ToDist(inM, units::MetresPerM(TracedBody().bhLog10SolarMass),
                         static_cast<units::Dist>(std::clamp(m_hud.distUnit, 0, static_cast<int>(units::Dist::Count) - 1)));
}

units::Value Application::HudSpeed(double inC) const
{
    return units::ToSpeed(inC, static_cast<units::Speed>(std::clamp(m_hud.speedUnit, 0, static_cast<int>(units::Speed::Count) - 1)));
}

void Application::DrawHud(const UiView& view)
{
    const float dtMs = m_timer.DeltaTime() * 1000.0f;
    const bool tracing = EffectiveMode(m_mode, ModeIn()) == RenderMode::Full && !m_tile.IsComplete();
    m_hud.frameMs.Push(dtMs);
    m_hud.traceMs.Push(tracing ? static_cast<float>(m_tile.GetTraceMsPerFrame()) : 0.0f);

    // Flight instruments belong to the realtime view (progressive preview, sky only).
    // A full render is not flown: while it traces only its progress is shown, and
    // once it is finished the picture is left clean.
    const bool realtime = EffectiveMode(m_mode, ModeIn()) != RenderMode::Full;
    {
        const double now = glfwGetTime();
        const double p = m_tile.GetProgress();
        if (!tracing)
        {
            if (m_hud.wasTracing) m_hud.doneAt = now;       // just finished
        }
        else if (!m_hud.wasTracing || p < m_hud.lastProgress)
            m_hud.traceStart = now;                         // started or restarted
        m_hud.wasTracing = tracing;
        m_hud.lastProgress = p;
    }

    if (!m_hud.toast.empty() && glfwGetTime() < m_hud.toastUntil)
    {
        ImGuiViewport* tvp = ImGui::GetMainViewport();
        const float tsc = ui::Scale(), fs = 13.0f * tsc;
        const ui::Fonts& tf = ui::GetFonts();
        const float tw = tf.body->CalcTextSizeA(fs, FLT_MAX, 0.0f, m_hud.toast.c_str()).x;
        const ImVec2 p(tvp->Pos.x + (tvp->Size.x - tw) * 0.5f, tvp->Pos.y + 14.0f * tsc);
        ImDrawList* tdl = ImGui::GetForegroundDrawList();
        tdl->AddRectFilled(ImVec2(p.x - 10.0f * tsc, p.y - 5.0f * tsc), ImVec2(p.x + tw + 10.0f * tsc, p.y + fs + 6.0f * tsc),
                           IM_COL32(0, 0, 0, 170), 4.0f * tsc);
        tdl->AddText(tf.body, fs, p, ui::DisplayU32(0.92f, 0.94f, 0.97f), m_hud.toast.c_str());
    }

    if (m_shell.ui == UiState::Render)
    {
        if (!realtime) DrawRenderProgressHud();
        if (m_hud.showStats) DrawStatsOverlay(view, m_hud);
        return;
    }

    const bool menu = m_shell.ui == UiState::Menu || m_panel.anim > 0.0f;
    const bool flying = m_shell.ui == UiState::Fly && !JobActive();
    if (menu || JobActive())
        DrawStatusBar();
    else if (m_hud.showCorner)
    {
        // Flight instruments belong to flight mode only.
        if (!realtime)          DrawRenderProgressHud();
        else if (FlightActive()) DrawCornerHud();
    }
    if (flying && realtime && m_hud.showCockpit && FlightActive())
        DrawCockpit();
    shell::OverlayInputs ov;
    ov.s = ShellState();
    ov.jobActive = JobActive();
    ov.realtime = realtime;
    ov.playing = m_player.playing;
    ov.timelineEmpty = m_timeline.Empty();
    ov.panelOpening = m_panel.anim > 0.0f;
    if (shell::PlaybackOverlayVisible(ov))
        DrawPlaybackOverlay();
    if (shell::TimelineDockVisible(ov))
        DrawTimelineDock();
    if (m_hud.showStats)
        DrawStatsOverlay(view, m_hud);
}

// Render state for the HUD ("PREVIEW", "FINAL 42 %", "JOB 12.0 %", ...). Returns whether
// a full render is tracing.
bool Application::RenderStateText(char* buf, size_t n, bool job) const
{
    const RenderMode eff = EffectiveMode(m_mode, ModeIn());
    const bool full     = eff == RenderMode::Full;
    const bool tracing  = full && !m_tile.IsComplete();
    const char* q       = EffectiveQuality(m_mode, JobActive()) == FullQuality::Draft ? "DRAFT" : "FINAL";
    const double progress = m_tile.GetProgress();
    const double seconds  = (m_live.previewSettled && !full) ? -1.0 : m_tile.GetTraceSeconds();
    if (job)               std::snprintf(buf, n, "JOB %.1f %%", progress * 100.0);
    else if (tracing)      std::snprintf(buf, n, "%s %.0f %%", q, progress * 100.0);
    else if (full)         std::snprintf(buf, n, "%s  %.1f s", q, seconds);
    else                   std::snprintf(buf, n, "%s", eff == RenderMode::SkyOnly ? "SKY"
                                                       : (seconds < 0.0 ? "PREVIEW  idle" : "PREVIEW"));
    return tracing;
}

// ---- Status bar (menu open, or a job running) -----------------------------------
void Application::DrawStatusBar()
{
    const auto [o, d, sc, fonts, h] = BeginHud();
    ImDrawList* dl = h.dl;
    const BlackHoleParams& bp = TracedBody();
    double r, alt, lat;
    HudValues(r, alt, lat);

    const float barH = StatusBarHeight();
    const ImVec2 b0(o.x, o.y + d.y - barH), b1(o.x + d.x, o.y + d.y);
    dl->AddRectFilled(b0, b1, ui::DisplayU32(0.035f, 0.040f, 0.048f, 0.86f));
    dl->AddLine(b0, ImVec2(b1.x, b0.y), IM_COL32(255, 255, 255, 18));
    const float fs = 13.0f * sc;
    const float ty = b0.y + (barH - fs) * 0.5f - 1.0f;
    char buf[200];
    float x = b0.x + 14.0f * sc;
    auto put = [&](ImU32 col, const char* text) {
        dl->AddText(fonts.mono, fs, ImVec2(x, ty), col, text);
        x += fonts.mono->CalcTextSizeA(fs, FLT_MAX, 0.0f, text).x + 22.0f * sc;
    };
    const ImU32 cText = ui::DisplayU32(0.86f, 0.88f, 0.92f), cDim = ui::DisplayU32(0.56f, 0.60f, 0.66f);
    const bool tracing = RenderStateText(buf, sizeof(buf), JobActive());
    put(tracing || JobActive() ? ImGui::GetColorU32(ui::Accent()) : cText, buf);
    if (RenderLocked())
    {
        LockedText(buf, LockReason());
        put(ImGui::GetColorU32(ui::Warn()), buf);
    }
    {
        char q[64];
        units::FormatWithUnit(q, sizeof(q), HudDist(r));
        std::snprintf(buf, sizeof(buf), "r %s", q);            put(cText, buf);
        units::FormatWithUnit(q, sizeof(q), HudDist(alt));
        std::snprintf(buf, sizeof(buf), "r - r+ %s", q);       put(cText, buf);
    }
    std::snprintf(buf, sizeof(buf), "a %.3f", bp.spin / bp.mass); put(cDim, buf);
    const float dtMs = m_hud.frameMs.Last();
    const auto ext = m_renderer.GetRenderExtent();
    std::snprintf(buf, sizeof(buf), "%s%u x %u   %5.1f fps  %6.1f ms", m_renderer.HasRenderExtentOverride() ? "offscreen " : "",
                  ext.width, ext.height, dtMs > 0.0f ? 1000.0f / dtMs : 0.0f, dtMs);
    const float w = fonts.mono->CalcTextSizeA(fs, FLT_MAX, 0.0f, buf).x;
    dl->AddText(fonts.mono, fs, ImVec2(b1.x - w - 14.0f * sc, ty), cDim, buf);
}

// ---- Full render: progress only, then nothing -------------------------------------
void Application::DrawRenderProgressHud()
{
    const auto [o, d, sc, fonts, h] = BeginHud();
    const float m = 16.0f * sc, big = 17.0f * sc, small = 11.0f * sc;
    const double now = glfwGetTime();
    const bool tracing = !m_tile.IsComplete();
    const char* q = EffectiveQuality(m_mode, JobActive()) == FullQuality::Draft ? "DRAFT" : "FINAL";
    char buf[160];

    // Finished: the summary stays for a few seconds and fades out.
    float alpha = 1.0f;
    if (!tracing)
    {
        const double since = now - m_hud.doneAt;
        if (since > 4.0) return;
        alpha = static_cast<float>(std::clamp(1.0 - (since - 2.5) / 1.5, 0.0, 1.0));
    }
    const ImVec4 acc = ui::Accent();
    const ImU32 cMain = tracing ? ImGui::GetColorU32(ImVec4(acc.x, acc.y, acc.z, alpha)) : ui::DisplayU32(0.90f, 0.92f, 0.95f, 0.95f * alpha);
    const ImU32 cDim = ui::DisplayU32(0.62f, 0.66f, 0.72f, 0.90f * alpha);

    float y = o.y + m;
    const double p = m_tile.GetProgress();
    if (tracing) std::snprintf(buf, sizeof(buf), "%s %.0f %%", q, p * 100.0);
    else         std::snprintf(buf, sizeof(buf), "%s  %.1f s", q, m_tile.GetTraceSeconds());
    h.Text(fonts.title, big, ImVec2(o.x + m, y), cMain, buf);
    y += big + 5.0f * sc;
    if (tracing)
        y = h.Progress(ImVec2(o.x + m, y), 160.0f * sc, p, cMain);
    const auto ext = m_renderer.GetRenderExtent();
    const double elapsed = now - m_hud.traceStart;
    if (tracing && p > 0.02 && elapsed > 1.0)
    {
        const double eta = elapsed * (1.0 - p) / p;
        std::snprintf(buf, sizeof(buf), "%u x %u   %s left", ext.width, ext.height, FormatMinSec(eta).c_str());
    }
    else
        std::snprintf(buf, sizeof(buf), "%u x %u", ext.width, ext.height);
    h.Text(fonts.mono, small, ImVec2(o.x + m, y), cDim, buf);
    if (RenderLocked())
    {
        LockedText(buf, LockReason());
        h.Text(fonts.mono, small, ImVec2(o.x + m, y + 16.0f * sc), ImGui::GetColorU32(ui::Warn()), buf);
    }
    if (tracing)
        h.Text(fonts.body, small, ImVec2(o.x + d.x - m, o.y + d.y - m - small), ui::DisplayU32(0.9f, 0.92f, 0.95f, 0.40f), "ESC menu", 1);
}

void Application::HudAttitude(double& pitchDeg, double& rollRad, double& headingDeg) const
{
    DVec3 hf, hr, hu;
    if (VrHeadBasis(hf, hr, hu))       // the headset: the horizon and heading are where the head looks
    {
        m_flight.Attitude(hf, hu, m_scene.camera.GetWorldPosition() - TracedBody().center, pitchDeg, rollRad, headingDeg);
        return;
    }
    m_flight.Attitude(m_scene.camera, TracedBody(), pitchDeg, rollRad, headingDeg);
}

} // namespace bhr
