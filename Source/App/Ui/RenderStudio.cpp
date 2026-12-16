// Render mode (R): set up, trace and grade a full-quality render.

#include "App/AppUtil.h"
#include "App/Application.h"
#include "App/Ui/Panels.h"
#include "VR/VRSystem.h"
#include "App/Ui/UiHelpers.h"
#include "UI/UiKit.h"

#include <imgui.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>

namespace bhr {

// ============================================================================
// Render mode (R): set up, trace and grade a full-quality render.
// While it is open the camera and every scene control are locked (RenderLocked),
// so nothing can change the picture between the render and its grade.
// ============================================================================
void Application::EnterRenderStudio()
{
    if (m_shell.ui == UiState::Render || JobActive() || m_vr->IsActive())
        return;
    m_player.playing = false;
    m_player.recording = false;
    m_shellUi.studioStep = StudioStep::Setup;
    m_shellUi.studioStatus.clear();
    SetUiState(UiState::Render);
}

void Application::StartStudioRender()
{
    BeginJobRenderSize();               // offscreen at the chosen size (no-op for "window size")
    m_post.cpuEnabled = false;
    m_post.dirty = true;
    m_mode.renderMode = RenderMode::Full;
    m_tile.Restart();
    m_shellUi.studioStatus.clear();
    m_shellUi.studioStep = StudioStep::Rendering;
}

void Application::StopStudioRender()
{
    m_mode.renderMode = RenderMode::Progressive;
    m_post.cpuEnabled = false;
    EndJobRenderSize();
    m_live.sparse.Invalidate();
    m_shellUi.studioStep = StudioStep::Setup;
}

void Application::ExitRenderStudio()
{
    if (m_shell.ui != UiState::Render)
        return;
    StopStudioRender();
    SetUiState(UiState::Fly);
}

void Application::DrawRenderStudio()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ui::Scale();
    const float w = std::min(440.0f * sc, vp->Size.x * 0.9f);
    ui::BeginDocked("##renderstudio", ImVec2(vp->Pos.x + vp->Size.x - w, vp->Pos.y), ImVec2(w, vp->Size.y));

    if (m_shellUi.studioStep == StudioStep::Rendering && m_mode.renderMode == RenderMode::Full && m_tile.IsComplete()
        && m_mode.lastEffectiveMode == RenderMode::Full && glfwGetTime() - m_hud.traceStart > 0.2)
        m_shellUi.studioStep = StudioStep::Post;

    ui::Caption("Render mode");
    const char* exitLabel = "Exit (Esc)";
    const float bw = ImGui::CalcTextSize(exitLabel).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SameLine(ImGui::GetWindowWidth() - bw - ImGui::GetStyle().WindowPadding.x);
    if (ImGui::SmallButton(exitLabel))
    {
        ImGui::End();
        ExitRenderStudio();
        return;
    }
    // Steps.
    {
        const char* names[3] = {"1  Set up", "2  Render", "3  Post-process"};
        for (int i = 0; i < 3; ++i)
        {
            if (i > 0) ImGui::SameLine(0.0f, 18.0f * sc);
            const bool cur = static_cast<int>(m_shellUi.studioStep) == i;
            ImGui::PushFont(ui::GetFonts().bold, 0.0f);
            ImGui::TextColored(cur ? ui::Accent() : ui::Dim(), "%s", names[i]);
            ImGui::PopFont();
        }
        ImGui::Separator();
        ImGui::Spacing();
    }
    ImGui::TextDisabled("Camera and scene controls are locked until you exit.");
    ImGui::Spacing();

