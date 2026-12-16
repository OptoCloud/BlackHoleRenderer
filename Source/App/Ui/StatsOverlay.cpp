// Frame counter and graphs (F3): frame time, GPU trace time and the per-pass timings.

#include "App/Ui/Panels.h"
#include "App/Ui/UiState.h"
#include "App/Ui/UiView.h"
#include "UI/UiKit.h"
#include "Utils/Format.h"

#include <imgui.h>
#include <implot.h>

#include <algorithm>
#include <cstdio>

namespace bhr {

void DrawStatsOverlay(const UiView& v, const HudState& hud)
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ui::Scale();
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + 14.0f * sc, vp->Pos.y + 40.0f * sc));
    ImGui::SetNextWindowBgAlpha(0.72f);
    ImGui::Begin("##stats", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove
                                     | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing
                                     | ImGuiWindowFlags_NoNav);
    const float ms = hud.frameMs.Last();
    ui::Caption("Frame");
    ui::Readout("%6.1f fps   %6.2f ms   peak %6.1f ms", ms > 0.0f ? 1000.0f / ms : 0.0f, ms, hud.frameMs.Max());
    ui::Readout("Output %s", OutputStatusLine(v.outputMode, v.paperWhiteNits).c_str());

    const ImVec2 plotSize(300.0f * sc, 70.0f * sc);
    const ImPlotFlags pf = ImPlotFlags_NoTitle | ImPlotFlags_NoLegend | ImPlotFlags_NoMouseText | ImPlotFlags_NoInputs
                         | ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect | ImPlotFlags_NoFrame;
    const ImPlotAxisFlags ax = ImPlotAxisFlags_NoTickLabels | ImPlotAxisFlags_NoTickMarks | ImPlotAxisFlags_NoGridLines
                             | ImPlotAxisFlags_NoLabel;
    ImPlot::PushStyleVar(ImPlotStyleVar_PlotPadding, ImVec2(0, 0));
    ImPlot::PushStyleColor(ImPlotCol_PlotBg, ImVec4(1, 1, 1, 0.03f));
    if (ImPlot::BeginPlot("##frame", plotSize, pf))
    {
        ImPlot::SetupAxes(nullptr, nullptr, ax, ax);
        ImPlot::SetupAxisLimits(ImAxis_X1, 0, hud.frameMs.Size() - 1, ImPlotCond_Always);
        ImPlot::SetupAxisLimits(ImAxis_Y1, 0, std::max(33.4f, hud.frameMs.Max() * 1.15f), ImPlotCond_Always);
        ImPlotSpec fill;
        fill.FillColor = ui::Accent();
        fill.FillAlpha = 0.22f;
        ImPlot::PlotShaded("frame", hud.frameMs.Data(), hud.frameMs.Size(), 0.0, 1.0, 0.0, fill);
        ImPlotSpec line;
        line.LineColor = ui::Accent();
        line.LineWeight = 1.5f * sc;
        ImPlot::PlotLine("frame", hud.frameMs.Data(), hud.frameMs.Size(), 1.0, 0.0, line);
        ImPlot::EndPlot();
    }
    ui::Caption("GPU trace per frame");
    ui::Readout("%6.1f ms   %u units", hud.traceMs.Last(), v.traceUnits);
    if (ImPlot::BeginPlot("##trace", plotSize, pf))
    {
        ImPlot::SetupAxes(nullptr, nullptr, ax, ax);
        ImPlot::SetupAxisLimits(ImAxis_X1, 0, hud.traceMs.Size() - 1, ImPlotCond_Always);
        ImPlot::SetupAxisLimits(ImAxis_Y1, 0, std::max(16.0f, hud.traceMs.Max() * 1.15f), ImPlotCond_Always);
        ImPlotSpec fill;
        fill.FillColor = ui::Warn();
        fill.FillAlpha = 0.22f;
        ImPlot::PlotShaded("trace", hud.traceMs.Data(), hud.traceMs.Size(), 0.0, 1.0, 0.0, fill);
        ImPlotSpec line;
        line.LineColor = ui::Warn();
        line.LineWeight = 1.5f * sc;
        ImPlot::PlotLine("trace", hud.traceMs.Data(), hud.traceMs.Size(), 1.0, 0.0, line);
        ImPlot::EndPlot();
    }
    ImPlot::PopStyleColor();
    ImPlot::PopStyleVar();

    if (v.effective == RenderMode::Full)
    {
        char overlay[48];
        FormatTo(overlay, "full render {:.1f} %", v.traceProgress * 100.0);
        ImGui::ProgressBar(static_cast<float>(v.traceProgress), ImVec2(plotSize.x, 0.0f), overlay);
    }
    ui::Caption("GPU passes");
    if (v.passMs)
        for (const auto& [name, passMs] : *v.passMs)
            ui::Readout("%-20s %6.2f ms", name.c_str(), passMs);
    ImGui::End();
}

} // namespace bhr
