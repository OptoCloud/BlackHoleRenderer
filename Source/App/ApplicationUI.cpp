// GUI shell of the renderer app: the Startup / Fly / Menu states, the main menu
// (nothing is traced while it shows), the docked side panel, the fly-mode HUD
// with graphs, and scenarios. The per-tab panel contents live next to their
// features in Application.cpp.

#include "Application.h"
#include "UI/UiKit.h"
#include "UI/PauseMenu.h"
#include "Utils/Log.h"
#include "Physics/KerrSchild.h"
#include "AppUtil.h"
#include "UserSettings.h"
#include "PlaybackStrip.h"
#include "Assets/ExrWriter.h"
#include "ScenarioIO.h"
#include "App/Ui/UiHelpers.h"

#include <imgui.h>
#include <implot.h>
#include <nlohmann/json.hpp>
#include <nfd.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include "PostProcessCore/PostSettingsJson.h"

#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <variant>
#include <fstream>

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
// State
// ============================================================================
void Application::SetUiState(UiState s)
{
    if (s == m_uiState)
        return;
    m_uiState = s;
    SaveSettings();
    m_firstMouse = true;     // no camera jump from the cursor mode change
    if (s == UiState::Fly)
        m_hintUntil = glfwGetTime() + 5.0;
    if (s == UiState::Startup)
        m_menuPage = MenuPage::Home;
}

void Application::ApplyShell(const shell::State& next)
{
    const shell::State cur = ShellState();
    if (next == cur)
        return;
    if (cur.ui == UiState::Render && next.ui != UiState::Render)
        ExitRenderStudio();                 // restores the preview, then leaves to Fly
    m_menuKind = next.kind;
    m_pauseSub = next.pauseSub;
    SetUiState(next.ui);
}

