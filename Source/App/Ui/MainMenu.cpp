// Main menu: nothing is traced while it shows. New, load, options, render job and VR
// pages, and starting the chosen scenario.

#include "App/AppUtil.h"
#include "App/Application.h"
#include "App/Presets.h"
#include "App/Ui/Panels.h"
#include "App/Timeline.h"
#include "App/Ui/UiHelpers.h"
#include "UI/UiKit.h"

#include <imgui.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace bhr {

namespace {

struct DisplayChoice { const char* label; int w, h; };   // w = 0 keep, w < 0 borderless full screen
const DisplayChoice kDisplays[] = {
    {"Keep current window", 0, 0},
    {"1280 x 720", 1280, 720},
    {"1600 x 900", 1600, 900},
    {"1920 x 1080", 1920, 1080},
    {"2560 x 1440", 2560, 1440},
    {"3840 x 2160", 3840, 2160},
    {"Borderless full screen", -1, -1},
};

} // namespace

// ============================================================================
// Main menu. Nothing is traced while it shows (MainLoop skips the render): the
// background is a still image rendered ahead of time, the title is drawn over it.
// ============================================================================
void Application::DrawMainMenu()
{
    const auto [o, d, sc, fonts, h] = BeginHud();
    ImDrawList* bg = h.dl;

    // ---- Background: the still, scaled to cover the window --------------------
    bg->AddRectFilled(o, ImVec2(o.x + d.x, o.y + d.y), IM_COL32(0, 0, 0, 255));
    if (m_menuBg.id != 0)
    {
        const float imgAspect = static_cast<float>(m_menuBg.width) / static_cast<float>(m_menuBg.height);
        const float winAspect = d.x / std::max(d.y, 1.0f);
        ImVec2 uv0(0, 0), uv1(1, 1);
        if (winAspect > imgAspect) { const float k = imgAspect / winAspect; uv0.y = 0.5f - 0.5f * k; uv1.y = 0.5f + 0.5f * k; }
        else                       { const float k = winAspect / imgAspect; uv0.x = 0.5f - 0.5f * k; uv1.x = 0.5f + 0.5f * k; }
        bg->AddImage(m_menuBg.id, o, ImVec2(o.x + d.x, o.y + d.y), uv0, uv1);
    }
    // Darken the left side so the menu reads, and the bottom edge for the footer.
    bg->AddRectFilledMultiColor(o, ImVec2(o.x + d.x * 0.62f, o.y + d.y),
                                IM_COL32(0, 0, 0, 215), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 215));
    bg->AddRectFilledMultiColor(ImVec2(o.x, o.y + d.y * 0.78f), ImVec2(o.x + d.x, o.y + d.y),
                                IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 170), IM_COL32(0, 0, 0, 170));

    // ---- Title ---------------------------------------------------------------
    const float margin = std::max(36.0f * sc, d.x * 0.055f);
    const float titleSize = std::clamp(d.y * 0.105f, 44.0f * sc, 150.0f * sc);
    const ImVec2 titlePos(o.x + margin, o.y + d.y * 0.115f);
    const float titleW = SpacedText(bg, fonts.title, titleSize, titlePos, IM_COL32(255, 255, 255, 255), "BLACK HOLE", titleSize * 0.16f);
    const float subSize = titleSize * 0.19f;
    const float lineY = titlePos.y + titleSize * 1.10f;
    bg->AddRectFilled(ImVec2(titlePos.x + 2.0f * sc, lineY), ImVec2(titlePos.x + titleW, lineY + std::max(1.0f, sc)),
                      ui::DisplayU32(0.47f, 0.76f, 1.0f, 0.85f));
    SpacedText(bg, fonts.title, subSize, ImVec2(titlePos.x + 2.0f * sc, lineY + subSize * 0.75f),
               ui::DisplayU32(0.72f, 0.76f, 0.82f, 1.0f), "KERR SPACETIME RENDERER", subSize * 0.42f);

    // ---- Menu column ---------------------------------------------------------
    const float menuY = lineY + subSize * 3.4f;
    const float menuW = 300.0f * sc;
    ImGui::SetNextWindowPos(ImVec2(o.x + margin - 10.0f * sc, menuY));
    ImGui::SetNextWindowSize(ImVec2(menuW, d.y - (menuY - o.y) - 40.0f * sc));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 2.0f * sc));
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::Begin("##mainmenu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground
                                        | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    bool startNow = false;
    auto item = [&](const char* label, MenuPage page, bool action = false) -> bool {
        const bool sel = !action && m_shellUi.menuPage == page;
        ImGui::PushFont(fonts.title, 23.0f);
        if (sel) ImGui::PushStyleColor(ImGuiCol_Text, ui::Accent());
        ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(1, 1, 1, 0.035f));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(1, 1, 1, 0.07f));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::Selectable(label, sel, 0, ImVec2(menuW - 24.0f * sc, 40.0f * sc));
        ImGui::PopStyleColor(sel ? 3 : 2);
        ImGui::PopFont();
        if (sel)
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p.x - 8.0f * sc, p.y + 8.0f * sc), ImVec2(p.x - 5.0f * sc, p.y + 32.0f * sc),
                                                      ImGui::GetColorU32(ui::Accent()));
        if (clicked && !action) m_shellUi.menuPage = page;
        return clicked;
    };
    ImGui::Indent(10.0f * sc);
    if (m_startup.hasLastSession && item("   CONTINUE", MenuPage::Home, true))
    {
        m_startup.kind = 1;
        startNow = true;
    }
    item("   NEW", MenuPage::New);
    item("   LOAD", MenuPage::Load);
    item("   OPTIONS", MenuPage::Options);
    item("   CONTROLS", MenuPage::Controls);
    item("   RENDER JOB", MenuPage::RenderJob);
    item("   VIRTUAL REALITY", MenuPage::VR);
    if (item("   QUIT", MenuPage::Home, true))
        glfwSetWindowShouldClose(m_window.GetHandle(), GLFW_TRUE);
    ImGui::End();
    ImGui::PopStyleVar(2);

    // ---- Page ----------------------------------------------------------------
    if (m_shellUi.menuPage != MenuPage::Home)
    {
        const float pageX = o.x + margin + menuW + 14.0f * sc;
        const float pageW = std::min(560.0f * sc, o.x + d.x - pageX - 24.0f * sc);
        ImGui::SetNextWindowPos(ImVec2(pageX, menuY));
        ImGui::SetNextWindowSizeConstraints(ImVec2(pageW, 0.0f), ImVec2(pageW, d.y - (menuY - o.y) - 56.0f * sc));
        ImGui::SetNextWindowBgAlpha(0.93f);
        ImGui::Begin("##menupage", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize
                                            | ImGuiWindowFlags_NoSavedSettings);
        switch (m_shellUi.menuPage)
        {
            case MenuPage::New:
            {
                ui::Caption("New session");
                ImGui::Spacing();
                for (int i = 0; i < PresetCount(); ++i)
                    if (ui::ListRow(PresetName(i), PresetNote(i), m_startup.kind == 0 && m_startup.preset == i))
                    {
                        m_startup.kind = 0;
                        m_startup.preset = i;
                    }
                ImGui::Spacing();
                if (ui::AccentButton("Start", ImVec2(150.0f * sc, 34.0f * sc)))
                {
                    m_startup.kind = 0;
                    startNow = true;
                }
                break;
            }
            case MenuPage::Load:
            {
                ui::Caption("Load a scenario");
                ImGui::Spacing();
                if (m_startup.hasLastSession
                    && ui::ListRow("Last session", "Camera and settings from when you last quit", m_startup.kind == 1))
                    m_startup.kind = 1;
                for (size_t i = 0; i < m_startup.recents.size(); ++i)
                {
                    const std::string& path = m_startup.recents[i];
                    const std::string title = FileStem(path) + "##recent" + std::to_string(i);
                    if (ui::ListRow(title.c_str(), path.c_str(), m_startup.kind == 2 && m_startup.file == path))
                    {
                        m_startup.kind = 2;
                        m_startup.file = path;
                        m_startup.loadPath[0] = 0;
                    }
                }
                if (!m_startup.hasLastSession && m_startup.recents.empty())
                    ImGui::TextDisabled("No saved scenarios yet. Save one from the pause menu (Esc) inside the renderer.");
                ImGui::SeparatorText("From a file");
                ImGui::SetNextItemWidth(-90.0f * sc);
                if (ImGui::InputTextWithHint("##loadpath", "path to a scenario .json", m_startup.loadPath, sizeof(m_startup.loadPath))
                    && m_startup.loadPath[0])
                {
                    m_startup.kind = 2;
                    m_startup.file = TrimPath(m_startup.loadPath);
                }
                ImGui::SameLine();
                if (ImGui::Button("Browse...", ImVec2(-FLT_MIN, 0)))
                {
                    const std::string path = OpenJsonDialog(false);
                    if (!path.empty())
                    {
                        CopyTo(m_startup.loadPath, path);
                        m_startup.kind = 2;
                        m_startup.file = path;
                    }
                }
                ImGui::Spacing();
                ImGui::BeginDisabled(m_startup.kind == 0);
                if (ui::AccentButton("Load and start", ImVec2(170.0f * sc, 34.0f * sc)))
                    startNow = true;
                ImGui::EndDisabled();
                break;
            }
            case MenuPage::Options:
            {
                ui::Caption("Options");
                ImGui::Spacing();
                const char* labels[IM_ARRAYSIZE(kDisplays)];
                for (int i = 0; i < IM_ARRAYSIZE(kDisplays); ++i) labels[i] = kDisplays[i].label;
                ImGui::Combo("Window", &m_startup.display, labels, IM_ARRAYSIZE(kDisplays));
                int fbw = 0, fbh = 0;
                glfwGetFramebufferSize(m_window.GetHandle(), &fbw, &fbh);
                ImGui::TextDisabled("The render size is the window size (now %d x %d). Same as --size.", fbw, fbh);

                ImGui::SeparatorText("Render");
                {
                    static const int caps[] = {0, 30, 60, 120, 240};
                    static const char* const capNames[] = {"Off (vsync only)", "30 fps", "60 fps", "120 fps", "240 fps"};
                    int ci = 2;
                    for (int i = 0; i < IM_ARRAYSIZE(caps); ++i)
                        if (caps[i] == m_pacing.fpsCap) ci = i;
                    if (ImGui::Combo("Frame limit", &ci, capNames, IM_ARRAYSIZE(capNames)))
                        m_pacing.fpsCap = caps[ci];
                    ImGui::SetItemTooltip("Caps the live view. Vsync alone lets a fast monitor run the GPU flat out;\n"
                                          "a limit keeps it cooler and quieter. Same as BHR_FPS_CAP.");
                }
                const char* presets[] = {"Ultra-fast", "Fast", "Balanced", "Quality"};
                int pIdx = static_cast<int>(m_live.sparse.GetQuality());
                if (ImGui::Combo("Preview quality", &pIdx, presets, IM_ARRAYSIZE(presets)))
                    m_live.sparse.SetQuality(static_cast<SparseRenderer::QualityPreset>(pIdx));
                ImGui::Checkbox("Generated sky (off: cubemap texture)", &TracedBody().skyProcedural);
                ImGui::SetItemTooltip("Same as BHR_SKY=procedural / texture.");

                ImGui::SeparatorText("GPU budget");
                GpuShareSlider("GPU share for jobs", m_jobs);
                ImGui::SetItemTooltip("Same as --duty.");
                BudgetSlider("Job chunk budget", m_jobs.jobBudgetMs, kJobBudgetMs);
                ImGui::SetItemTooltip("GPU time per submission during a job. Same as --budget.");
                BudgetSlider("Live chunk budget", m_jobs.liveBudgetMs, kLiveBudgetMs);

                ImGui::SeparatorText("Overlays");
                ImGui::Checkbox("Frame counter and graphs (F3)", &m_hud.showStats);
                break;
            }
            case MenuPage::RenderJob:
            {
                ui::Caption("Render job");
                ImGui::Spacing();
                ImGui::TextWrapped("Renders the selected scenario in the background with progress and ETA, and writes "
                                   "linear EXR files (beauty plus data layers). Uses the scenario picked under New or Load.");
                ImGui::TextDisabled("Scenario: %s", m_startup.kind == 1 ? "last session"
                                                  : m_startup.kind == 2 ? m_startup.file.c_str()
                                                  : PresetName(m_startup.preset));
                QualityCombo("Quality", m_mode.fullQuality);
                GpuShareSlider("GPU share", m_jobs);

                DrawJobSizeControl(m_jobs);

                ImGui::SeparatorText("Still image");
                ImGui::InputTextWithHint("Output file", "renders/<date_time>.exr", m_startup.stillOut, sizeof(m_startup.stillOut));
                if (ImGui::Button("Render still", ImVec2(150.0f * sc, 0)) && EnterRender())
                {
                    StartStillJob(ResolveOutPath(TrimPath(m_startup.stillOut), "renders", ".exr"), false);
                }

                ImGui::SeparatorText("Sequence from a timeline");
                ImGui::InputText("Timeline file", m_timelineUi.path.data(), m_timelineUi.path.size());
                ImGui::InputText("Output folder", m_timelineUi.seqDir.data(), m_timelineUi.seqDir.size());
                ImGui::InputText("File prefix", m_timelineUi.seqName.data(), m_timelineUi.seqName.size());
                ImGui::Checkbox("Skip frames that already exist (resume)", &m_timelineUi.seqSkipExisting);
                if (ImGui::Button("Render sequence", ImVec2(150.0f * sc, 0)))
                {
                    // Load the timeline before leaving the menu, so a bad path is reported here.
                    Timeline probe;
                    std::string err;
                    const std::string tl = TrimPath(m_timelineUi.path.data());
                    if (!probe.Load(tl, TracedBody(), err))
                        m_startup.status = "Could not load timeline " + tl + ": " + err;
                    else if (EnterRender())
                    {
                        // EnterRender may load a scenario, which carries its own timeline path:
                        // the one typed here wins, and a failed reload stops the job.
                        CopyTo(m_timelineUi.path, tl);
                        if (m_timeline.Load(tl, TracedBody(), err))
                            StartSequenceJob(m_timelineUi.seqDir.data(), m_timelineUi.seqName.data(), false);
                        else
                            ShowToast("Could not load timeline " + tl + ": " + err, 5.0);
                    }
                }
                break;
            }
            case MenuPage::Controls:
            {
                ui::Caption("Controls");
                ImGui::Spacing();
                DrawKeybindsEditor(m_binds, m_input);
                break;
            }
            case MenuPage::VR:
            {
                ui::Caption("Virtual reality");
                ImGui::Spacing();
                ImGui::TextWrapped("VR has to be chosen before the graphics device starts, so entering or leaving it "
                                   "restarts the renderer. Leave VR from the pause menu (Esc) inside it. "
                                   "The same as launching with --vr.");
                ImGui::Spacing();
                if (ui::AccentButton("Enter VR (SteamVR)", ImVec2(220.0f * sc, 34.0f * sc)))
                {
                    m_relaunch = true;
                    m_relaunchVR = VRRequest::SteamVR;
                    glfwSetWindowShouldClose(m_window.GetHandle(), GLFW_TRUE);
                }
                ImGui::SetItemTooltip("Falls back to the desktop when no headset or SteamVR runtime is found.");
                break;
            }
            default: break;
        }
        if (!m_startup.status.empty())
        {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, ui::Warn());
            ImGui::TextWrapped("%s", m_startup.status.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::End();
    }

    // ---- Footer ----------------------------------------------------------------
    const float footSize = 13.0f * sc;
    bg->AddText(fonts.body, footSize, ImVec2(o.x + margin, o.y + d.y - footSize - 18.0f * sc),
                ui::DisplayU32(0.60f, 0.64f, 0.70f, 0.9f), "Nothing is rendered until you start.");

    if (startNow)
        EnterRender();
}

