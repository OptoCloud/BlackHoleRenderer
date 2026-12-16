// Controls shared by the render-job page, the render mode and the options: GPU share,
// chunk budgets, quality and the job render size; the running job's overlay.

#include "App/Application.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace bhr {

bool Application::GpuShareSlider(const char* label)
{
    float pct = static_cast<float>(m_jobs.dutyCycle * 100.0);
    if (!ImGui::SliderFloat(label, &pct, static_cast<float>(kGpuShare.lo * 100.0),
                            static_cast<float>(kGpuShare.hi * 100.0), "%.0f %%"))
        return false;
    m_jobs.dutyCycle = pct / 100.0;
    return true;
}

bool Application::BudgetSlider(const char* label, double& ms, Range r)
{
    float v = static_cast<float>(ms);
    if (!ImGui::SliderFloat(label, &v, static_cast<float>(r.lo), static_cast<float>(r.hi), "%.0f ms",
                            ImGuiSliderFlags_Logarithmic))
        return false;
    ms = v;
    return true;
}

bool Application::QualityCombo(const char* label, FullQuality& q, const char* draftName, const char* finalName)
{
    const char* names[] = {draftName, finalName};
    int i = static_cast<int>(q);
    if (!ImGui::Combo(label, &i, names, IM_ARRAYSIZE(names)))
        return false;
    q = static_cast<FullQuality>(i);
    return true;
}

// Render size of a job: the window size, or an offscreen size of its own.
void Application::DrawJobSizeControl()
{
    struct Size { const char* label; int w, h; };
    static const Size sizes[] = {
        {"Window size", 0, 0}, {"1920 x 1080", 1920, 1080}, {"2560 x 1440", 2560, 1440},
        {"3840 x 2160 (4K)", 3840, 2160}, {"5120 x 2880 (5K)", 5120, 2880}, {"7680 x 4320 (8K)", 7680, 4320},
    };
    int cur = IM_ARRAYSIZE(sizes);          // custom
    for (int i = 0; i < IM_ARRAYSIZE(sizes); ++i)
        if (sizes[i].w == m_jobs.renderW && sizes[i].h == m_jobs.renderH) cur = i;
    const char* preview = cur < IM_ARRAYSIZE(sizes) ? sizes[cur].label : "Custom";
    if (ImGui::BeginCombo("Render size", preview))
    {
        for (int i = 0; i < IM_ARRAYSIZE(sizes); ++i)
            if (ImGui::Selectable(sizes[i].label, i == cur))
            {
                m_jobs.renderW = sizes[i].w;
                m_jobs.renderH = sizes[i].h;
            }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Jobs can render offscreen at a size larger than the window or the monitor.\n"
                          "The window shows a scaled preview while the job runs. Same as --size for headless jobs.");
    if (m_jobs.renderW != 0)
    {
        int wh[2] = {m_jobs.renderW, m_jobs.renderH};
        if (ImGui::InputInt2("Width x height", wh))
        {
            m_jobs.renderW = std::clamp(wh[0], 16, 16384);
            m_jobs.renderH = std::clamp(wh[1], 16, 16384);
        }
    }
}

namespace {
std::string FormatDuration(double s)
{
    if (!(s >= 0.0) || s > 1e7) return "--";
    char buf[32];
    const int t = static_cast<int>(s + 0.5);
    if (t >= 3600) std::snprintf(buf, sizeof(buf), "%dh %02dm %02ds", t / 3600, (t / 60) % 60, t % 60);
    else if (t >= 60) std::snprintf(buf, sizeof(buf), "%dm %02ds", t / 60, t % 60);
    else std::snprintf(buf, sizeof(buf), "%.1fs", s);
    return buf;
}
} // namespace

void Application::DrawJobOverlay()
{
    if (!JobActive())
    {
        if (m_jobs.headless.kind != HeadlessRequest::Kind::None)
        {
            ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f),
                                    ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::Begin("##headless", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration);
            ImGui::TextUnformatted(m_jobs.status.empty() ? "Starting..." : m_jobs.status.c_str());
            ImGui::End();
        }
        return;
    }

    const double frac    = m_tile.GetProgress();
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_jobs.job.start).count();
    const double total   = static_cast<double>(m_tile.GetTotalPixels());
    const double left    = (total - static_cast<double>(m_tile.GetTracedPixels()));
    double frameEta = (m_jobs.job.rateEma > 0.0) ? left / m_jobs.job.rateEma : -1.0;

    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.85f);
    ImGui::Begin("Rendering##job", nullptr,
                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);

    char overlay[64];
    if (m_jobs.job.kind == RenderJob::Kind::Sequence)
    {
        const int done   = m_jobs.job.framesWritten;
        const int remain = std::max(0, m_jobs.job.frameCount - m_jobs.job.frame);
        const double perFrame = done > 0 ? m_jobs.job.frameSecondsSum / done
                              : (m_jobs.job.rateEma > 0.0 ? total / m_jobs.job.rateEma : -1.0);
        const double eta = (frameEta >= 0.0 && perFrame >= 0.0)
                         ? frameEta + perFrame * std::max(0, remain - 1) : -1.0;
        ui::Readout("Sequence %s: frame %d / %d  (%d written, %d skipped)", m_jobs.job.name.c_str(),
                    std::min(m_jobs.job.frame + 1, m_jobs.job.frameCount), m_jobs.job.frameCount, done, m_jobs.job.framesSkipped);
        const double seqFrac = m_jobs.job.frameCount > 0
            ? (static_cast<double>(m_jobs.job.frame) + frac) / static_cast<double>(m_jobs.job.frameCount) : 0.0;
        std::snprintf(overlay, sizeof(overlay), "%.1f %%", seqFrac * 100.0);
        ImGui::ProgressBar(static_cast<float>(seqFrac), ImVec2(420.0f, 0.0f), overlay);
        std::snprintf(overlay, sizeof(overlay), "frame %.1f %%", frac * 100.0);
        ImGui::ProgressBar(static_cast<float>(frac), ImVec2(420.0f, 0.0f), overlay);
        ui::Readout("Elapsed %s   ETA %s", FormatDuration(elapsed).c_str(), FormatDuration(eta).c_str());
    }
    else
    {
        ui::Readout("%s", m_jobs.job.path.c_str());
        std::snprintf(overlay, sizeof(overlay), "%.1f %%", frac * 100.0);
        ImGui::ProgressBar(static_cast<float>(frac), ImVec2(420.0f, 0.0f), overlay);
        ui::Readout("Elapsed %s   ETA %s", FormatDuration(elapsed).c_str(), FormatDuration(frameEta).c_str());
    }
    ui::Readout("%s quality, %.2f Mpx/s, %u units/submit, GPU %.0f ms/submit, share %.0f %%",
                EffectiveQuality(m_mode, JobActive()) == FullQuality::Draft ? "Draft" : "Final", m_jobs.job.rateEma * 1e-6,
                m_tile.GetUnitsLastFrame(), m_tile.GetTraceMsPerFrame(), m_jobs.dutyCycle * 100.0);
    if (!m_jobs.job.headless)
        GpuShareSlider("GPU share##job");
    if (ImGui::Button("Cancel"))
        FinishJob(false, "Cancelled");
    ImGui::End();
}

} // namespace bhr
