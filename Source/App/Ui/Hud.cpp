// The HUD: what is drawn over the view in each state, the status bar, the full-render
// progress, and the values the HUD widgets share. Drawn on the swapchain only, so it is
// never part of a saved render.
//   Flying:     corner HUD (always, small), cockpit overlay (H), and a small
//               playback strip while a timeline plays.
//   Menu open:  status bar and the timeline dock (the inspector is the side panel).
//   Any time:   frame graphs (F3).

#include "App/FlightModel.h"
#include "App/State/TimelinePlayer.h"
#include "App/Timeline.h"
#include "App/State/UiShell.h"
#include "App/Ui/Panels.h"
#include "App/Ui/UiCommands.h"
#include "App/Ui/UiHelpers.h"
#include "App/Ui/UiState.h"
#include "App/Ui/UiView.h"
#include "UI/UiKit.h"
#include "Utils/Format.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace bhr {

namespace {
// Azimuthal equidistant scope. Forward at centre, abeam halfway, aft at the rim.
// Use the unboosted sky so aberration cannot collapse the bearings.
void DrawNavigation(const UiView& v, const FlightModel& flight, const CabinPose* cabin)
{
    const auto [o, d, scale, fonts, h] = BeginHud();
    const float s = cabin ? std::min(d.x/1600,d.y/900)*730/(730-cabin->eye.z) : std::min({scale, d.x / 360.f, d.y / 360.f});
    const float r = 38 * s;
    const auto center = cabin ? cabin->Project(1263,785,730) : Vec2(0);
    const ImVec2 c = cabin ? ImVec2(o.x+d.x*center.x,o.y+d.y*center.y)
                           : ImVec2(o.x+d.x*.5f-101*s,o.y+d.y-57*s);
    auto* dl = h.dl;
    const ImU32 cyan = ui::DisplayU32(0.35f, 0.94f, 1.0f);
    const ImU32 gold = ui::DisplayU32(1.0f, 0.76f, 0.29f);
    const ImU32 white = ui::DisplayU32(0.86f, 0.92f, 0.97f);
    const ImU32 grid = IM_COL32(135, 196, 216, 105);
    if (!cabin) dl->AddRectFilled({c.x-49*s,c.y-47*s}, {c.x+251*s,c.y+47*s}, IM_COL32(3, 12, 22, 229), 9*s);
    dl->AddCircle(c, r, grid, 64);
    dl->AddCircle(c, r/2, grid, 48);
    dl->AddLine({c.x-r,c.y},{c.x+r,c.y},grid);
    dl->AddLine({c.x,c.y-r},{c.x,c.y+r},grid);
    auto bearing = [&](const DVec3& p) {
        const double x = glm::dot(p, v.viewR), y = -glm::dot(p, v.viewU);
        const double length = std::hypot(x,y);
        const float radius = r * static_cast<float>(std::atan2(length, glm::dot(p, v.viewF)) / PI);
        if (length <= 1e-12 * glm::length(p)) return ImVec2(c.x, c.y + radius);
        return ImVec2(c.x + radius * static_cast<float>(x/length), c.y + radius * static_cast<float>(y/length));
    };
    for (size_t i = 0; i < v.contactCount; ++i)
        dl->AddCircleFilled(bearing(v.contacts[i].rel), 1.8f*s, white);
    if (glm::length(flight.mom) > 0)
        dl->AddCircle(bearing(flight.mom), 4*s, cyan, 16, 1.6f*s);
    auto line = [&](float y, ImU32 color, const char* text) {
        h.Text(fonts.mono, (cabin ? 14.f : 12.f)*s, {c.x+49*s,c.y+y*s}, color, text);
    };
    std::array<char,96> buf{};
    const auto& course = flight.course;
    if (course.Active())
    {
        const auto p = bearing(course.target);
        dl->AddQuad({p.x,p.y-7*s},{p.x+7*s,p.y},{p.x,p.y+7*s},{p.x-7*s,p.y},gold,2*s);
        using Phase = StarCourse::Phase;
        const char* phase = course.Warping() ? course.action : course.phase == Phase::Arrest ? "ARREST" : course.phase == Phase::Accelerate ?
            "BOOST" : course.phase == Phase::Cruise ? "CRUISE" : "BRAKE";
        FormatTo(buf, "{}  {}", course.name, phase);
        line(-34, gold, buf.data());
        const double pc = glm::length(course.target) / course.unitsPc;
        if (pc < 0.01) FormatTo(buf, "{:.4g} AU", pc * universe::kAuPerPc);
        else FormatTo(buf, "{:.4g} pc", pc);
        line(-15, white, buf.data());
        if (course.Warping())
        {
            const double x = glm::dot(course.force,v.viewR), y = glm::dot(course.force,v.viewU);
            const double z = glm::dot(course.force,v.viewF);
            const char* axis = std::abs(z)>0.7 ? (z>0 ? "MAIN" : "RETRO") :
                std::abs(x)>std::abs(y) ? (x>0 ? "RIGHT" : "LEFT") : (y>0 ? "UP" : "DOWN");
            FormatTo(buf,"{}  {:.0f}%", course.stage == StarCourse::Stage::Transit ? "DRIVE" :
                course.stage == StarCourse::Stage::Charge ? "CHARGE" :
                glm::length(course.force)>0 ? axis : "RCS",100*std::min(1.,course.power));
        }
        else FormatTo(buf, "ETA  {:.1f} s", course.remaining / flight.timeRate);
        line(3, white, buf.data());
    }
    else
    {
        line(-34, white, "NAV   /   MANUAL");
        FormatTo(buf, "{} nearby stars", v.contactCount);
        line(-15, white, buf.data());
        FormatTo(buf, "Gamma  {:.4g}", std::hypot(1.0, glm::length(flight.mom)));
        line(3, white, buf.data());
    }
    line(22, cyan, "O velocity   /   aft rim");
}
} // namespace