bool Application::EnterRender()
{
    m_startup.status.clear();
    std::string err;
    switch (m_startup.kind)
    {
        case 1:
            if (!LoadScenario(kLastSession, err))
            {
                m_startup.status = "Could not resume the last session: " + err;
                return false;
            }
            break;
        case 2:
            if (!LoadScenario(m_startup.file, err))
            {
                m_startup.status = "Could not load " + m_startup.file + ": " + err;
                return false;
            }
            AddRecent(m_startup.file);
            break;
        default:
            ApplyPreset(m_startup.preset);
            break;
    }
    ApplyDisplayChoice();
    if (m_flight.on)                       // restored from settings: flight is flown in free-fly
        m_scene.camera.SwitchToFreeFly();
    m_live.sparse.Invalidate();
    m_tile.Restart();
    m_camMotion.havePrev = false;
    SetUiState(UiState::Fly);
    return true;
}

void Application::ApplyDisplayChoice()
{
    const DisplayChoice& c = kDisplays[std::clamp(m_startup.display, 0, IM_ARRAYSIZE(kDisplays) - 1)];
    if (c.w == 0)
        return;
    GLFWwindow* win = m_window.GetHandle();
    GLFWmonitor* mon = glfwGetPrimaryMonitor();
    const GLFWvidmode* mode = mon ? glfwGetVideoMode(mon) : nullptr;
    int mx = 0, my = 0;
    if (mon) glfwGetMonitorPos(mon, &mx, &my);
    if (c.w < 0)
    {
        if (!mode) return;
        if (!m_pacing.fullscreen)
        {
            glfwGetWindowPos(win, &m_pacing.windowed.x, &m_pacing.windowed.y);
            glfwGetWindowSize(win, &m_pacing.windowed.w, &m_pacing.windowed.h);
        }
        glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_FALSE);
        glfwSetWindowMonitor(win, nullptr, mx, my, mode->width, mode->height, GLFW_DONT_CARE);
        m_pacing.fullscreen = true;
    }
    else
    {
        glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_TRUE);
        const int x = mode ? mx + std::max(0, (mode->width - c.w) / 2) : 60;
        const int y = mode ? my + std::max(30, (mode->height - c.h) / 2) : 60;
        glfwSetWindowMonitor(win, nullptr, x, y, c.w, c.h, GLFW_DONT_CARE);
        glfwSetWindowSize(win, c.w, c.h);
        glfwSetWindowPos(win, x, y);
        m_pacing.fullscreen = false;
    }
    m_startup.display = 0;   // applied; "keep" from now on
}

} // namespace bhr
