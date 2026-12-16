// Controls shared by the render-job page, the render mode and the options: GPU share,
// chunk budgets, quality and the job render size.

#include "App/Application.h"

#include <imgui.h>

#include <algorithm>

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

} // namespace bhr
