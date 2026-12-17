// The side panel's inspector groups (Renderer, Flight, Camera, Stats) and the GUI's top
// level: which panels draw in which state. Free functions over the frame's UiView, the state
// structs they edit and the command queue (App/Ui/Panels.h).

#include "App/Ui/Panels.h"
#include "App/Ui/Gui.h"
#include "App/FarTier.h"
#include "App/FlightModel.h"
#include "App/KeyBindings.h"
#include "App/Timeline.h"
#include "App/Ui/UiCommands.h"
#include "App/Ui/UiHelpers.h"
#include "App/Ui/UiState.h"
#include "App/Ui/UiView.h"
#include "App/State/JobRunner.h"
#include "App/State/PostState.h"
#include "App/State/PreviewSettings.h"
#include "App/State/Scene.h"
#include "App/State/SettingRanges.h"
#include "App/State/TimelinePlayer.h"
#include "App/State/UiShell.h"
#include "Physics/RelativisticSpeed.h"
#include "Universe/NearStars.h"

#include <imgui.h>
#include "UI/UiKit.h"
#include "Utils/Format.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace bhr {

namespace {
// The TAB panel's list of the nearest generated stars, each with a Fly to button.
void DrawNearestStars(const FlightModel& flight, const Scene& scene, const universe::NearStarField& field, UiCommands& cmds);
// The Renderer group's Display section: output mode, paper white, peak, UI white, dither.
void DrawDisplaySection(const UiView& view, DisplaySettings& display, float& ditherStrength);
} // namespace

void DrawGui(const UiView& view, const GuiRefs& g, UiCommands& cmds)
{
    using shell::UiState;
    Gui& gui = g.gui;
    if (g.shell.ui == UiState::Startup)
    {
        DrawMainMenu(view, {gui.startup, gui.shellUi, gui.timelineUi, gui.hud, g.jobs, g.pacing, g.mode.fullQuality, g.body, gui.binds,
                            g.input, gui.menuBg}, cmds);
        return;
    }
    DrawHud(view, gui.hud, g.shell, gui.panel, g.timeline, g.player, g.flight, cmds);
    if (g.shell.ui == UiState::Render)
    {
        DrawRenderStudio(view, gui.shellUi, g.mode, g.mode.fullQuality, g.jobs, g.body, gui.startup, gui.hud, g.post,
                         g.preview, cmds);
        DrawJobOverlay(view, g.jobs, cmds);
        return;
    }
    if (!BeginSidePanel(view, gui.panel, g.shell, gui.startup, gui.hud, gui.binds, g.input, cmds))
    {
        DrawJobOverlay(view, g.jobs, cmds);
        return;
    }

    // One scrolling column of collapsible groups (the search box filters them).
    if (BeginPanelGroup(gui.panel, "Renderer"))
    {
        DrawRendererGroup(view, g.mode, g.preview, g.farTier, g.jobs, cmds);
        EndPanelGroup();
    }
    if (BeginPanelGroup(gui.panel, "Black Hole", "Black Hole|Disk|Objects|Sky|Camera"))
    {
        DrawBlackHoleGroup(view, gui.panel, g.body, gui.files, cmds);
        EndPanelGroup();
    }
    if (BeginPanelGroup(gui.panel, "Flight"))
    {
        DrawFlightGroup(view, g.flight, gui.hud, g.scene, g.body, g.stars, cmds);
        EndPanelGroup();
    }
    if (view.vrActive && BeginPanelGroup(gui.panel, "VR"))   // only with a headset, real or simulated
    {
        DrawVrPanel(view, g.vr, g.vrGov, g.post, cmds);
        EndPanelGroup();
    }
    if (BeginPanelGroup(gui.panel, "Camera"))
    {
        DrawCameraGroup(view, g.scene, g.body, g.timeline, g.player);
        EndPanelGroup();
    }
    if (BeginPanelGroup(gui.panel, "Timeline"))
    {
        DrawTimelinePanel(view, g.timeline, g.player, gui.timelineUi, g.post, g.mode, g.jobs, g.body, cmds);
        EndPanelGroup();
    }
    if (BeginPanelGroup(gui.panel, "Sky"))
    {
        ImGui::BeginDisabled(view.renderLocked);
        DrawSkyPanel(gui.sky, cmds);
        ImGui::EndDisabled();
        EndPanelGroup();
    }
    if (BeginPanelGroup(gui.panel, "Post FX"))
    {
        // Realtime GPU post FX. The CPU grade of a finished frame lives in render mode.
        DrawLivePostPanel(view, g.post, cmds);
        EndPanelGroup();
    }
    if (BeginPanelGroup(gui.panel, "Stats"))
    {
        DrawStatsGroup(view);
        EndPanelGroup();
    }

    EndSidePanel();

    DrawJobOverlay(view, g.jobs, cmds);
}

