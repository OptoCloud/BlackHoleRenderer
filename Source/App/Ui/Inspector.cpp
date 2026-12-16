// The side panel's inspector groups (Renderer, Black Hole, Flight, Camera, Stats) and the
// GUI's top level: which panels draw in which state.

#include "App/Application.h"
#include "App/Ui/Panels.h"
#include "App/Ui/UiHelpers.h"
#include "VR/VRSystem.h"
#include "App/AppUtil.h"

#include <imgui.h>
#include "UI/UiKit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace bhr {

void Application::DrawPanels(const UiView& view)
{
    if (m_shell.ui == UiState::Startup)
    {
        DrawMainMenu(view, {m_startup, m_shellUi, m_timelineUi, m_hud, m_jobs, m_pacing, m_mode.fullQuality, TracedBody(), m_binds, m_input, m_menuBg}, m_uiCmds);
        return;
    }
    DrawHud(view, m_hud, m_shell, m_panel, m_timeline, m_player, m_flight, m_uiCmds);
    if (m_shell.ui == UiState::Render)
    {
        DrawRenderStudio(view, m_shellUi, m_mode, m_mode.fullQuality, m_jobs, TracedBody(), m_startup, m_hud, m_post,
                         m_live.ditherStrength, m_uiCmds);
        DrawJobOverlay(view, m_jobs, m_uiCmds);
        return;
    }
    if (!BeginSidePanel(view, m_panel, m_shell, m_startup, m_hud, m_binds, m_input, m_uiCmds))
    {
        DrawJobOverlay(view, m_jobs, m_uiCmds);
        return;
    }

    // One scrolling column of collapsible groups (the search box filters them).
    {
        // ── Renderer tab ──────────────────────────────────────────────────
        if (BeginPanelGroup(m_panel, "Renderer"))
        {
            DrawRendererGroup(view);
            EndPanelGroup();
        }

        // ── Black Hole tab (hidden in Sky-only mode) ───────────────────────
        if (BeginPanelGroup(m_panel, "Black Hole", "Black Hole|Disk|Objects|Sky|Camera"))
        {
            DrawBlackHoleGroup(view, m_panel, TracedBody(), m_files, m_uiCmds);
            EndPanelGroup();
        }

        // ── VR tab (only with a headset, real or simulated) ───────────────
        if (BeginPanelGroup(m_panel, "Flight"))
        {
            DrawFlightGroup(view);
            EndPanelGroup();
        }
        if (m_vr->IsActive() && BeginPanelGroup(m_panel, "VR"))
        {
            DrawVRPanel();
            EndPanelGroup();
        }

        // ── Camera tab ────────────────────────────────────────────────────
        if (BeginPanelGroup(m_panel, "Camera"))
        {
            DrawCameraGroup(view);
            EndPanelGroup();
        }

        // Timeline tab
        if (BeginPanelGroup(m_panel, "Timeline"))
        {
            DrawTimelinePanel(view, m_timeline, m_player, m_timelineUi, m_post, m_mode, m_jobs, TracedBody(), m_uiCmds);
            EndPanelGroup();
        }

        // ── Sky tab ───────────────────────────────────────────────────────
        if (BeginPanelGroup(m_panel, "Sky"))
        {
            ImGui::BeginDisabled(RenderLocked());
            DrawSkyPanel();
            ImGui::EndDisabled();
            EndPanelGroup();
        }

        // ── Post FX tab ───────────────────────────────────────────────────
        if (BeginPanelGroup(m_panel, "Post FX"))
        {
            // Realtime GPU post FX. The CPU grade of a finished frame lives in render mode.
            DrawLivePostPanel(view, m_post, m_uiCmds);
            EndPanelGroup();
        }

        // ── Stats tab ─────────────────────────────────────────────────────
        if (BeginPanelGroup(m_panel, "Stats"))
        {
            DrawStatsGroup(view);
            EndPanelGroup();
        }

    }

    EndSidePanel();

    DrawJobOverlay(view, m_jobs, m_uiCmds);
}

