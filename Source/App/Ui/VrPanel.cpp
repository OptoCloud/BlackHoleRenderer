// The VR group (only with a headset, real or simulated): what the headset is, the frame-rate
// governor's aim and floors, the rig, the in-headset panel. Recenter is a command.

#include "App/Ui/Panels.h"
#include "App/State/PostState.h"
#include "App/State/VrGovernor.h"
#include "App/State/VrSettings.h"
#include "App/Ui/UiCommands.h"
#include "App/Ui/UiHelpers.h"
#include "App/Ui/UiView.h"

#include <imgui.h>
#include "UI/UiKit.h"

#include <algorithm>

namespace bhr {

void DrawVrPanel(const UiView& view, VrSettings& vr, VrGovernor& gov, PostState& post, UiCommands& cmds)
{
    ui::Readout("Headset : %s", view.vrHmdName);
    ui::Readout("Runtime : %s, %.0f Hz", view.vrSimulated ? "simulated" : "SteamVR", view.vrDisplayHz);
    ui::Readout("Eye     : %u x %u", view.vrEyeW, view.vrEyeH);
    ui::Readout("Tracer  : %s", vr.singlePrecision ? "float32 (fast)" : "float64 (BHR_VR_FP64)");

    ImGui::SeparatorText("Frame rate");
    const float fps = gov.wallMs > 0.0f ? 1000.0f / gov.wallMs : 0.0f;
    ui::Readout("Rendering : %.1f fps (%.1f ms apart)", fps, gov.wallMs);
    ui::Readout("Cost      : %.1f ms %s", gov.frameMs,
                gov.costTimed ? "(GPU + CPU, what the governor steers by)" : "(wall time: no GPU timestamps)");
    ui::Readout("Traced    : %u x %u (%.0f%% scale)", view.vrActiveW, view.vrActiveH,
                gov.resScale * 100.0f);
    ui::Readout("Density   : %.0f%% of near-hole rays per frame", gov.density * 100.0f);
    ImGui::SliderFloat("Target FPS", &gov.targetFps, kVrMinFps, std::max(view.vrDisplayHz, 60.0f), "%.0f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The governor trades ray density for speed to hold this rate; the resolution stays put.\n"
                          "It never lets the headset fall below %.0f fps: a slower frame halves the budget at once.\n"
                          "Lower target = denser rays; the compositor reprojects between frames.", kVrMinFps);

    // Applied on release: a new eye size rebuilds the post FX kernel, which takes seconds.
    static float pendingScale = -1.0f;
    float scale = pendingScale >= 0.0f ? pendingScale : gov.scale;
    if (ImGui::SliderFloat("Resolution", &scale, kFloorResScale, 1.0f, "%.2f x"))
        pendingScale = scale;
    if (ImGui::IsItemDeactivatedAfterEdit() && pendingScale >= 0.0f)
    {
        gov.scale = pendingScale;
        pendingScale = -1.0f;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Eye resolution as a fraction of the headset's full size. It never changes on its own:\n"
                          "under load the ray density and then the frame rate give way.");
    ImGui::SliderFloat("Lowest ray density", &gov.minDensity, kFloorDensity, 1.0f, "%.2f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Smallest share of the near-hole rays traced each frame; the rest are filled in from\n"
                          "neighbours and earlier frames, which is what smears when it gets low.");

    ImGui::SliderFloat("Analytic far field (M)", &vr.weakFieldM, 0.0f, 100.0f, "%.0f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Rays passing farther than this from the hole (and clear of the disk and objects) use a\n"
                          "closed-form light-bending formula instead of the geodesic integrator: several times faster.\n"
                          "0 = integrate every ray (exact, much slower). Raise it if you see a faint ring in the stars.");

    ImGui::SliderInt("Max geodesic steps", &vr.maxSteps, 16, 192);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("A frame takes at least as long as its slowest ray, and the slowest rays are the ones\n"
                          "circling the photon ring. Rays that run out of steps are drawn black: lower = faster,\n"
                          "but the shadow's edge and the thin rings around it lose detail.");

    ImGui::SeparatorText("View");
    ImGui::SliderFloat("World scale (M per metre)", &vr.worldScale, 0.01f, 100.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("How far one real metre of head movement (and your eye separation) reaches in the scene.\n"
                          "Larger = you are a giant: stronger stereo depth and parallax, the hole looks like a model.");

    ImGui::SeparatorText("In the headset");
    ImGui::Checkbox("Show the GUI in the headset", &vr.panelEnabled);
    ImGui::SetItemTooltip("The menu opens as a panel fixed in front of you; point the right controller at it\n"
                          "and pull the trigger to click. Right menu / A button opens and closes it.");
    ImGui::BeginDisabled(!vr.panelEnabled);
    ImGui::Checkbox("HUD while flying", &vr.hudInHeadset);
    ImGui::SliderFloat("HUD field of view (deg)", &vr.hudFovDeg, 40.0f, 160.0f, "%.0f");
    ImGui::SetItemTooltip("How far around you the flying HUD wraps (a curved sheet, centred on where the head looks).");
    ImGui::SliderFloat("Panel width (m)", &vr.panelWidthM, 0.6f, 3.0f, "%.2f");
    ImGui::SliderFloat("Panel distance (m)", &vr.panelDistM, 0.8f, 4.0f, "%.2f");
    ImGui::EndDisabled();
    ImGui::SliderFloat("Turn rate (deg/s)", &vr.turnRate, 20.0f, 180.0f, "%.0f");
    {
        const UiView::VrPad& cl = view.vrPads[0];
        const UiView::VrPad& cr = view.vrPads[1];
        ui::Readout("Left  : %s  stick %+.2f %+.2f  trigger %.2f", cl.connected ? "ok  " : "none", cl.stickX, cl.stickY, cl.trigger);
        ui::Readout("Right : %s  stick %+.2f %+.2f  trigger %.2f", cr.connected ? "ok  " : "none", cr.stickX, cr.stickY, cr.trigger);
        ImGui::TextDisabled("Left stick: move. Right stick: turn, up/down. Right trigger: faster, left: slower.\n"
                            "Right menu or A: menu. Left menu or A: recenter.");
    }
    if (ImGui::Button("Recenter"))
        cmds.Push(cmd::RecenterVR{});
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Make your current head position and facing the camera's. The mouse / keyboard camera\n"
                          "(orbit, free-fly) still moves the whole rig.");
    ImGui::Checkbox("Mirror both eyes", &vr.mirrorBoth);
    ImGui::Checkbox("Post FX (bloom, tone map, grain)", &post.livePostEnabled);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Settings are on the Post FX tab.");

    ImGui::TextWrapped("VR uses the fast preview tracer. The full-quality render is desktop-only.");
}

} // namespace bhr