void DrawHud(const UiView& view, HudState& hud, const shell::State& shellState, const SidePanelState& panel,
             const Timeline& timeline, TimelinePlayer& player, const FlightModel& flight, UiCommands& cmds)
{
    const float dtMs = view.dtMs;
    const bool tracing = view.Tracing();
    hud.frameMs.Push(dtMs);
    hud.traceMs.Push(tracing ? static_cast<float>(view.traceMsPerFrame) : 0.0f);

    // Flight instruments belong to the realtime view (progressive preview, sky only).
    // A full render is not flown: while it traces only its progress is shown, and
    // once it is finished the picture is left clean.
    const bool realtime = view.Realtime();
    {
        const double now = view.now;
        const double p = view.traceProgress;
        if (!tracing)
        {
            if (hud.wasTracing) hud.doneAt = now;       // just finished
        }
        else if (!hud.wasTracing || p < hud.lastProgress)
            hud.traceStart = now;                         // started or restarted
        hud.wasTracing = tracing;
        hud.lastProgress = p;
    }

    if (!hud.toast.empty() && view.now < hud.toastUntil)
    {
        ImGuiViewport* tvp = ImGui::GetMainViewport();
        const float tsc = ui::Scale(), fs = 13.0f * tsc;
        const ui::Fonts& tf = ui::GetFonts();
        const float tw = tf.body->CalcTextSizeA(fs, FLT_MAX, 0.0f, hud.toast.c_str()).x;
        const ImVec2 p(tvp->Pos.x + (tvp->Size.x - tw) * 0.5f, tvp->Pos.y + 14.0f * tsc);
        ImDrawList* tdl = ImGui::GetForegroundDrawList();
        tdl->AddRectFilled(ImVec2(p.x - 10.0f * tsc, p.y - 5.0f * tsc), ImVec2(p.x + tw + 10.0f * tsc, p.y + fs + 6.0f * tsc),
                           IM_COL32(0, 0, 0, 170), 4.0f * tsc);
        tdl->AddText(tf.body, fs, p, ui::DisplayU32(0.92f, 0.94f, 0.97f), hud.toast.c_str());
    }

    if (shellState.ui == shell::UiState::Render)
    {
        if (!realtime) DrawRenderProgressHud(view, hud);
        if (hud.showStats) DrawStatsOverlay(view, hud);
        return;
    }

    const bool menu = shellState.ui == shell::UiState::Menu || panel.anim > 0.0f;
    const bool flying = shellState.ui == shell::UiState::Fly && !view.jobActive;
    if (flying && realtime && hud.showCockpit && view.flightActive)
        DrawCockpit(view, hud, flight);
    if (menu || view.jobActive)
        DrawStatusBar(view, hud);
    else if (hud.showCorner)
    {
        if (!realtime) DrawRenderProgressHud(view, hud);
        else if (view.flightActive) DrawCornerHud(view, hud);
    }
    if (flying && realtime && view.flightActive && (flight.course.Active() ||
        (hud.showCockpit && view.flightSpeedDeficit <= 0.01)))
        DrawNavigation(view, flight, hud.showCockpit && hud.showCabin && !view.vrHud ? &hud.cabin : nullptr);
    shell::OverlayInputs ov;
    ov.s = shellState;
    ov.jobActive = view.jobActive;
    ov.realtime = realtime;
    ov.playing = player.playing;
    ov.timelineEmpty = timeline.Empty();
    ov.panelOpening = panel.anim > 0.0f;
    if (shell::PlaybackOverlayVisible(ov))
        DrawPlaybackOverlay(view, hud, timeline, player);
    if (shell::TimelineDockVisible(ov))
        DrawTimelineDock(view, panel, timeline, player, cmds);
    if (hud.showStats)
        DrawStatsOverlay(view, hud);
}