// ============================================================================
// Main menu. Nothing is traced while it shows (MainLoop skips the render): the
// background is a still image rendered ahead of time, the title is drawn over it.
// ============================================================================
void Application::DrawMainMenu()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 o = vp->Pos, d = vp->Size;
    const float sc = ui::Scale();
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    const ui::Fonts& fonts = ui::GetFonts();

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
        const bool sel = !action && m_menuPage == page;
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
        if (clicked && !action) m_menuPage = page;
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
    if (m_menuPage != MenuPage::Home)
    {
        const float pageX = o.x + margin + menuW + 14.0f * sc;
        const float pageW = std::min(560.0f * sc, o.x + d.x - pageX - 24.0f * sc);
        ImGui::SetNextWindowPos(ImVec2(pageX, menuY));
        ImGui::SetNextWindowSizeConstraints(ImVec2(pageW, 0.0f), ImVec2(pageW, d.y - (menuY - o.y) - 56.0f * sc));
        ImGui::SetNextWindowBgAlpha(0.93f);
        ImGui::Begin("##menupage", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize
                                            | ImGuiWindowFlags_NoSavedSettings);
        switch (m_menuPage)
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
                        std::snprintf(m_startup.loadPath, sizeof(m_startup.loadPath), "%s", path.c_str());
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
                        if (caps[i] == m_fpsCap) ci = i;
                    if (ImGui::Combo("Frame limit", &ci, capNames, IM_ARRAYSIZE(capNames)))
                        m_fpsCap = caps[ci];
                    ImGui::SetItemTooltip("Caps the live view. Vsync alone lets a fast monitor run the GPU flat out;\n"
                                          "a limit keeps it cooler and quieter. Same as BHR_FPS_CAP.");
                }
                const char* presets[] = {"Ultra-fast", "Fast", "Balanced", "Quality"};
                int pIdx = static_cast<int>(m_sparse.GetQuality());
                if (ImGui::Combo("Preview quality", &pIdx, presets, IM_ARRAYSIZE(presets)))
                    m_sparse.SetQuality(static_cast<SparseRenderer::QualityPreset>(pIdx));
                ImGui::Checkbox("Generated sky (off: cubemap texture)", &m_blackHole.Params().skyProcedural);
                ImGui::SetItemTooltip("Same as BHR_SKY=procedural / texture.");

                ImGui::SeparatorText("GPU budget");
                GpuShareSlider("GPU share for jobs");
                ImGui::SetItemTooltip("Same as --duty.");
                BudgetSlider("Job chunk budget", m_jobBudgetMs, kJobBudgetMs);
                ImGui::SetItemTooltip("GPU time per submission during a job. Same as --budget.");
                BudgetSlider("Live chunk budget", m_liveBudgetMs, kLiveBudgetMs);

                ImGui::SeparatorText("Overlays");
                ImGui::Checkbox("Frame counter and graphs (F3)", &m_showStats);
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
                QualityCombo("Quality", m_fullQuality);
                GpuShareSlider("GPU share");

                DrawJobSizeControl();

                ImGui::SeparatorText("Still image");
                ImGui::InputTextWithHint("Output file", "renders/<date_time>.exr", m_startup.stillOut, sizeof(m_startup.stillOut));
                if (ImGui::Button("Render still", ImVec2(150.0f * sc, 0)) && EnterRender())
                {
                    const std::string out = TrimPath(m_startup.stillOut);
                    StartStillJob(out.empty() ? "renders/" + Stamp() + ".exr" : out, false);
                }

                ImGui::SeparatorText("Sequence from a timeline");
                ImGui::InputText("Timeline file", m_timelinePath, sizeof(m_timelinePath));
                ImGui::InputText("Output folder", m_seqDir, sizeof(m_seqDir));
                ImGui::InputText("File prefix", m_seqName, sizeof(m_seqName));
                ImGui::Checkbox("Skip frames that already exist (resume)", &m_seqSkipExisting);
                if (ImGui::Button("Render sequence", ImVec2(150.0f * sc, 0)))
                {
                    // Load the timeline before leaving the menu, so a bad path is reported here.
                    Timeline probe;
                    std::string err;
                    const std::string tl = TrimPath(m_timelinePath);
                    if (!probe.Load(tl, m_blackHole.Params(), err))
                        m_startup.status = "Could not load timeline " + tl + ": " + err;
                    else if (EnterRender())
                    {
                        // EnterRender may load a scenario, which carries its own timeline path:
                        // the one typed here wins, and a failed reload stops the job.
                        std::snprintf(m_timelinePath, sizeof(m_timelinePath), "%s", tl.c_str());
                        if (m_timeline.Load(tl, m_blackHole.Params(), err))
                            StartSequenceJob(m_seqDir, m_seqName, false);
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
                DrawKeybindsEditor();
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
        m_camera.SwitchToFreeFly();
    m_sparse.Invalidate();
    m_tile.Restart();
    m_havePrevCam = false;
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
        if (!m_fullscreen)
        {
            glfwGetWindowPos(win, &m_windowedRect[0], &m_windowedRect[1]);
            glfwGetWindowSize(win, &m_windowedRect[2], &m_windowedRect[3]);
        }
        glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_FALSE);
        glfwSetWindowMonitor(win, nullptr, mx, my, mode->width, mode->height, GLFW_DONT_CARE);
        m_fullscreen = true;
    }
    else
    {
        glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_TRUE);
        const int x = mode ? mx + std::max(0, (mode->width - c.w) / 2) : 60;
        const int y = mode ? my + std::max(30, (mode->height - c.h) / 2) : 60;
        glfwSetWindowMonitor(win, nullptr, x, y, c.w, c.h, GLFW_DONT_CARE);
        glfwSetWindowSize(win, c.w, c.h);
        glfwSetWindowPos(win, x, y);
        m_fullscreen = false;
    }
    m_startup.display = 0;   // applied; "keep" from now on
}

