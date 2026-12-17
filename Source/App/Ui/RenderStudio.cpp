// Render mode (R): set up, trace and grade a full-quality render.

#include "App/AppUtil.h"
#include "App/State/ExportSettings.h"
#include "App/State/JobRunner.h"
#include "App/State/PreviewSettings.h"
#include "App/State/SettingRanges.h"
#include "App/Ui/Panels.h"
#include "App/Ui/UiCommands.h"
#include "App/Ui/UiHelpers.h"
#include "App/Ui/UiState.h"
#include "App/Ui/UiView.h"
#include "BlackHole/BlackHoleParams.h"
#include "UI/UiKit.h"
#include "Utils/Format.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace bhr {

// ============================================================================
// Render mode (R): set up, trace and grade a full-quality render.
// While it is open the camera and every scene control are locked (RenderLocked),
// so nothing can change the picture between the render and its grade.
// ============================================================================
void DrawRenderStudio(const UiView& v, ShellUiState& shellUi, const ModeState& modeIn, FullQuality& fullQuality, JobRunner& jobs,
                      BlackHoleParams& p, StartupUI& startup, const HudState& hud, PostState& post, PreviewSettings& preview,
                      UiCommands& cmds)
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ui::Scale();
    const float w = std::min(440.0f * sc, vp->Size.x * 0.9f);
    ui::BeginDocked("##renderstudio", ImVec2(vp->Pos.x + vp->Size.x - w, vp->Pos.y), ImVec2(w, vp->Size.y));

    if (shellUi.studioStep == StudioStep::Rendering && modeIn.renderMode == RenderMode::Full && v.traceComplete
        && modeIn.lastEffectiveMode == RenderMode::Full && v.now - hud.traceStart > 0.2)
        shellUi.studioStep = StudioStep::Post;

    ui::Caption("Render mode");
    const char* exitLabel = "Exit (Esc)";
    const float bw = ImGui::CalcTextSize(exitLabel).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SameLine(ImGui::GetWindowWidth() - bw - ImGui::GetStyle().WindowPadding.x);
    if (ImGui::SmallButton(exitLabel))
    {
        ImGui::End();
        (void)cmds.Push(cmd::ExitRenderStudio{});
        return;
    }
    // Steps.
    {
        const char* names[3] = {"1  Set up", "2  Render", "3  Post-process"};
        for (int i = 0; i < 3; ++i)
        {
            if (i > 0) ImGui::SameLine(0.0f, 18.0f * sc);
            const bool cur = static_cast<int>(shellUi.studioStep) == i;
            ImGui::PushFont(ui::GetFonts().bold, 0.0f);
            ImGui::TextColored(cur ? ui::Accent() : ui::Dim(), "%s", names[i]);
            ImGui::PopFont();
        }
        ImGui::Separator();
        ImGui::Spacing();
    }
    ImGui::TextDisabled("Camera and scene controls are locked until you exit.");
    ImGui::Spacing();

    switch (shellUi.studioStep)
    {
        case StudioStep::Setup:
        {
            DrawJobSizeControl(jobs);
            QualityCombo("Quality", fullQuality, "Draft (fp64, 1 ray per pixel)", "Final (fp64, supersampled)");

            // Settings that decide how carefully the picture is traced, not what it shows:
            // they do not call for another look at the preview before rendering.
            ImGui::SeparatorText("Sampling and accuracy");
            {
                ImGui::BeginDisabled(fullQuality == FullQuality::Draft);
                int ssaa = p.ssaaSamples;
                if (ImGui::SliderInt("Sub-pixel samples", &ssaa, 1, 16))
                    p.ssaaSamples = ssaa;
                ImGui::SetItemTooltip("Most geodesics traced per pixel on detected edges (flat regions use 4).\n"
                                      "16 is the shader's limit. Draft quality always uses 1.");
                ImGui::EndDisabled();
                float step = static_cast<float>(p.stepSize);
                if (ImGui::SliderFloat("Step size", &step, 0.05f, 1.0f, "%.2f"))
                    p.stepSize = step;
                ImGui::SetItemTooltip("Base integration step. Smaller is more accurate and slower.");
                int steps = p.maxSteps;
                if (ImGui::SliderInt("Max steps", &steps, 256, 16384))
                    p.maxSteps = steps;
                ImGui::SetItemTooltip("Step limit per ray. Rays that wind many times around the hole need more;\n"
                                      "a ray that runs out is shaded black.");
                float inf = static_cast<float>(p.influenceMul);
                if (ImGui::SliderFloat("Influence radius (x M)", &inf, 10.0f, 200.0f, "%.0f"))
                    p.influenceMul = inf;
                ImGui::SetItemTooltip("Rays are integrated out to this radius, then continue straight.");
            }
            bool analytic = v.tileAnalytic;
            if (ImGui::Checkbox("Analytic shadow (closed-form Kerr)", &analytic))
                (void)cmds.Push(cmd::SetAnalyticShadow{analytic});

            ImGui::SeparatorText("Pacing");
            BudgetSlider("Chunk budget", jobs.liveBudgetMs, kLiveBudgetMs);
            ImGui::SetItemTooltip("GPU time per frame while tracing. Smaller keeps the window responsive, larger finishes sooner.");
            ImGui::Spacing();
            if (ui::AccentButton("Start render", ImVec2(170.0f * sc, 34.0f * sc)))
                (void)cmds.Push(cmd::StartStudioRender{});
            break;
        }
        case StudioStep::Rendering:
        {
            const double pr = v.traceProgress;
            const double elapsed = v.now - hud.traceStart;
            ui::Readout("%u x %u, %s", v.renderW, v.renderH, fullQuality == FullQuality::Draft ? "draft" : "final");
            char overlay[48];
            FormatTo(overlay, "{:.1f} %", pr * 100.0);
            ImGui::ProgressBar(static_cast<float>(pr), ImVec2(-FLT_MIN, 0.0f), overlay);
            if (pr > 0.02 && elapsed > 1.0)
            {
                const double eta = elapsed * (1.0 - pr) / pr;
                ui::Readout("Elapsed %s   about %s left", FormatMinSec(elapsed).c_str(), FormatMinSec(eta).c_str());
            }
            else
                ui::Readout("Elapsed %s", FormatMinSec(elapsed).c_str());
            ImGui::Spacing();
            if (ui::DangerButton("Cancel", ImVec2(120.0f * sc, 0)))
                (void)cmds.Push(cmd::StopStudioRender{});
            break;
        }
        case StudioStep::Post:
        {
            ui::Readout("%u x %u, %s, traced in %.1f s", v.renderW, v.renderH,
                        fullQuality == FullQuality::Draft ? "draft" : "final", v.traceSeconds);

            ImGui::SeparatorText("View");
            const char* debugs[] = {"Color", "Hit mask", "Step count", "Closest approach", "SSAA samples", "Escape direction"};
            int dbgIdx = v.tileDebugView;
            if (ImGui::Combo("Layer", &dbgIdx, debugs, IM_ARRAYSIZE(debugs)))
                (void)cmds.Push(cmd::SetTileDebugView{dbgIdx});
            float ev = v.tileExposureEV;
            if (ImGui::SliderFloat("Exposure EV", &ev, -4.0f, 4.0f))
                (void)cmds.Push(cmd::SetTileExposure{ev});
            ImGui::SetItemTooltip("%s", "Also the exposure of the live preview and the VR eyes when post FX are off\n"
                                        "(same Reinhard curve, without the bloom).");
            DitherSlider(preview.ditherStrength);
            float bloom = v.tileBloom;
            if (ImGui::SliderFloat("Bloom", &bloom, 0.0f, 4.0f))
                (void)cmds.Push(cmd::SetTileBloom{bloom});

            ImGui::SeparatorText("Save");
            ImGui::InputTextWithHint("File", "renders/<date_time>.exr", startup.stillOut, sizeof(startup.stillOut));
            if (ui::AccentButton("Save EXR", ImVec2(130.0f * sc, 0)))
            {
                const std::string path = ResolveOutPath(TrimPath(startup.stillOut), "renders", ".exr");
                EnsureParentDir(path);
                (void)cmds.Push(cmd::SaveStudioExr{path});   // reports to studioStatus
            }
            ImGui::SetItemTooltip("Scene-linear beauty plus the data layers and the metadata. Never the grade:\n"
                                  "that goes to the picture. The raw render is never altered.");
            ImGui::SameLine();
            if (ImGui::Button("Save picture"))
            {
                const std::string exr = ResolveOutPath(TrimPath(startup.stillOut), "renders", ".exr");
                const std::string path = image::PicturePathBeside(exr, Sanitized(preview.picture).format);
                EnsureParentDir(path);
                (void)cmds.Push(cmd::SaveStudioPicture{path});   // reports to studioStatus
            }
            ImGui::SetItemTooltip("The picture as shown (the grade below when it is on) as a display file next to the EXR,\n"
                                  "in the format and colour space chosen here.");
            ImGui::SameLine();
            if (ImGui::Button("New render"))
                (void)cmds.Push(cmd::StopStudioRender{});
            (void)DrawPictureExportControls(preview.picture, false);
            if (!shellUi.studioStatus.empty())
                ImGui::TextWrapped("%s", shellUi.studioStatus.c_str());

            ImGui::SeparatorText("Post-process");
            ImGui::BeginChild("##grade", ImVec2(0, 0));
            DrawPostProcessPanel(v, post, cmds);
            ImGui::EndChild();
            break;
        }
    }
    ImGui::End();
}

} // namespace bhr