void DrawRendererGroup(const UiView& view, ModeState& mode, PreviewSettings& preview, const FarTierState& farTier,
                       JobRunner& jobs, UiCommands& cmds)
{
    ImGui::TextWrapped("The view is the realtime preview. A full-quality render is made in render mode: "
                       "pick the size and quality there, render, then grade and save.");
    if (ui::AccentButton("Render...  (R)", ImVec2(160.0f * ui::Scale(), 0)))
        cmds.Push(cmd::EnterRenderStudio{});
    ImGui::SetItemTooltip("Opens render mode. Camera and scene controls are locked until you leave it.");
    ImGui::SameLine();
    if (ImGui::Button(view.binds->Label("Screenshot", Action::Screenshot).c_str()))
        cmds.Push(cmd::QuickScreenshot{});
    ImGui::SetItemTooltip("Saves what is on screen right now to screenshots/: the picture as a display file and its\n"
                          "scene-linear source as an EXR, same name. No full render.");
    if (ImGui::TreeNode("Screenshot picture"))
    {
        (void)DrawPictureExportControls(preview.picture, true);
        ImGui::TreePop();
    }

    ImGui::SeparatorText("Quick render");
    {
        char label[64];
        FormatTo(label, "Quick render ({})", ImGui::GetKeyName(view.binds->Key(Action::QuickRender)));
        ImGui::BeginDisabled(view.vrActive);
        if (ImGui::Button(label))
            cmds.Push(cmd::StartQuickRender{});
        ImGui::SetItemTooltip("Traces the view as it is now, in place. Nothing is locked: move the camera or\n"
                              "change a setting and the realtime preview is back.");
        QualityCombo("Quick quality", mode.quickQuality);
        ImGui::Checkbox("Quick render by itself when the view rests", &mode.idleRefine);
        ImGui::BeginDisabled(!mode.idleRefine);
        ImGui::SliderFloat("Rest time", &mode.idleRefineDelay, static_cast<float>(kIdleRefineDelay.lo),
                           static_cast<float>(kIdleRefineDelay.hi), "%.1f s", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();
        ImGui::EndDisabled();
    }

    ImGui::SeparatorText("Preview");
    const char* presets[] = {"Ultra-fast", "Fast", "Balanced", "Quality"};
    int qIdx = view.previewQuality;
    if (ImGui::Combo("Quality", &qIdx, presets, IM_ARRAYSIZE(presets)))
        cmds.Push(cmd::SetPreviewQuality{qIdx, true});
    ui::Readout("Tracer       : %s", view.previewFp32 ? "float32" : "float64 (BHR_PREVIEW_FP64)");
    ui::Readout("Density      : %5.1f %%", view.previewDensity * 100.0f);
    ui::Readout("Frames since move: %u", view.previewFramesSinceMove);
    if (ImGui::Button("Reset accumulation"))
        cmds.Push(cmd::SetPreviewQuality{view.previewQuality, true});
    ImGui::SliderInt("Preview max steps", &preview.previewSteps, static_cast<int>(kPreviewSteps.lo),
                     static_cast<int>(kPreviewSteps.hi), "%d", ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("Integrator steps per ray in the realtime preview. More reaches further through the disk\n"
                          "and closer to the photon ring, and costs frame rate. The full render has its own limit.");
    ImGui::Checkbox("Stop tracing once the preview has settled", &preview.previewHold);
    ImGui::SetItemTooltip("The preview reaches one ray per pixel and would then trace the same picture again "
                          "every frame. With this on the GPU rests until the camera or a setting changes.");
    if (view.previewSettled) { ImGui::SameLine(); ImGui::TextDisabled("idle"); }
    DrawDisplaySection(view, preview.display, preview.ditherStrength);

    ImGui::SeparatorText("Distance");
    ImGui::Checkbox("Drop the hole when it no longer changes the picture", &mode.farCull);
    ImGui::SetItemTooltip("Far enough away the hole and everything around it is smaller than a pixel: the sky is drawn\n"
                          "alone. Further still, or with the hole out of view, not even a star would move: unloaded.");
    ImGui::SliderFloat("Tolerance", &mode.farPixels, 0.25f, 8.0f, "%.2f px", ImGuiSliderFlags_Logarithmic);
    {
        const char* names[] = {"traced", "sky only (point lens ignored)", "unloaded"};
        ui::Readout("Distance      : %.4g M   [%s%s]", farTier.dist, names[std::clamp(farTier.tier, 0, 2)],
                    farTier.culled ? ", out of view" : "");
        ui::Readout("Sky only from : %.4g M", farTier.skyDist);
        ui::Readout("Unloaded from : %.4g M", farTier.unloadDist);
    }

    ImGui::SeparatorText("Controls");
    ImGui::Checkbox(view.binds->Label("Lock camera and scene", Action::Lock).c_str(), &mode.renderLock);
    ImGui::SameLine();
    if (view.renderLocked)
        ImGui::TextColored(ui::Warn(), "LOCKED: %s", view.lockReason);
    else
        ImGui::TextDisabled("unlocked");

    ImGui::SeparatorText("GPU budget for jobs");
    GpuShareSlider("GPU share", jobs);
    BudgetSlider("Job chunk budget", jobs.jobBudgetMs, kJobBudgetMs);
    ImGui::SetItemTooltip("GPU time per submission during a background job. Hard cap 1000 ms (the Windows GPU watchdog is 2 s).");
    BudgetSlider("Render chunk budget", jobs.liveBudgetMs, kLiveBudgetMs);
    ImGui::SetItemTooltip("GPU time per frame while render mode traces. Smaller keeps the window responsive.");
    if (!jobs.status.empty())
        ImGui::TextWrapped("%s", jobs.status.c_str());
}

void DrawFlightGroup(const UiView& view, FlightModel& flight, HudState& hud, const Scene& scene,
                     const BlackHoleParams& body, const universe::NearStarField& stars, UiCommands& cmds)
{
    {
        bool fm = flight.on;
        ImGui::BeginDisabled(view.renderLocked);
        if (ImGui::Checkbox(view.binds->Label("Thrusters", Action::Flight).c_str(), &fm)) cmds.Push(cmd::SetFlightMode{fm});
        ImGui::SetItemTooltip("Opt-in. Keys push the ship instead of moving it, so speed persists; the mouse and the\n"
                              "roll keys add spin. %s brakes, %s levels the horizon, the wheel changes the thrust.\n"
                              "The flight HUD and the cockpit are shown in this mode only.",
                              ImGui::GetKeyName(view.binds->Key(Action::Brake)), ImGui::GetKeyName(view.binds->Key(Action::Level)));
        ImGui::BeginDisabled(!flight.on);
        if (ImGui::Checkbox("Gravity acts on the ship", &flight.gravity)) flight.seeded = false;
        ImGui::SetItemTooltip("Kerr gravity at the hole. In a resolved star system the ship follows the local body "
                              "using a stationary, single-body gravity approximation.");
        if (ImGui::Button("Jump to 12 M orbit")) cmds.Push(cmd::HomeOrbit{});
        ImGui::SameLine();
        if (ImGui::Button("Warp home")) cmds.Push(cmd::FlyToStar{{}, true, -2});
        ImGui::Checkbox("Auto-brake in free space", &flight.assist);
        ImGui::Checkbox("Adaptive thrust", &flight.adaptive);
        ImGui::SetItemTooltip("Fine control near bodies. Brake and sprint retain full authority.");
        ImGui::SliderFloat("Local thrust", &flight.thrust, 0.00005f, 0.01f, "%.5f c^2/M", ImGuiSliderFlags_Logarithmic);
        ImGui::SliderFloat("Time rate", &flight.timeRate, 0.1f, 100.0f, "%.1f M per second", ImGuiSliderFlags_Logarithmic);
        ImGui::SetItemTooltip("Ship time that passes per real second. An orbit at r = 10 M takes about 200 M.");
        ImGui::SliderFloat("Spin damping", &flight.spinDamping, 0.0f, 8.0f, "%.1f /s");
        ImGui::SetItemTooltip("How hard stabilised RCS damps the ship's spin.");
        ImGui::Checkbox(view.binds->Label("Stabilised RCS", Action::Stabilize).c_str(), &flight.stabilize);
        ImGui::SetItemTooltip("On: the ship cancels its own spin. Off: it keeps turning until you counter it.");
        ImGui::Checkbox("See from the ship's frame", &flight.shipView);
        ImGui::SetItemTooltip("Renders with the ship's 4-velocity: aberration and Doppler shift from its motion.");
        ImGui::SliderFloat("Mouse authority", &flight.mouse, 0.5f, 12.0f, "%.1f");
        if (ImGui::Button("Stop ship")) cmds.Push(cmd::StopShip{});
        ImGui::SameLine();
        {
            char sp[96];   // a 48-char number plus " c (gamma ...)" or a unit
            const units::Value vs = HudSpeed(hud.speedUnit, view.flightSpeed);
            const double eps = flight.SpeedDeficit(scene.camera, body);
            if (std::strcmp(vs.unit, "c") == 0 && eps < 0.1)
            {
                char num[48];
                units::FormatFractionOfC(num, sizeof(num), 1.0 - eps, eps);
                FormatTo(sp, "{} c (gamma {:.4g})", num, flight.Gamma(scene.camera, body));
            }
            else
                units::FormatWithUnit(sp, sizeof(sp), vs);
            ui::Readout("speed %s   ship time %.1f M", sp, flight.tau);
            {
                static const char* const tiers[] = {"universe", "galaxy", "star system", "body"};
                const DVec3 gp = scene.nav.GalaxyPositionPc();
                ui::Readout("%s tier   %.1f pc from the galactic centre", tiers[static_cast<int>(scene.nav.CurrentTier())],
                            glm::length(gp));
            }
            if (flight.course.Active())
            {
                ui::Readout("Autopilot  %s   %s", flight.course.name.c_str(), flight.course.action);
                if (ImGui::Button("Disengage"))
                {
                    flight.course = {};
                }
            }
            DrawNearestStars(flight, scene, stars, cmds);
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        ImGui::Checkbox("Corner HUD", &hud.showCorner);
        ImGui::SetItemTooltip("Speed, position and ship time in the corners. Switched on with flight mode.");
        ImGui::Checkbox(view.binds->Label("Flight HUD", Action::Cockpit).c_str(), &hud.showCockpit);
        ImGui::Checkbox("3D cabin (desktop)", &hud.showCabin);
        ImGui::SetItemTooltip("Use physical instruments in place of the fighter HUD.");
        constexpr std::array frames{"Disk plane", "Home hole", "Automatic orbit"};
        ImGui::Combo(view.binds->Label("HUD reference", Action::HudFrame).c_str(), &flight.hudFrame, frames.data(), 3);
        ImGui::SetItemTooltip("Automatic tracks the local horizon in bound flight. Free flight uses inertial axes.");
        ImGui::Combo("Distance units", &hud.distUnit, units::DistNames(), static_cast<int>(units::Dist::Count));
        ImGui::SetItemTooltip("HUD and status bar distances. M = GM/c^2 of the hole (the scene's own unit);\n"
                              "physical units follow from the hole's mass (Companion star page). Auto keeps M\n"
                              "within 1000 M of the hole, then km, AU, light-years, then pc, kpc, Mpc, Gpc.");
        ImGui::Combo("Speed units", &hud.speedUnit, units::SpeedNames(), static_cast<int>(units::Speed::Count));
        ImGui::SetItemTooltip("HUD speeds. Auto: c from 1 %% of light speed, else km/s, else m/s.");
    }
}

void DrawCameraGroup(const UiView& view, const Scene& scene, const BlackHoleParams& body, const Timeline& timeline,
                     const TimelinePlayer& player)
{
    bool isOrbit = scene.camera.GetMode() == CameraMode::Orbit;
    ui::Readout("Mode: %s", isOrbit ? "Orbit" : "Free-fly");
    ui::Readout("[%s] Free-fly  [%s] Orbit", ImGui::GetKeyName(view.binds->Key(Action::FreeFly)), ImGui::GetKeyName(view.binds->Key(Action::Orbit)));
    if (isOrbit)
        ui::Readout("Left drag: rotate  Right drag: pan  Wheel: zoom");
    else
        ui::Readout("Mouse: look  %s%s%s%s: move  %s / %s: up / down  %s: faster",
                    ImGui::GetKeyName(view.binds->Key(Action::Forward)), ImGui::GetKeyName(view.binds->Key(Action::Left)),
                    ImGui::GetKeyName(view.binds->Key(Action::Back)), ImGui::GetKeyName(view.binds->Key(Action::Right)),
                    ImGui::GetKeyName(view.binds->Key(Action::Up)), ImGui::GetKeyName(view.binds->Key(Action::Down)),
                    ImGui::GetKeyName(view.binds->Key(Action::Sprint)));

    // ---- Detailed pose readout ----
    const BlackHoleParams& bp = body;
    const DVec3  pos   = scene.camera.GetWorldPosition();
    const DVec3  rel   = pos - bp.center;                 // hole-relative (KS Cartesian, spin along +Z)
    const double M     = bp.mass, a = bp.spin;
    const double A     = glm::dot(rel, rel) - a * a;
    const double r     = std::sqrt(std::max(0.5 * (A + std::sqrt(A * A + 4.0 * a * a * rel.z * rel.z)), 0.0));
    const double rH    = bp.OuterHorizon();
    const double cosT  = r > 0.0 ? std::clamp(rel.z / r, -1.0, 1.0) : 0.0;
    const double rErgo = M + std::sqrt(std::max(M * M - a * a * cosT * cosT, 0.0));
    const DMat4  invV  = glm::inverse(scene.camera.GetViewMatrix());
    const DVec3  right = DVec3(invV[0]), up = DVec3(invV[1]), fwd = -DVec3(invV[2]);
    const DQuat  q     = glm::quat_cast(glm::dmat3(invV));
    const double yaw = scene.camera.GetYaw(), pitch = scene.camera.GetPitch(), roll = scene.camera.GetRoll();
    const double deg = 180.0 / PI;

    ImGui::SeparatorText("Position");
    ui::Readout("World      (%.6f, %.6f, %.6f)", pos.x, pos.y, pos.z);
    ui::Readout("Hole-rel.  (%.6f, %.6f, %.6f)", rel.x, rel.y, rel.z);
    ui::Readout("|xyz|      %.6f M", glm::length(rel));
    ui::Readout("Kerr r     %.6f M   (r/r+ = %.5f)", r, r / std::max(rH, 1e-12));
    ui::Readout("r - r+     %.6f M   (horizon r+ = %.5f)", r - rH, rH);
    ui::Readout("Ergosphere r_E = %.5f here: %s", rErgo, r < rErgo ? "INSIDE" : "outside");
    ui::Readout("Above disk plane z = %+.6f M", rel.z);
    ui::Readout("Latitude   %+.4f deg   azimuth %+.4f deg",
                90.0 - std::acos(cosT) * deg, std::atan2(rel.y, rel.x) * deg);

    ImGui::SeparatorText("Rotation");
    ui::Readout("Yaw %+.4f  Pitch %+.4f  Roll %+.4f deg", yaw * deg, pitch * deg, roll * deg);
    ui::Readout("Forward  (%+.6f, %+.6f, %+.6f)", fwd.x, fwd.y, fwd.z);
    ui::Readout("Right    (%+.6f, %+.6f, %+.6f)", right.x, right.y, right.z);
    ui::Readout("Up       (%+.6f, %+.6f, %+.6f)", up.x, up.y, up.z);
    ui::Readout("Quat wxyz (%+.6f, %+.6f, %+.6f, %+.6f)", q.w, q.x, q.y, q.z);
    {
        const double rl = glm::length(rel);
        const double toHole = rl > 0.0 ? glm::dot(fwd, -rel / rl) : 0.0;
        ui::Readout("Angle to hole centre %.3f deg", std::acos(std::clamp(toHole, -1.0, 1.0)) * deg);
    }
    ui::Readout("FOV (vertical) %.3f deg", scene.camera.GetFovY() * deg);
    if (isOrbit)
    {
        const DVec3 t = scene.camera.GetTarget();
        ui::Readout("Orbit target (%.6f, %.6f, %.6f)", t.x, t.y, t.z);
        ui::Readout("Orbit distance %.6f  az %+.4f  el %+.4f deg", scene.camera.GetDistance(),
                    scene.camera.GetAzimuth() * deg, scene.camera.GetElevation() * deg);
    }
    ui::Readout("Observer hover %.2f", bp.cameraHover);

    // ---- Trajectory-sim telemetry of the current timeline sample ----
    if (const TimelineTelemetry* tm = view.telemetry)
    {
        // Plain decimals in the readable range, scientific notation outside it.
        auto num = [](double v) -> std::string {
            if (!std::isfinite(v))
                return "n/a";
            char b[48];
            const double av = std::abs(v);
            if (av != 0.0 && (av >= 1e5 || av < 1e-2)) FormatTo(b, "{:.3e}", v);
            else                                        FormatTo(b, "{:.3f}", v);
            return b;
        };
        ImGui::SeparatorText("Telemetry");
        ui::Readout("Sample t = %.4f s", player.sampleTime);
        if (std::isfinite(tm->speedLocal) || std::isfinite(tm->gamma))
        {
            // 1 - v/c keeps its digits when v -> c.
            const double gm = tm->gamma;
            const std::string oneMinus = (std::isfinite(gm) && gm > 1.0)
                                       ? num(physics::SpeedDeficitFromGamma(gm))
                                       : num(1.0 - tm->speedLocal);
            ui::Readout("Speed (vs ZAMO)  v/c %s   gamma %s   (1 - v/c %s)",
                        num(tm->speedLocal).c_str(), num(gm).c_str(), oneMinus.c_str());
        }
        if (std::isfinite(tm->properAccel_g))
            ui::Readout("Proper accel.    %s g", num(tm->properAccel_g).c_str());
        if (std::isfinite(tm->tidal_g))
        {
            std::string across = "subject";
            if (timeline.subject.valid && std::isfinite(timeline.subject.sizeM))
                across = num(timeline.subject.sizeM) + " m"
                       + (timeline.subject.name.empty() ? "" : " (" + timeline.subject.name + ")");
            ui::Readout("Tidal            %s g across %s", num(tm->tidal_g).c_str(), across.c_str());
            if (glm::length(tm->tidalAxis) > 0.0)
            {
                const DVec3 ax = tm->tidalAxis;
                ui::Readout("  stretch axis   (%+.4f, %+.4f, %+.4f)  screen (R %+.3f, U %+.3f, F %+.3f)",
                            ax.x, ax.y, ax.z, glm::dot(ax, right), glm::dot(ax, up), glm::dot(ax, fwd));
            }
        }
        if (std::isfinite(tm->radiationFlux_Wm2))
            ui::Readout("Radiation        %s W/m2", num(tm->radiationFlux_Wm2).c_str());
        if (std::isfinite(tm->temperatureK))
            ui::Readout("Temperature      %s K", num(tm->temperatureK).c_str());
        if (std::isfinite(tm->thrust))
            ui::Readout("Thrust           %.0f %%", std::clamp(tm->thrust, 0.0, 1.0) * 100.0);
        if (tm->hasU)
            ui::Readout("u^mu (%+.6g, %+.6g, %+.6g, %+.6g)%s", tm->u.x, tm->u.y, tm->u.z, tm->u.w,
                        bp.cameraVelocityBlend > 0.0f ? "  [rendering from it]" : "");
    }
    else if (player.sampleHasTelemetry)
    {
        ImGui::SeparatorText("Telemetry");
        ImGui::TextDisabled("(camera moved off the timeline pose)");
    }

    // Full-precision pose as a timeline key, ready to paste into a timeline JSON / a chat.
    if (ImGui::Button("Copy pose (timeline key JSON)"))
    {
        char buf[512];
        FormatTo(buf,
                      "{{\"pos\": [{:.17g}, {:.17g}, {:.17g}], \"yaw\": {:.17g}, \"pitch\": {:.17g}, "
                      "\"roll\": {:.17g}, \"fovY\": {:.17g}}}",
                      pos.x, pos.y, pos.z, yaw, pitch, roll, scene.camera.GetFovY());
        ImGui::SetClipboardText(buf);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Copies the exact camera pose (world position, yaw/pitch/roll in radians, FOV)\n"
                          "in the timeline key format.");
}

void DrawStatsGroup(const UiView& view)
{
    const float dt = view.dt;
    ui::Readout("FPS   : %.1f", dt > 0.f ? 1.f / dt : 0.f);
    ui::Readout("Frame : %.2f ms", dt * 1000.f);

    ImGui::SeparatorText("GPU");
    if (view.passMs)
        for (const auto& [name, ms] : *view.passMs)
            ui::Readout("%-20s %.2f ms", name.c_str(), ms);

}

namespace {
void DrawNearestStars(const FlightModel& flight, const Scene& scene, const universe::NearStarField& field, UiCommands& cmds)
{
    if (!ImGui::TreeNodeEx("Systems and warp", ImGuiTreeNodeFlags_DefaultOpen))
        return;
    const auto stars = field.Nearest(scene.nav.GalaxyModelPositionPc(), scene.nav.GalaxyToTierMatrix(), 8);
    if (stars.empty())
        ImGui::TextDisabled("No generated stars here (outside the galaxy, or the starfield is off).");
    for (size_t i = 0; i < stars.size(); ++i)
    {
        const universe::NearStarInfo& s = stars[i];
        char dist[48];
        if (s.distPc < universe::kSystemRangePc)
            FormatTo(dist, "{:.1f} AU", s.distPc * universe::kAuPerPc);
        else
            FormatTo(dist, "{:.2f} pc ({:.2f} ly)", s.distPc, s.distPc * 3.26156);
        const auto name = universe::StarDesignation(s.id);
        ImGui::PushID(name.c_str());
        ImGui::Text("%s  %c  %.3g Lsun  %.0f K", name.c_str(), s.cls, s.lum, s.temp);
        ImGui::SameLine();
        ImGui::TextDisabled("%s", dist);
        if (ImGui::SmallButton("Warp autopilot")) cmds.Push(cmd::FlyToStar{s, true});
        ImGui::SetItemTooltip("Leaves gravity mode. Clears nearby bodies, aligns and charges before warp.");
        ImGui::SameLine();
        if (ImGui::SmallButton("Jump")) cmds.Push(cmd::FlyToStar{s});
        const auto planets = field.Planets(s.id);
        static constexpr std::array types = {"Rock", "Arid", "Temperate", "Ice", "Steam", "Sub-Neptune", "Ice giant", "Gas giant"};
        for (size_t j = 0; j < planets.size(); ++j)
        {
            const auto& p = planets[j];
            ImGui::PushID(static_cast<int>(j));
            if (ImGui::SmallButton("Approach")) cmds.Push(cmd::FlyToStar{s, true, static_cast<int>(j)});
            ImGui::SameLine();
            ImGui::Text("%d  %s   %.2f AU   %d moons", int(j+1), types[static_cast<int>(p.type)],
                        p.body.orbit.radiusKm * 1000 / universe::kMetersPerAu, static_cast<int>(p.moons.size()));
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    ImGui::TreePop();
}
} // namespace

namespace {

void DrawDisplaySection(const UiView& view, DisplaySettings& display, float& ditherStrength)
{
    ImGui::SeparatorText("Display");
    ui::Readout("Output       : %s", OutputStatusLine(view.outputMode, view.paperWhiteNits).c_str());
    const DisplayOutputState* out = view.output;
    if (out && out->display)
    {
        const DisplayInfo& d = *out->display;
        ui::Readout("Monitor      : %s", d.name.c_str());
        ui::Readout("Windows HDR  : %s, %d bits per colour", d.hdrActive ? "on" : "off", d.bitsPerColour);
        ui::Readout("Peak         : %.0f nits (reported), SDR white %.0f nits", d.peakNits, d.sdrWhiteNits);
    }
    else
        ui::Readout("Monitor      : not reported (counts as SDR)");
    if (out && out->polled && !out->choice.reason.empty())
        ImGui::TextDisabled("%s", out->choice.reason.c_str());
    if (view.vrActive)
        ImGui::TextDisabled("VR is on: the desktop window stays 8-bit sRGB.");

    static constexpr const char* kModes[] = {"Auto", "SDR (deepest)", "SDR 8-bit", "HDR scRGB", "HDR10"};
    static constexpr OutputModeSetting kModeValues[] = {OutputModeSetting::Auto, OutputModeSetting::Sdr,
                                                        OutputModeSetting::Sdr8, OutputModeSetting::ScRgb,
                                                        OutputModeSetting::Hdr10};
    int modeIdx = static_cast<int>(std::find(std::begin(kModeValues), std::end(kModeValues), display.mode)
                                   - std::begin(kModeValues));
    ImGui::BeginDisabled(view.outputModeEnv);
    if (ImGui::Combo("Output", &modeIdx, kModes, IM_ARRAYSIZE(kModes)))
        display.mode = kModeValues[std::clamp(modeIdx, 0, IM_ARRAYSIZE(kModes) - 1)];
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", view.outputModeEnv
        ? "Set by BHR_HDR for this run."
        : "Auto: HDR only when the monitor has Windows HDR on, else the deepest SDR swapchain\n"
          "(10-bit, then fp16); 8-bit sRGB only when nothing deeper is offered. A deeper\n"
          "swapchain is what removes the banding of dark gradients. Renders and EXR files\n"
          "do not depend on this.");
    ImGui::SliderFloat("Paper white", &display.paperWhiteNits, 0.0f, kPaperWhiteMax,
                       display.paperWhiteNits > 0.0f ? "%.0f nits" : "from Windows", ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("HDR: how bright white in the picture is. 0 follows the Windows \"SDR content\n"
                          "brightness\" slider, so the view matches the other windows.");
    ImGui::SliderFloat("Peak", &display.peakNits, 0.0f, kPeakNitsMax,
                       display.peakNits > 0.0f ? "%.0f nits" : "from monitor", ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("HDR10 metadata: the brightest the monitor shows. 0 uses what the monitor reports.");
    ImGui::SliderFloat("UI white", &display.uiWhite, 0.25f, 4.0f, "%.2f x paper white", ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("HDR: brightness of the panels and the HUD, relative to paper white.");

    static constexpr const char* kDither[] = {"Auto (8-bit outputs)", "Always", "Off"};
    int ditherIdx = static_cast<int>(display.dither);
    if (ImGui::Combo("Dither mode", &ditherIdx, kDither, IM_ARRAYSIZE(kDither)))
        display.dither = static_cast<DitherMode>(std::clamp(ditherIdx, 0, IM_ARRAYSIZE(kDither) - 1));
    ImGui::SetItemTooltip("Auto: the dither runs where the output is 8 bits (the 8-bit swapchain, the VR eyes).\n"
                          "A deeper swapchain does not band, so it needs none.");
    DitherSlider(ditherStrength);
}

} // namespace

} // namespace bhr