// Render size of a job: the window size, or an offscreen size of its own.
bool Application::GpuShareSlider(const char* label)
{
    float pct = static_cast<float>(m_dutyCycle * 100.0);
    if (!ImGui::SliderFloat(label, &pct, static_cast<float>(kGpuShare.lo * 100.0),
                            static_cast<float>(kGpuShare.hi * 100.0), "%.0f %%"))
        return false;
    m_dutyCycle = pct / 100.0;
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

void Application::DrawJobSizeControl()
{
    struct Size { const char* label; int w, h; };
    static const Size sizes[] = {
        {"Window size", 0, 0}, {"1920 x 1080", 1920, 1080}, {"2560 x 1440", 2560, 1440},
        {"3840 x 2160 (4K)", 3840, 2160}, {"5120 x 2880 (5K)", 5120, 2880}, {"7680 x 4320 (8K)", 7680, 4320},
    };
    int cur = IM_ARRAYSIZE(sizes);          // custom
    for (int i = 0; i < IM_ARRAYSIZE(sizes); ++i)
        if (sizes[i].w == m_jobRenderW && sizes[i].h == m_jobRenderH) cur = i;
    const char* preview = cur < IM_ARRAYSIZE(sizes) ? sizes[cur].label : "Custom";
    if (ImGui::BeginCombo("Render size", preview))
    {
        for (int i = 0; i < IM_ARRAYSIZE(sizes); ++i)
            if (ImGui::Selectable(sizes[i].label, i == cur))
            {
                m_jobRenderW = sizes[i].w;
                m_jobRenderH = sizes[i].h;
            }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Jobs can render offscreen at a size larger than the window or the monitor.\n"
                          "The window shows a scaled preview while the job runs. Same as --size for headless jobs.");
    if (m_jobRenderW != 0)
    {
        int wh[2] = {m_jobRenderW, m_jobRenderH};
        if (ImGui::InputInt2("Width x height", wh))
        {
            m_jobRenderW = std::clamp(wh[0], 16, 16384);
            m_jobRenderH = std::clamp(wh[1], 16, 16384);
        }
    }
}

// ============================================================================
// Side panel (Menu state): docked to the right edge above the status bar.
// ============================================================================
bool Application::BeginSidePanel()
{
    const bool open = m_uiState == UiState::Menu;
    const float dt = std::min(m_timer.DeltaTime(), 0.05f);
    m_panelAnim = std::clamp(m_panelAnim + (open ? dt : -dt) * 7.0f, 0.0f, 1.0f);
    m_panelWidthPx = 0.0f;
    if (m_panelAnim <= 0.0f)
        return false;

    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ui::Scale();
    // The pause menu slides in from the left, the adjustments from the right.
    const bool left = shell::SideBarOnLeft(ShellState());
    const float w = ui::SideBarWidth(left, vp->Size.x, sc);
    const float e = 1.0f - (1.0f - m_panelAnim) * (1.0f - m_panelAnim);   // ease-out
    m_panelWidthPx = left ? 0.0f : w * e;       // only the right panel takes room from the view's widgets
    ImGui::SetNextWindowPos(ImVec2(left ? vp->Pos.x - w + w * e : vp->Pos.x + vp->Size.x - w * e, vp->Pos.y));
    ImGui::SetNextWindowSize(ImVec2(w, vp->Size.y - StatusBarHeight()));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##sidepanel", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();

    if (m_menuKind == MenuKind::Pause)
    {
        DrawPauseMenu();
        ImGui::End();
        return false;
    }

    ui::Caption("Adjustments");
    const char* resume = "Resume (Esc)";
    const float bw = ImGui::CalcTextSize(resume).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SameLine(ImGui::GetWindowWidth() - bw - ImGui::GetStyle().WindowPadding.x);
    if (ImGui::SmallButton(resume))
        SetUiState(UiState::Fly);

    // Search: narrows the groups below to the ones whose name or contents match.
    ImGui::SetNextItemWidth(m_panelFilter[0] ? -34.0f * sc : -FLT_MIN);
    ImGui::InputTextWithHint("##search", "Search settings (spin, bloom, timeline ...)", m_panelFilter, sizeof(m_panelFilter));
    if (m_panelFilter[0])
    {
        ImGui::SameLine();
        if (ImGui::Button("x", ImVec2(-FLT_MIN, 0)))
            m_panelFilter[0] = 0;
    }
    // Pages: one group at a time, so nothing important sits below a long scroll.
    // A search text overrides the pages and lists every matching group.
    if (!m_panelFilter[0])
    {
        const char* pages[] = {"Renderer", "Flight", "Camera", "Black Hole", "Disk", "Objects", "Sky", "Post FX", "Timeline", "Stats", "VR"};
        bool found = false;
        for (const char* p : pages)
            if (m_panelPage == p && (std::strcmp(p, "VR") != 0 || m_vr.IsActive())) found = true;
        if (!found) m_panelPage = "Renderer";
        const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        const ImGuiStyle& st = ImGui::GetStyle();
        bool first = true;
        for (const char* p : pages)
        {
            if (std::strcmp(p, "VR") == 0 && !m_vr.IsActive()) continue;
            const float bw2 = ImGui::CalcTextSize(p).x + st.FramePadding.x * 2.0f;
            if (!first)
            {
                const float next = ImGui::GetItemRectMax().x + st.ItemSpacing.x + bw2;
                if (next < right) ImGui::SameLine();
            }
            first = false;
            const bool sel = m_panelPage == p;
            if (sel) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if (ImGui::Button(p)) m_panelPage = p;
            if (sel) ImGui::PopStyleColor();
        }
    }
    ImGui::Spacing();
    // The page scrolls if it must; the header, the search box and the page row stay put.
    ImGui::BeginChild("##groups", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_None);
    return true;
}

void Application::EndSidePanel()
{
    ImGui::EndChild();
    ImGui::End();
}

// One collapsible group of the inspector. With a search text, only groups whose
// name or keyword list matches are shown, and they are opened.
bool Application::PageIs(const char* name) const
{
    return m_panelFilter[0] != 0 || m_panelPage == name;
}

bool Application::BeginPanelGroup(const char* name, const char* pages)
{
    struct Keys { const char* name; const char* words; };
    static const Keys keys[] = {
        {"Flight",     "flight thrusters thrust gravity rcs stabilised spin damping time rate hud reference prograde ship"},
        {"Renderer",   "render mode quality progressive preview full draft final debug view exposure bloom lock analytic shadow background job gpu share budget size offscreen"},
        {"Black Hole", "mass spin influence step supersample ssaa disk inner outer temperature emission thickness scattering plasma ring gain contrast opacity winding gap sun object mesh shape star companion sky exposure dust nebula hover observer velocity isco horizon"},
        {"VR",         "headset fps target budget density world scale recenter panel hud controller turn"},
        {"Camera",     "pose position rotation yaw pitch roll fov orbit telemetry speed tidal copy"},
        {"Timeline",   "keys playhead playback record loop fps spline sequence frames file"},
        {"Sky",        "layout equirect cubemap faces procedural starfield regenerate"},
        {"Post FX",    "tonemap aces agx exposure gamma bloom flare aperture blades diffraction ghosts anamorphic grain point lights"},
        {"Stats",      "fps frame gpu passes timing"},
    };
    auto lower = [](std::string s) { for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch))); return s; };
    if (m_panelFilter[0])
    {
        const std::string f = lower(m_panelFilter);
        std::string hay = lower(name);
        for (const Keys& k : keys)
            if (std::strcmp(k.name, name) == 0) hay += std::string(" ") + k.words;
        // Every word typed has to appear somewhere in the group's name or keywords.
        size_t start = 0;
        while (start < f.size())
        {
            size_t end = f.find(' ', start);
            if (end == std::string::npos) end = f.size();
            if (end > start && hay.find(f.substr(start, end - start)) == std::string::npos)
                return false;
            start = end + 1;
        }
        ImGui::SetNextItemOpen(true, ImGuiCond_Always);
    }
    else
    {
        // No search: only the chosen page, without a header.
        bool mine = m_panelPage == name;
        if (!mine && pages)
        {
            const std::string list = std::string("|") + pages + "|";
            mine = list.find("|" + m_panelPage + "|") != std::string::npos;
        }
        if (!mine)
            return false;
        ImGui::PushID(name);
        return true;
    }

    ImGui::PushFont(ui::GetFonts().bold, 0.0f);
    const bool open = ImGui::CollapsingHeader(name);
    ImGui::PopFont();
    if (!open)
        return false;
    ImGui::PushID(name);      // groups repeat labels (Exposure EV, Tonemap, Bloom ...)
    ImGui::Spacing();
    return true;
}