void Application::DrawRendererGroup(const UiView& view)
{
    ImGui::TextWrapped("The view is the realtime preview. A full-quality render is made in render mode: "
                       "pick the size and quality there, render, then grade and save.");
    if (ui::AccentButton("Render...  (R)", ImVec2(160.0f * ui::Scale(), 0)))
        EnterRenderStudio();
    ImGui::SetItemTooltip("Opens render mode. Camera and scene controls are locked until you leave it.");
    ImGui::SameLine();
    if (ImGui::Button(m_binds.Label("Screenshot", Action::Screenshot).c_str()))
        m_quickShotPending = true;
    ImGui::SetItemTooltip("Saves what is on screen right now to screenshots/ as a linear EXR. No full render.");

    ImGui::SeparatorText("Quick render");
    {
        char label[64];
        std::snprintf(label, sizeof(label), "Quick render (%s)", ImGui::GetKeyName(Key(Action::QuickRender)));
        ImGui::BeginDisabled(m_vr->IsActive());
        if (ImGui::Button(label))
            StartQuickRender();
        ImGui::SetItemTooltip("Traces the view as it is now, in place. Nothing is locked: move the camera or\n"
                              "change a setting and the realtime preview is back.");
        QualityCombo("Quick quality", m_mode.quickQuality);
        ImGui::Checkbox("Quick render by itself when the view rests", &m_mode.idleRefine);
        ImGui::BeginDisabled(!m_mode.idleRefine);
        ImGui::SliderFloat("Rest time", &m_mode.idleRefineDelay, 0.5f, 30.0f, "%.1f s", ImGuiSliderFlags_Logarithmic);
        ImGui::EndDisabled();
        ImGui::EndDisabled();
    }

    ImGui::SeparatorText("Preview");
    const char* presets[] = {"Ultra-fast", "Fast", "Balanced", "Quality"};
    int qIdx = static_cast<int>(m_live.sparse.GetQuality());
    if (ImGui::Combo("Quality", &qIdx, presets, IM_ARRAYSIZE(presets)))
    {
        m_live.sparse.SetQuality(static_cast<SparseRenderer::QualityPreset>(qIdx));
        m_live.sparse.Invalidate();
    }
    ui::Readout("Tracer       : %s", m_live.previewSinglePrecision ? "float32" : "float64 (BHR_PREVIEW_FP64)");
    ui::Readout("Density      : %5.1f %%", m_live.sparse.GetDensity() * 100.0f);
    ui::Readout("Frames since move: %u", m_live.sparse.GetFramesSinceInvalidation());
    if (ImGui::Button("Reset accumulation"))
        m_live.sparse.Invalidate();
    ImGui::SliderInt("Preview max steps", &m_live.previewSteps, static_cast<int>(kPreviewSteps.lo),
                     static_cast<int>(kPreviewSteps.hi), "%d", ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("Integrator steps per ray in the realtime preview. More reaches further through the disk\n"
                          "and closer to the photon ring, and costs frame rate. The full render has its own limit.");
    ImGui::Checkbox("Stop tracing once the preview has settled", &m_live.previewHold);
    ImGui::SetItemTooltip("The preview reaches one ray per pixel and would then trace the same picture again "
                          "every frame. With this on the GPU rests until the camera or a setting changes.");
    if (m_live.previewSettled) { ImGui::SameLine(); ImGui::TextDisabled("idle"); }
    DitherSlider(m_live.ditherStrength);

    ImGui::SeparatorText("Distance");
    ImGui::Checkbox("Drop the hole when it no longer changes the picture", &m_mode.farCull);
    ImGui::SetItemTooltip("Far enough away the hole and everything around it is smaller than a pixel: the sky is drawn\n"
                          "alone. Further still, or with the hole out of view, not even a star would move: unloaded.");
    ImGui::SliderFloat("Tolerance", &m_mode.farPixels, 0.25f, 8.0f, "%.2f px", ImGuiSliderFlags_Logarithmic);
    {
        const char* names[] = {"traced", "sky only (point lens ignored)", "unloaded"};
        ui::Readout("Distance      : %.4g M   [%s%s]", m_far.dist, names[std::clamp(m_far.tier, 0, 2)],
                    m_far.culled ? ", out of view" : "");
        ui::Readout("Sky only from : %.4g M", m_far.skyDist);
        ui::Readout("Unloaded from : %.4g M", m_far.unloadDist);
    }

    ImGui::SeparatorText("Controls");
    ImGui::Checkbox(m_binds.Label("Lock camera and scene", Action::Lock).c_str(), &m_mode.renderLock);
    ImGui::SameLine();
    if (RenderLocked())
        ImGui::TextColored(ui::Warn(), "LOCKED: %s", LockReason());
    else
        ImGui::TextDisabled("unlocked");

    ImGui::SeparatorText("GPU budget for jobs");
    GpuShareSlider("GPU share", m_jobs);
    BudgetSlider("Job chunk budget", m_jobs.jobBudgetMs, kJobBudgetMs);
    ImGui::SetItemTooltip("GPU time per submission during a background job. Hard cap 1000 ms (the Windows GPU watchdog is 2 s).");
    BudgetSlider("Render chunk budget", m_jobs.liveBudgetMs, kLiveBudgetMs);
    ImGui::SetItemTooltip("GPU time per frame while render mode traces. Smaller keeps the window responsive.");
    if (!m_jobs.status.empty())
        ImGui::TextWrapped("%s", m_jobs.status.c_str());
}

void Application::DrawFlightGroup(const UiView& view)
{
    {
        bool fm = m_flight.on;
        ImGui::BeginDisabled(RenderLocked());
        if (ImGui::Checkbox(m_binds.Label("Thrusters", Action::Flight).c_str(), &fm)) SetFlightMode(fm);
        ImGui::SetItemTooltip("Opt-in. Keys push the ship instead of moving it, so speed persists; the mouse and the\n"
                              "roll keys add spin. %s brakes, %s levels the horizon, the wheel changes the thrust.\n"
                              "The flight HUD and the cockpit are shown in this mode only.",
                              ImGui::GetKeyName(Key(Action::Brake)), ImGui::GetKeyName(Key(Action::Level)));
        ImGui::BeginDisabled(!m_flight.on);
        if (ImGui::Checkbox("Gravity acts on the ship", &m_flight.gravity)) m_flight.seeded = false;
        ImGui::SetItemTooltip("Opt-in. The ship follows a timelike geodesic of the hole: it falls, orbits and is dragged\n"
                              "around a spinning hole. Thrust changes its momentum. Time is the ship's own (proper) time.\n"
                              "The ship's attitude is not affected. The flight stops at the horizon.");
        ImGui::SliderFloat("Thrust", &m_flight.thrust, 0.0005f, 2.0f, "%.4f c^2/M", ImGuiSliderFlags_Logarithmic);
        ImGui::SliderFloat("Time rate", &m_flight.timeRate, 0.1f, 100.0f, "%.1f M per second", ImGuiSliderFlags_Logarithmic);
        ImGui::SetItemTooltip("Ship time that passes per real second. An orbit at r = 10 M takes about 200 M.");
        ImGui::SliderFloat("Spin damping", &m_flight.spinDamping, 0.0f, 8.0f, "%.1f /s");
        ImGui::SetItemTooltip("How hard stabilised RCS damps the ship's spin.");
        ImGui::Checkbox(m_binds.Label("Stabilised RCS", Action::Stabilize).c_str(), &m_flight.stabilize);
        ImGui::SetItemTooltip("On: the ship cancels its own spin. Off: it keeps turning until you counter it.");
        ImGui::Checkbox("See from the ship's frame", &m_flight.shipView);
        ImGui::SetItemTooltip("Renders with the ship's 4-velocity: aberration and Doppler shift from its motion.");
        ImGui::SliderFloat("Mouse authority", &m_flight.mouse, 0.5f, 12.0f, "%.1f");
        if (ImGui::Button("Stop ship")) StopShip();
        ImGui::SameLine();
        {
            char sp[96];   // a 48-char number plus " c (gamma ...)" or a unit
            const units::Value vs = HudSpeed(m_hud.speedUnit, FlightSpeed());
            const double eps = m_flight.SpeedDeficit(m_scene.camera, TracedBody());
            if (std::strcmp(vs.unit, "c") == 0 && eps < 0.1)
            {
                char num[48];
                units::FormatFractionOfC(num, sizeof(num), 1.0 - eps, eps);
                std::snprintf(sp, sizeof(sp), "%s c (gamma %.4g)", num, m_flight.Gamma(m_scene.camera, TracedBody()));
            }
            else
                units::FormatWithUnit(sp, sizeof(sp), vs);
            ui::Readout("speed %s   ship time %.1f M", sp, m_flight.tau);
            {
                static const char* const tiers[] = {"universe", "galaxy", "star system", "body"};
                const DVec3 gp = m_scene.nav.GalaxyPositionPc();
                ui::Readout("%s tier   %.1f pc from the galactic centre", tiers[static_cast<int>(m_scene.nav.CurrentTier())],
                            glm::length(gp));
            }
            DrawNearestStars();
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        ImGui::Checkbox("Corner HUD", &m_hud.showCorner);
        ImGui::SetItemTooltip("Speed, position and ship time in the corners. Switched on with flight mode.");
        ImGui::Checkbox(m_binds.Label("Cockpit overlay", Action::Cockpit).c_str(), &m_hud.showCockpit);
        ImGui::SetItemTooltip("Pitch ladder, heading and the other cockpit instruments. Switched on with flight mode.");
        const char* frames[] = {"Disk plane", "The hole (like a planet)"};
        ImGui::Combo(m_binds.Label("HUD reference", Action::HudFrame).c_str(), &m_flight.hudFrame, frames, 2);
        ImGui::SetItemTooltip("What the pitch ladder, heading and Level (V) refer to. 'The hole': down is toward the\n"
                              "hole, the zero line is the local horizon, heading is from north (the spin axis).");
        ImGui::Combo("Distance units", &m_hud.distUnit, units::DistNames(), static_cast<int>(units::Dist::Count));
        ImGui::SetItemTooltip("HUD and status bar distances. M = GM/c^2 of the hole (the scene's own unit);\n"
                              "physical units follow from the hole's mass (Companion star page). Auto keeps M\n"
                              "within 1000 M of the hole, then km, AU, light-years, then pc, kpc, Mpc, Gpc.");
        ImGui::Combo("Speed units", &m_hud.speedUnit, units::SpeedNames(), static_cast<int>(units::Speed::Count));
        ImGui::SetItemTooltip("HUD speeds. Auto: c from 1 %% of light speed, else km/s, else m/s.");
    }
}

void Application::DrawCameraGroup(const UiView& view)
{
    bool isOrbit = m_scene.camera.GetMode() == CameraMode::Orbit;
    ui::Readout("Mode: %s", isOrbit ? "Orbit" : "Free-fly");
    ui::Readout("[%s] Free-fly  [%s] Orbit", ImGui::GetKeyName(Key(Action::FreeFly)), ImGui::GetKeyName(Key(Action::Orbit)));
    if (isOrbit)
        ui::Readout("Left drag: rotate  Right drag: pan  Wheel: zoom");
    else
        ui::Readout("Mouse: look  %s%s%s%s: move  %s / %s: up / down  %s: faster",
                    ImGui::GetKeyName(Key(Action::Forward)), ImGui::GetKeyName(Key(Action::Left)),
                    ImGui::GetKeyName(Key(Action::Back)), ImGui::GetKeyName(Key(Action::Right)),
                    ImGui::GetKeyName(Key(Action::Up)), ImGui::GetKeyName(Key(Action::Down)),
                    ImGui::GetKeyName(Key(Action::Sprint)));

    // ---- Detailed pose readout ----
    const BlackHoleParams& bp = TracedBody();
    const DVec3  pos   = m_scene.camera.GetWorldPosition();
    const DVec3  rel   = pos - bp.center;                 // hole-relative (KS Cartesian, spin along +Z)
    const double M     = bp.mass, a = bp.spin;
    const double A     = glm::dot(rel, rel) - a * a;
    const double r     = std::sqrt(std::max(0.5 * (A + std::sqrt(A * A + 4.0 * a * a * rel.z * rel.z)), 0.0));
    const double rH    = bp.OuterHorizon();
    const double cosT  = r > 0.0 ? std::clamp(rel.z / r, -1.0, 1.0) : 0.0;
    const double rErgo = M + std::sqrt(std::max(M * M - a * a * cosT * cosT, 0.0));
    const DMat4  invV  = glm::inverse(m_scene.camera.GetViewMatrix());
    const DVec3  right = DVec3(invV[0]), up = DVec3(invV[1]), fwd = -DVec3(invV[2]);
    const DQuat  q     = glm::quat_cast(glm::dmat3(invV));
    const double yaw = m_scene.camera.GetYaw(), pitch = m_scene.camera.GetPitch(), roll = m_scene.camera.GetRoll();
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
    ui::Readout("FOV (vertical) %.3f deg", m_scene.camera.GetFovY() * deg);
    if (isOrbit)
    {
        const DVec3 t = m_scene.camera.GetTarget();
        ui::Readout("Orbit target (%.6f, %.6f, %.6f)", t.x, t.y, t.z);
        ui::Readout("Orbit distance %.6f  az %+.4f  el %+.4f deg", m_scene.camera.GetDistance(),
                    m_scene.camera.GetAzimuth() * deg, m_scene.camera.GetElevation() * deg);
    }
    ui::Readout("Observer hover %.2f", bp.cameraHover);

    // ---- Trajectory-sim telemetry of the current timeline sample ----
    if (const TimelineTelemetry* tm = CurrentTelemetry())
    {
        // Plain decimals in the readable range, scientific notation outside it.
        auto num = [](double v) -> std::string {
            if (!std::isfinite(v))
                return "n/a";
            char b[48];
            const double av = std::abs(v);
            std::snprintf(b, sizeof(b), (av != 0.0 && (av >= 1e5 || av < 1e-2)) ? "%.3e" : "%.3f", v);
            return b;
        };
        ImGui::SeparatorText("Telemetry");
        ui::Readout("Sample t = %.4f s", m_player.sampleTime);
        if (std::isfinite(tm->speedLocal) || std::isfinite(tm->gamma))
        {
            // 1 - v/c keeps its digits when v -> c.
            const double gm = tm->gamma;
            const std::string oneMinus = (std::isfinite(gm) && gm > 1.0)
                                       ? num(1.0 / (gm * gm * (1.0 + std::sqrt(1.0 - 1.0 / (gm * gm)))))
                                       : num(1.0 - tm->speedLocal);
            ui::Readout("Speed (vs ZAMO)  v/c %s   gamma %s   (1 - v/c %s)",
                        num(tm->speedLocal).c_str(), num(gm).c_str(), oneMinus.c_str());
        }
        if (std::isfinite(tm->properAccel_g))
            ui::Readout("Proper accel.    %s g", num(tm->properAccel_g).c_str());
        if (std::isfinite(tm->tidal_g))
        {
            std::string across = "subject";
            if (m_timeline.subject.valid && std::isfinite(m_timeline.subject.sizeM))
                across = num(m_timeline.subject.sizeM) + " m"
                       + (m_timeline.subject.name.empty() ? "" : " (" + m_timeline.subject.name + ")");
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
    else if (m_player.sampleHasTelemetry)
    {
        ImGui::SeparatorText("Telemetry");
        ImGui::TextDisabled("(camera moved off the timeline pose)");
    }

    // Full-precision pose as a timeline key, ready to paste into a timeline JSON / a chat.
    if (ImGui::Button("Copy pose (timeline key JSON)"))
    {
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "{\"pos\": [%.17g, %.17g, %.17g], \"yaw\": %.17g, \"pitch\": %.17g, "
                      "\"roll\": %.17g, \"fovY\": %.17g}",
                      pos.x, pos.y, pos.z, yaw, pitch, roll, m_scene.camera.GetFovY());
        ImGui::SetClipboardText(buf);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Copies the exact camera pose (world position, yaw/pitch/roll in radians, FOV)\n"
                          "in the timeline key format.");
}

void Application::DrawStatsGroup(const UiView& view)
{
    float dt = m_timer.DeltaTime();
    ui::Readout("FPS   : %.1f", dt > 0.f ? 1.f / dt : 0.f);
    ui::Readout("Frame : %.2f ms", dt * 1000.f);

    ImGui::SeparatorText("GPU");
    for (auto& [name, ms] : m_renderer.GetTimestamps().GetAllTimesMs())
        ui::Readout("%-20s %.2f ms", name.c_str(), ms);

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
