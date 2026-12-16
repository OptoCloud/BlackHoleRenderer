// The grade's controls: the post settings (shared by the live GPU post FX, render mode's CPU
// grade and VR), the two panels around them, and the output dither.

#include "App/State/PostState.h"
#include "App/Ui/Panels.h"
#include "App/Ui/UiCommands.h"
#include "App/Ui/UiView.h"
#include "PostProcessCore/OutputDither.h"
#include "UI/BloomControls.h"
#include "UI/PostEffectControls.h"
#include "UI/UiKit.h"

#include <imgui.h>

#include <cmath>
#include <optional>

namespace bhr {

namespace {

// BHR_DITHER, read once: it wins over the setting for the whole run.
const std::optional<float>& EnvDither()
{
    static const std::optional<float> env = post::EnvDitherStrength();
    return env;
}

} // namespace

bool DrawPostSettingsControls(const UiView& v, PostState& post, UiCommands& cmds)
{
    bool ch = false;
    auto& s = post.settings;

    const char* tonemaps[] = {"None", "Reinhard", "ACES", "AgX"};
    int tm = static_cast<int>(s.tonemap);
    if (ImGui::Combo("Tonemap", &tm, tonemaps, IM_ARRAYSIZE(tonemaps)))
    { s.tonemap = static_cast<post::TonemapOperator>(tm); ch = true; }
    ch |= ImGui::SliderFloat("Exposure EV", &s.exposureEV, -4.0f, 4.0f);
    ch |= ImGui::SliderFloat("Extra gamma", &s.gamma,      1.0f, 3.0f);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("1.0 is correct: the sRGB swapchain already applies the display curve. Anything above 1 is a deliberate lift on top of it.");

    ImGui::SeparatorText("Bloom");
    ch |= ui::BloomControls(s);
    ImGui::SeparatorText("Lens");
    ch |= ui::LensDirtControls(s);

    ImGui::SeparatorText("Lens flare (physically-based)");
    ch |= ImGui::Checkbox   ("Flare",           &s.flareEnable);
    ch |= ImGui::SliderFloat("Flare intensity", &s.flareIntensity, 0.0f, 1.0f);

    ImGui::TextDisabled("Aperture (iris)");
    ch |= ImGui::SliderInt  ("Blades",          &s.apertureBlades,    0,   16);
    ch |= ImGui::SliderFloat("Rotation",        &s.apertureRotation, -3.1416f, 3.1416f);
    ch |= ImGui::SliderFloat("Roundness",       &s.apertureRoundness, 0.0f, 1.0f);
    ch |= ImGui::SliderFloat("Blade curvature", &s.apertureCurvature, 0.0f, 1.0f);

    ImGui::TextDisabled("Diffraction starburst");
    ch |= ImGui::Checkbox   ("Diffraction",     &s.diffractionEnable);
    ch |= ImGui::SliderFloat("Streak size",     &s.diffractionScale,    0.05f, 1.5f);
    ch |= ImGui::SliderFloat("Streak strength", &s.diffractionStrength, 0.0f, 4.0f);

    ImGui::TextDisabled("Ghosts");
    ch |= ImGui::Checkbox   ("Ghosts",          &s.ghostsEnable);
    ch |= ui::GhostSourceControl(s);
    ch |= ImGui::SliderFloat("Ghost strength",  &s.ghostStrength,   0.0f, 2.0f);
    ch |= ImGui::SliderFloat("Coating tint",    &s.ghostDispersion, 0.0f, 2.0f);
    ch |= ImGui::SliderFloat("Anamorphic streak", &s.anamorphicStreak, 0.0f, 4.0f);
    ch |= ImGui::SliderFloat("Streak length",   &s.streakLength,    0.05f, 2.0f);

    ImGui::TextDisabled("Light sources");
    ch |= ImGui::Checkbox   ("Auto point sources", &s.autoSourcesEnable);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off: flares come only from the explicit point lights. On: also detect unresolved (<=2 px) point sources; extended light never flares.");
    ch |= ImGui::SliderFloat("Source threshold",&s.sourceThreshold, 0.0f, 20.0f);
    ch |= ImGui::SliderInt  ("Auto sources",    &s.maxAutoSources,  0, post::kMaxFlareEmitters);
    // Explicit point lights: add the current brightest cluster, or position by hand.
    ui::Readout("Point lights: %d", s.flareLightCount);
    ImGui::SameLine();
    if (ImGui::SmallButton("Add at center") && s.flareLightCount < post::kMaxFlareLights)
    {
        int i = s.flareLightCount++;
        s.flareLightUV[i]    = Vec2(0.5f, 0.5f);
        s.flareLightColor[i] = Vec3(10.0f);
        ch = true;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear") && s.flareLightCount > 0) { s.flareLightCount = 0; ch = true; }
    for (int i = 0; i < s.flareLightCount; ++i)
    {
        ImGui::PushID(i);
        ch |= ImGui::SliderFloat2("uv",  &s.flareLightUV[i].x, 0.0f, 1.0f);
        ch |= ImGui::ColorEdit3  ("col", &s.flareLightColor[i].x,
                                  ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float);
        ImGui::PopID();
    }

    ImGui::SeparatorText("Film grain");
    ch |= ImGui::Checkbox   ("Grain",          &s.grainEnable);
    ch |= ImGui::SliderFloat("Strength",       &s.grainStrength, 0.0f, 0.3f);
    ch |= ImGui::SliderFloat("Clump",          &s.grainClump,    1.0f, 4.0f);
    ch |= ImGui::SliderFloat("Grain chroma",   &s.grainChroma,   0.0f, 1.0f);

    ImGui::SeparatorText("Camera");
    ch |= ui::CameraRealismControls(s);

    // Effect system: every effect as enable + max + response to the drivers, the
    // one-time events, and the drivers themselves.
    if (ImGui::CollapsingHeader("Effects and drivers", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ch |= ui::PostEffectsControls(s, &post.frameIn);
        ch |= ui::PostEventsControls(s, &post.frameIn);
        ch |= ui::PostDriversControls(post.manualDrivers, post.manualOverride, v.telemetry != nullptr,
                                      &post.frameIn, s.driverMapping);
    }
    // The cos^4 falloff follows this camera's lens.
    const float fovDeg = static_cast<float>(v.fovYRad * 180.0 / PI);
    if (s.vignette > 0.0f && std::fabs(s.vignetteFovYDeg - fovDeg) > 1e-3f)
    {
        s.vignetteFovYDeg = fovDeg;
        ch = true;
    }
    if (ch)
    {
        post.dirty = true;
        (void)cmds.Push(cmd::PostEdited{});   // the live post chain re-grades
    }
    return ch;
}

void DrawPostProcessPanel(const UiView& v, PostState& post, UiCommands& cmds)
{
    ImGui::TextWrapped("Grades the converged frame with the shared PostProcessCore "
        "(same code as the offline PostProcessor / EXR). CPU path: re-grades once "
        "per convergence in the Normal view; while moving, the live GPU tonemap shows.");
    ImGui::Separator();

    bool ch = false;
    ch |= ImGui::Checkbox("Enable CPU post-process", &post.cpuEnabled);
    ImGui::BeginDisabled(!post.cpuEnabled);
    ch |= DrawPostSettingsControls(v, post, cmds);
    ImGui::EndDisabled();
    if (ch) post.dirty = true;
}

void DrawLivePostPanel(const UiView& v, PostState& post, UiCommands& cmds)
{
    ImGui::TextWrapped("Post FX on the GPU every frame, on the preview and in VR. The same settings grade "
        "the finished render (render mode) and the PostProcessor.");
    ImGui::Separator();

    ImGui::Checkbox("Enable post FX", &post.livePostEnabled);
    ImGui::BeginDisabled(!post.livePostEnabled);
    DrawPostSettingsControls(v, post, cmds);
    ImGui::EndDisabled();
}

bool DitherSlider(float& strength)
{
    ImGui::BeginDisabled(EnvDither().has_value());
    const bool changed = ImGui::SliderFloat("Dither", &strength, 0.0f, post::kDitherStrengthMax,
                                            strength > 0.0f ? "%.2f LSB" : "off");
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", EnvDither() ? "Set by BHR_DITHER for this run."
                                            : "Noise of this many 8-bit steps added before the picture is rounded for the screen\n"
                                              "(and the VR eyes), so dark gradients do not band. 1 is the standard amount; 0 is off.\n"
                                              "Saved EXR files and screenshots are never dithered.");
    return changed;
}

} // namespace bhr