void Application::EndPanelGroup()
{
    ImGui::Spacing();
    ImGui::PopID();
}

// ============================================================================
// Key bindings
// ============================================================================
void Application::DrawKeybindsEditor()
{
    if (m_binds.DrawEditor())
        m_inputFrame = ImGui::GetFrameCount();      // that press was for the editor, not for the app
}

void Application::ShowToast(std::string text, double seconds)
{
    m_toast = std::move(text);
    m_toastUntil = glfwGetTime() + seconds;
}

// ============================================================================
// Render mode (R): set up, trace and grade a full-quality render.
// While it is open the camera and every scene control are locked (RenderLocked),
// so nothing can change the picture between the render and its grade.
// ============================================================================
void Application::EnterRenderStudio()
{
    if (m_uiState == UiState::Render || JobActive() || m_vr.IsActive())
        return;
    m_playing = false;
    m_recording = false;
    m_studioStep = StudioStep::Setup;
    m_studioStatus.clear();
    SetUiState(UiState::Render);
}

void Application::StartStudioRender()
{
    BeginJobRenderSize();               // offscreen at the chosen size (no-op for "window size")
    m_cpuPostEnabled = false;
    m_postDirty = true;
    m_renderMode = RenderMode::Full;
    m_tile.Restart();
    m_studioStatus.clear();
    m_studioStep = StudioStep::Rendering;
}