// Render state for the HUD ("PREVIEW", "FINAL 42 %", "JOB 12.0 %", ...). Returns whether
// a full render is tracing.
bool RenderStateText(const UiView& v, char* buf, size_t n, bool job)
{
    const RenderMode eff = v.effective;
    const bool full     = eff == RenderMode::Full;
    const bool tracing  = full && !v.traceComplete;
    const char* q       = v.quality == FullQuality::Draft ? "DRAFT" : "FINAL";
    const double progress = v.traceProgress;
    const double seconds  = (v.previewSettled && !full) ? -1.0 : v.traceSeconds;
    if (job)               FormatTo(buf, n, "JOB {:.1f} %", progress * 100.0);
    else if (tracing)      FormatTo(buf, n, "{} {:.0f} %", q, progress * 100.0);
    else if (full)         FormatTo(buf, n, "{}  {:.1f} s", q, seconds);
    else                   FormatTo(buf, n, "{}", eff == RenderMode::SkyOnly ? "SKY"
                                                       : (seconds < 0.0 ? "PREVIEW  idle" : "PREVIEW"));
    return tracing;
}

// ---- Status bar (menu open, or a job running) -----------------------------------
void DrawStatusBar(const UiView& v, const HudState& hud)
{
    const auto [o, d, sc, fonts, h] = BeginHud();
    ImDrawList* dl = h.dl;
    const double r = v.rOverM, alt = v.altOverM;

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
    const bool tracing = RenderStateText(v, buf, sizeof(buf), v.jobActive);
    put(tracing || v.jobActive ? ImGui::GetColorU32(ui::Accent()) : cText, buf);
    if (v.renderLocked)
    {
        LockedText(buf, v.lockReason);
        put(ImGui::GetColorU32(ui::Warn()), buf);
    }
    {
        char q[64];
        units::FormatWithUnit(q, sizeof(q), HudDist(v, hud.distUnit, r));
        FormatTo(buf, "r {}", q);            put(cText, buf);
        units::FormatWithUnit(q, sizeof(q), HudDist(v, hud.distUnit, alt));
        FormatTo(buf, "r - r+ {}", q);       put(cText, buf);
    }
    FormatTo(buf, "a {:.3f}", v.spinOverM); put(cDim, buf);
    const float dtMs = hud.frameMs.Last();
    FormatTo(buf, "{}{} x {}   {:5.1f} fps  {:6.1f} ms", v.renderOffscreen ? "offscreen " : "",
                  v.renderW, v.renderH, dtMs > 0.0f ? 1000.0f / dtMs : 0.0f, dtMs);
    const float w = fonts.mono->CalcTextSizeA(fs, FLT_MAX, 0.0f, buf).x;
    dl->AddText(fonts.mono, fs, ImVec2(b1.x - w - 14.0f * sc, ty), cDim, buf);
}

// ---- Full render: progress only, then nothing -------------------------------------
void DrawRenderProgressHud(const UiView& v, const HudState& hud)
{
    const auto [o, d, sc, fonts, h] = BeginHud();
    const float m = 16.0f * sc, big = 17.0f * sc, small = 11.0f * sc;
    const double now = v.now;
    const bool tracing = !v.traceComplete;
    const char* q = v.quality == FullQuality::Draft ? "DRAFT" : "FINAL";
    char buf[160];

    // Finished: the summary stays for a few seconds and fades out.
    float alpha = 1.0f;
    if (!tracing)
    {
        const double since = now - hud.doneAt;
        if (since > 4.0) return;
        alpha = static_cast<float>(std::clamp(1.0 - (since - 2.5) / 1.5, 0.0, 1.0));
    }
    const ImVec4 acc = ui::Accent();
    const ImU32 cMain = tracing ? ImGui::GetColorU32(ImVec4(acc.x, acc.y, acc.z, alpha)) : ui::DisplayU32(0.90f, 0.92f, 0.95f, 0.95f * alpha);
    const ImU32 cDim = ui::DisplayU32(0.62f, 0.66f, 0.72f, 0.90f * alpha);

    float y = o.y + m;
    const double p = v.traceProgress;
    if (tracing) FormatTo(buf, "{} {:.0f} %", q, p * 100.0);
    else         FormatTo(buf, "{}  {:.1f} s", q, v.traceSeconds);
    h.Text(fonts.title, big, ImVec2(o.x + m, y), cMain, buf);
    y += big + 5.0f * sc;
    if (tracing)
        y = h.Progress(ImVec2(o.x + m, y), 160.0f * sc, p, cMain);
    const double elapsed = now - hud.traceStart;
    if (tracing && p > 0.02 && elapsed > 1.0)
    {
        const double eta = elapsed * (1.0 - p) / p;
        FormatTo(buf, "{} x {}   {} left", v.renderW, v.renderH, FormatMinSec(eta));
    }
    else
        FormatTo(buf, "{} x {}", v.renderW, v.renderH);
    h.Text(fonts.mono, small, ImVec2(o.x + m, y), cDim, buf);
    if (v.renderLocked)
    {
        LockedText(buf, v.lockReason);
        h.Text(fonts.mono, small, ImVec2(o.x + m, y + 16.0f * sc), ImGui::GetColorU32(ui::Warn()), buf);
    }
    if (tracing)
        h.Text(fonts.body, small, ImVec2(o.x + d.x - m, o.y + d.y - m - small), ui::DisplayU32(0.9f, 0.92f, 0.95f, 0.40f), "ESC menu", 1);
}

} // namespace bhr