    switch (m_shellUi.studioStep)
    {
        case StudioStep::Setup:
        {
            DrawJobSizeControl(m_jobs);
            QualityCombo("Quality", m_mode.fullQuality, "Draft (fp64, 1 ray per pixel)", "Final (fp64, supersampled)");

            // Settings that decide how carefully the picture is traced, not what it shows:
            // they do not call for another look at the preview before rendering.
            ImGui::SeparatorText("Sampling and accuracy");
            {
                BlackHoleParams& p = TracedBody();
                ImGui::BeginDisabled(m_mode.fullQuality == FullQuality::Draft);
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
            bool analytic = m_tile.GetAnalyticMode();
            if (ImGui::Checkbox("Analytic shadow (closed-form Kerr)", &analytic))
                m_tile.SetAnalyticMode(analytic);

            ImGui::SeparatorText("Pacing");
            BudgetSlider("Chunk budget", m_jobs.liveBudgetMs, kLiveBudgetMs);
            ImGui::SetItemTooltip("GPU time per frame while tracing. Smaller keeps the window responsive, larger finishes sooner.");
            ImGui::Spacing();
            if (ui::AccentButton("Start render", ImVec2(170.0f * sc, 34.0f * sc)))
                StartStudioRender();
            break;
        }
        case StudioStep::Rendering:
        {
            const double p = m_tile.GetProgress();
            const double elapsed = glfwGetTime() - m_hud.traceStart;
            const auto ext = m_renderer.GetRenderExtent();
            ui::Readout("%u x %u, %s", ext.width, ext.height, m_mode.fullQuality == FullQuality::Draft ? "draft" : "final");
            char overlay[48];
            std::snprintf(overlay, sizeof(overlay), "%.1f %%", p * 100.0);
            ImGui::ProgressBar(static_cast<float>(p), ImVec2(-FLT_MIN, 0.0f), overlay);
            if (p > 0.02 && elapsed > 1.0)
            {
                const double eta = elapsed * (1.0 - p) / p;
                ui::Readout("Elapsed %s   about %s left", FormatMinSec(elapsed).c_str(), FormatMinSec(eta).c_str());
            }
            else
                ui::Readout("Elapsed %s", FormatMinSec(elapsed).c_str());
            ImGui::Spacing();
            if (ui::DangerButton("Cancel", ImVec2(120.0f * sc, 0)))
                StopStudioRender();
            break;
        }
        case StudioStep::Post:
        {
            const auto ext = m_renderer.GetRenderExtent();
            ui::Readout("%u x %u, %s, traced in %.1f s", ext.width, ext.height,
                        m_mode.fullQuality == FullQuality::Draft ? "draft" : "final", m_tile.GetTraceSeconds());

            ImGui::SeparatorText("View");
            const char* debugs[] = {"Color", "Hit mask", "Step count", "Closest approach", "SSAA samples", "Escape direction"};
            int dbgIdx = static_cast<int>(m_tile.GetDebugView());
            if (ImGui::Combo("Layer", &dbgIdx, debugs, IM_ARRAYSIZE(debugs)))
                m_tile.SetDebugView(static_cast<TileRenderer::DebugView>(dbgIdx));
            float ev = m_tile.GetExposureEV();
            if (ImGui::SliderFloat("Exposure EV", &ev, -4.0f, 4.0f))
                m_tile.SetExposureEV(ev);
            ImGui::SetItemTooltip("%s", "Also the exposure of the live preview and the VR eyes when post FX are off\n"
                                        "(same Reinhard curve, without the bloom).");
            DitherSlider();
            float bloom = m_tile.GetBloomIntensity();
            if (ImGui::SliderFloat("Bloom", &bloom, 0.0f, 4.0f))
                m_tile.SetBloomIntensity(bloom);

            ImGui::SeparatorText("Save");
            ImGui::InputTextWithHint("File", "renders/<date_time>.exr", m_startup.stillOut, sizeof(m_startup.stillOut));
            if (ui::AccentButton("Save EXR", ImVec2(130.0f * sc, 0)))
            {
                const std::string path = ResolveOutPath(TrimPath(m_startup.stillOut), "renders", ".exr");
                EnsureParentDir(path);
                m_shellUi.studioStatus = WriteCaptureExr(path, BuildScreenshotMetadata()) ? "Saved " + path : "Could not write " + path;
            }
            ImGui::SetItemTooltip("Linear beauty plus the data layers; the grade below is added as a 'post' layer when it is on.\n"
                                  "The raw render is never altered.");
            ImGui::SameLine();
            if (ImGui::Button("New render"))
                StopStudioRender();
            if (!m_shellUi.studioStatus.empty())
                ImGui::TextWrapped("%s", m_shellUi.studioStatus.c_str());

            ImGui::SeparatorText("Post-process");
            ImGui::BeginChild("##grade", ImVec2(0, 0));
            DrawPostProcessPanel();
            ImGui::EndChild();
            break;
        }
    }
    ImGui::End();
}

} // namespace bhr