void Application::StopStudioRender()
{
    m_renderMode = RenderMode::Progressive;
    m_cpuPostEnabled = false;
    EndJobRenderSize();
    m_sparse.Invalidate();
    m_studioStep = StudioStep::Setup;
}

void Application::ExitRenderStudio()
{
    if (m_uiState != UiState::Render)
        return;
    StopStudioRender();
    SetUiState(UiState::Fly);
}

void Application::DrawRenderStudio()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ui::Scale();
    const float w = std::min(440.0f * sc, vp->Size.x * 0.9f);
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x - w, vp->Pos.y));
    ImGui::SetNextWindowSize(ImVec2(w, vp->Size.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##renderstudio", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();

    if (m_studioStep == StudioStep::Rendering && m_renderMode == RenderMode::Full && m_tile.IsComplete()
        && m_lastEffectiveMode == RenderMode::Full && glfwGetTime() - m_hudTraceStart > 0.2)
        m_studioStep = StudioStep::Post;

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
            const bool cur = static_cast<int>(m_studioStep) == i;
            ImGui::PushFont(ui::GetFonts().bold, 0.0f);
            ImGui::TextColored(cur ? ui::Accent() : ui::Dim(), "%s", names[i]);
            ImGui::PopFont();
        }
        ImGui::Separator();
        ImGui::Spacing();
    }
    ImGui::TextDisabled("Camera and scene controls are locked until you exit.");
    ImGui::Spacing();

    switch (m_studioStep)
    {
        case StudioStep::Setup:
        {
            DrawJobSizeControl();
            QualityCombo("Quality", m_fullQuality, "Draft (fp64, 1 ray per pixel)", "Final (fp64, supersampled)");

            // Settings that decide how carefully the picture is traced, not what it shows:
            // they do not call for another look at the preview before rendering.
            ImGui::SeparatorText("Sampling and accuracy");
            {
                BlackHoleParams& p = m_blackHole.Params();
                ImGui::BeginDisabled(m_fullQuality == FullQuality::Draft);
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
            BudgetSlider("Chunk budget", m_liveBudgetMs, kLiveBudgetMs);
            ImGui::SetItemTooltip("GPU time per frame while tracing. Smaller keeps the window responsive, larger finishes sooner.");
            ImGui::Spacing();
            if (ui::AccentButton("Start render", ImVec2(170.0f * sc, 34.0f * sc)))
                StartStudioRender();
            break;
        }
        case StudioStep::Rendering:
        {
            const double p = m_tile.GetProgress();
            const double elapsed = glfwGetTime() - m_hudTraceStart;
            const auto ext = m_renderer.GetRenderExtent();
            ui::Readout("%u x %u, %s", ext.width, ext.height, m_fullQuality == FullQuality::Draft ? "draft" : "final");
            char overlay[48];
            std::snprintf(overlay, sizeof(overlay), "%.1f %%", p * 100.0);
            ImGui::ProgressBar(static_cast<float>(p), ImVec2(-FLT_MIN, 0.0f), overlay);
            if (p > 0.02 && elapsed > 1.0)
            {
                const double eta = elapsed * (1.0 - p) / p;
                ui::Readout("Elapsed %d:%02d   about %d:%02d left", static_cast<int>(elapsed) / 60, static_cast<int>(elapsed) % 60,
                            static_cast<int>(eta) / 60, static_cast<int>(eta) % 60);
            }
            else
                ui::Readout("Elapsed %d:%02d", static_cast<int>(elapsed) / 60, static_cast<int>(elapsed) % 60);
            ImGui::Spacing();
            if (ui::DangerButton("Cancel", ImVec2(120.0f * sc, 0)))
                StopStudioRender();
            break;
        }
        case StudioStep::Post:
        {
            const auto ext = m_renderer.GetRenderExtent();
            ui::Readout("%u x %u, %s, traced in %.1f s", ext.width, ext.height,
                        m_fullQuality == FullQuality::Draft ? "draft" : "final", m_tile.GetTraceSeconds());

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
            float bloom = m_tile.GetBloomIntensity();
            if (ImGui::SliderFloat("Bloom", &bloom, 0.0f, 4.0f))
                m_tile.SetBloomIntensity(bloom);

            ImGui::SeparatorText("Save");
            ImGui::InputTextWithHint("File", "renders/<date_time>.exr", m_startup.stillOut, sizeof(m_startup.stillOut));
            if (ui::AccentButton("Save EXR", ImVec2(130.0f * sc, 0)))
            {
                std::string path = TrimPath(m_startup.stillOut);
                if (path.empty()) path = "renders/" + Stamp() + ".exr";
                std::error_code ec;
                const std::filesystem::path fp(path);
                if (fp.has_parent_path()) std::filesystem::create_directories(fp.parent_path(), ec);
                m_studioStatus = WriteCaptureExr(path, BuildScreenshotMetadata()) ? "Saved " + path : "Could not write " + path;
            }
            ImGui::SetItemTooltip("Linear beauty plus the data layers; the grade below is added as a 'post' layer when it is on.\n"
                                  "The raw render is never altered.");
            ImGui::SameLine();
            if (ImGui::Button("New render"))
                StopStudioRender();
            if (!m_studioStatus.empty())
                ImGui::TextWrapped("%s", m_studioStatus.c_str());

            ImGui::SeparatorText("Post-process");
            ImGui::BeginChild("##grade", ImVec2(0, 0));
            DrawPostProcessPanel();
            ImGui::EndChild();
            break;
        }
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Pause menu (Esc): contents of the side bar. Session actions as wide buttons, the
// rest behind submenus. The adjustment pages are on Tab.
// ---------------------------------------------------------------------------
void Application::DrawPauseMenu()
{
    auto saveTo = [this](const std::string& path) {
        std::string err;
        if (SaveScenario(path, err)) { ShowToast("Saved " + path, 3.5); AddRecent(path); }
        else                         ShowToast("Save failed: " + err, 3.5);
    };

    if (m_pauseSub != 0)
    {
        const char* titles[] = {"", "Scenario files", "Presets", "Key bindings", "Overlays"};
        if (ImGui::Button("< Back"))
            m_pauseSub = 0;
        ImGui::SameLine();
        ui::Caption(titles[std::clamp(m_pauseSub, 0, 4)]);
        ImGui::Spacing();
        ImGui::BeginChild("##pausesub", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_None);
        if (m_pauseSub == 3) DrawKeybindsEditor();
        else                 DrawScenarioPanel(m_pauseSub == 1 ? 1 : m_pauseSub == 2 ? 2 : 3);
        ImGui::EndChild();
        return;
    }

    const std::string resume = m_binds.Label("Resume", Action::Menu);
    const std::string adjust = m_binds.Label("Adjustments", Action::Adjust);
    const std::string render = m_binds.Label("Render mode", Action::RenderMode);
    ui::PauseMenuView view;
    view.resume = resume.c_str();
    view.adjust = adjust.c_str();
    view.render = render.c_str();
    view.saveTooltip = m_startup.savePath;
    view.renderDisabled = JobActive() || m_vr.IsActive();
    view.exitDisabled = RenderLocked();
    view.vr = m_vr.IsActive();
    switch (ui::DrawPauseMenuMain(view))
    {
        case ui::PauseAction::None: break;
        case ui::PauseAction::Resume:     ApplyShell(shell::OnEsc(ShellState())); break;
        case ui::PauseAction::Adjust:     ApplyShell(shell::OnTab(ShellState())); break;
        case ui::PauseAction::RenderMode: EnterRenderStudio(); break;
        case ui::PauseAction::Save:       saveTo(TrimPath(m_startup.savePath)); break;
        case ui::PauseAction::SaveAs:
        {
            const std::string path = OpenJsonDialog(true);
            if (!path.empty())
            {
                std::snprintf(m_startup.savePath, sizeof(m_startup.savePath), "%s", path.c_str());
                saveTo(path);
            }
            break;
        }
        case ui::PauseAction::ScenarioFiles: m_pauseSub = 1; break;
        case ui::PauseAction::Presets:       m_pauseSub = 2; break;
        case ui::PauseAction::KeyBindings:   m_pauseSub = 3; break;
        case ui::PauseAction::Overlays:      m_pauseSub = 4; break;
        case ui::PauseAction::ExitVR:
            m_relaunch = true;
            m_relaunchVR = VRRequest::Off;
            glfwSetWindowShouldClose(m_window.GetHandle(), GLFW_TRUE);
            break;
        case ui::PauseAction::ExitToMenu:
        {
            SaveSession();
            std::error_code ec;
            m_startup.hasLastSession = std::filesystem::exists(kLastSession, ec);
            m_startup.status.clear();
            SetUiState(UiState::Startup);
            break;
        }
        case ui::PauseAction::ExitToDesktop:
            glfwSetWindowShouldClose(m_window.GetHandle(), GLFW_TRUE);
            break;
    }
}

// Bodies of the pause menu's submenus: 1 scenario files, 2 presets, 3 overlays.
void Application::DrawScenarioPanel(int part)
{
    if (part == 1)
    {
    ImGui::TextWrapped("A scenario stores the black hole, disk, sky and object settings, the camera pose "
                       "and the render settings in one file.");

    ImGui::SeparatorText("Save");
    ImGui::InputText("File##save", m_startup.savePath, sizeof(m_startup.savePath));
    auto save = [this](const std::string& path) {
        std::string err;
        if (SaveScenario(path, err)) { m_startup.status = "Saved " + path; AddRecent(path); }
        else                         m_startup.status = "Save failed: " + err;
    };
    if (ImGui::Button("Save scenario"))
        save(TrimPath(m_startup.savePath));
    ImGui::SameLine();
    if (ImGui::Button("Save as..."))
    {
        const std::string path = OpenJsonDialog(true);
        if (!path.empty())
        {
            std::snprintf(m_startup.savePath, sizeof(m_startup.savePath), "%s", path.c_str());
            save(path);
        }
    }

    ImGui::SeparatorText("Load");
    ImGui::BeginDisabled(RenderLocked());
    ImGui::InputText("File##load", m_startup.loadPath, sizeof(m_startup.loadPath));
    auto load = [this](const std::string& path) {
        std::string err;
        if (LoadScenario(path, err)) { m_startup.status = "Loaded " + path; AddRecent(path); }
        else                         m_startup.status = "Load failed: " + err;
    };
    if (ImGui::Button("Load scenario") && m_startup.loadPath[0])
        load(TrimPath(m_startup.loadPath));
    ImGui::SameLine();
    if (ImGui::Button("Browse..."))
    {
        const std::string path = OpenJsonDialog(false);
        if (!path.empty())
        {
            std::snprintf(m_startup.loadPath, sizeof(m_startup.loadPath), "%s", path.c_str());
            load(path);
        }
    }
    if (!m_startup.recents.empty())
    {
        ImGui::Spacing();
        ImGui::TextDisabled("Recent");
        for (size_t i = 0; i < m_startup.recents.size(); ++i)
        {
            const std::string path = m_startup.recents[i];
            const std::string title = FileStem(path) + "##recent" + std::to_string(i);
            if (ui::ListRow(title.c_str(), path.c_str()))
            {
                load(path);
                break;      // the list was reordered
            }
        }
    }

    ImGui::EndDisabled();
    }
    else if (part == 2)
    {
    ImGui::BeginDisabled(RenderLocked());
    for (int i = 0; i < PresetCount(); ++i)
        if (ui::ListRow(PresetName(i), PresetNote(i)))
        {
            ApplyPreset(i);
            m_startup.status = std::string("Preset: ") + PresetName(i);
        }
    ImGui::EndDisabled();

    }
    else
    {
    ImGui::Checkbox(m_binds.Label("Graphs", Action::Graphs).c_str(), &m_showStats);
    }
    if (!m_startup.status.empty())
    {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", m_startup.status.c_str());
    }

}

} // namespace bhr
