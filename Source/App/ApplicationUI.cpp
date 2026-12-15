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

using json = nlohmann::json;

// Realtime post FX settings <-> JSON. One writer and one reader, used by the user settings
// file and by scenarios (key names are part of both file formats: do not rename).
// The whole grade (post::PostSettingsToJson) plus the "on" switch of the realtime post.
// Older files hold the legacy realtime-only post keys; PostSettingsFromJson reads those.
json PostToJson(bool on, const post::PostProcessSettings& ps)
{
    json j = post::PostSettingsToJson(ps);
    j["on"] = on;
    return j;
}

// Missing or wrongly typed keys keep their current value.
void PostFromJson(const json& j, bool& on, post::PostProcessSettings& ps)
{
    if (!j.is_object()) return;
    if (auto it = j.find("on"); it != j.end() && it->is_boolean()) on = it->get<bool>();
    post::PostSettingsFromJson(j, ps);
}

const char* const kUserDir     = "user";
const char* const kLastSession = "user/last_session.json";
const char* const kRecentFile  = "user/recent.json";
const char* const kMenuImage   = "Assets/Menu/menu_bg.png";
constexpr size_t  kMaxRecent   = 8;

struct Preset
{
    const char* name;
    const char* note;
    double spin;              // a/M
    double distance, elevation;
    void (*tweak)(BlackHoleParams&);
};

const Preset kPresets[] = {
    {"Kerr with plasma disk", "a = 0.9 M, volumetric gas disk: the default view", 0.9, 50.0, 0.30, nullptr},
    {"Schwarzschild", "No spin: symmetric shadow, disk from 6 M", 0.0, 50.0, 0.30, nullptr},
    {"Near-extremal Kerr", "a = 0.998 M, disk reaching the innermost orbit", 0.998, 30.0, 0.12,
     [](BlackHoleParams& p) { p.diskInnerRadius = p.IscoRadius(); }},
    {"Thick scattering disk", "Deeper gas with electron scattering (slower)", 0.9, 45.0, 0.22,
     [](BlackHoleParams& p) { p.diskThickness = 0.10f; p.diskScattering = 0.4f; }},
    {"Thin sheet disk", "Infinitely thin disk: the fastest to trace", 0.9, 50.0, 0.30,
     [](BlackHoleParams& p) { p.diskThickness = 0.0f; }},
    {"Edge-on", "Camera almost in the disk plane", 0.9, 40.0, 0.035, nullptr},
    {"Lensing only", "No disk, night sky at cinematic exposure", 0.9, 30.0, 0.20,
     [](BlackHoleParams& p) { p.diskEnabled = false; p.skyExposureEV = 0.0f; }},
};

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

std::string Stamp()
{
    std::time_t tt = std::time(nullptr);
    std::tm tmv{};
#if defined(_WIN32)
    localtime_s(&tmv, &tt);
#else
    localtime_r(&tt, &tmv);
#endif
    char b[32];
    std::strftime(b, sizeof(b), "%Y%m%d_%H%M%S", &tmv);
    return b;
}

std::string OpenJsonDialog(bool save)
{
    return FileDialog("Scenario", "json", save ? "scenario.json" : nullptr);
}

std::string FileStem(const std::string& path)
{
    return std::filesystem::path(path).stem().string();
}

// Text with extra letter spacing, drawn straight into a draw list (nullptr: measure
// only). Returns the width.
float SpacedText(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 col, const char* text, float tracking)
{
    float x = pos.x;
    for (const char* p = text; *p; ++p)
    {
        const char ch[2] = {*p, 0};
        if (dl) dl->AddText(font, size, ImVec2(x, pos.y), col, ch);
        x += font->CalcTextSizeA(size, FLT_MAX, 0.0f, ch).x + tracking;
    }
    return x - pos.x - tracking;
}

float StatusBarHeight() { return ui::StatusBarHeight(ui::Scale()); }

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
// HUD. Drawn on the swapchain only, so it is never part of a saved render.
//   Flying:     corner HUD (always, small), cockpit overlay (H), and a small
//               playback strip while a timeline plays.
//   Menu open:  status bar and the timeline dock (the inspector is the side panel).
//   Any time:   frame graphs (F3).
// ============================================================================
namespace {

struct HudDraw
{
    ImDrawList* dl;
    float       sc;

    // Text with a soft dark outline so it reads over a bright disk. align: 0 left, 1 right, 2 centre.
    float Text(ImFont* font, float size, ImVec2 pos, ImU32 col, const char* text, int align = 0) const
    {
        const float w = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text).x;
        if (align == 1) pos.x -= w;
        if (align == 2) pos.x -= w * 0.5f;
        pos.x = std::round(pos.x);
        pos.y = std::round(pos.y);
        const ImU32 shadow = IM_COL32(0, 0, 0, 150);
        dl->AddText(font, size, ImVec2(pos.x + 1.0f, pos.y + 1.0f), shadow, text);
        dl->AddText(font, size, pos, col, text);
        return w;
    }

    // A thin progress line under the render-state text. Returns the y below it.
    float Progress(ImVec2 pos, float width, double fraction, ImU32 col) const
    {
        dl->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + 2.0f * sc), IM_COL32(255, 255, 255, 40));
        dl->AddRectFilled(pos, ImVec2(pos.x + width * static_cast<float>(fraction), pos.y + 2.0f * sc), col);
        return pos.y + 7.0f * sc;
    }
};

// A "nice" tick spacing (1, 2 or 5 times a power of ten) near the wanted one.
double NiceStep(double want)
{
    if (!(want > 0.0)) return 1.0;
    const double p = std::pow(10.0, std::floor(std::log10(want)));
    const double m = want / p;
    return (m < 1.5 ? 1.0 : m < 3.5 ? 2.0 : m < 7.5 ? 5.0 : 10.0) * p;
}

} // namespace

void Application::HudValues(double& rOverM, double& altOverM, double& latDeg) const
{
    const BlackHoleParams& bp = m_blackHole.Params();
    const DVec3  rel = m_camera.GetWorldPosition() - bp.center;
    const double r   = physics::KerrRadius<double>(rel, bp.spin);
    rOverM   = r / bp.mass;
    altOverM = (r - bp.OuterHorizon()) / bp.mass;
    latDeg   = r > 0.0 ? 90.0 - std::acos(std::clamp(rel.z / r, -1.0, 1.0)) * 180.0 / PI : 0.0;
}

units::Value Application::HudDist(double inM) const
{
    return units::ToDist(inM, units::MetresPerM(m_blackHole.Params().bhLog10SolarMass),
                         static_cast<units::Dist>(std::clamp(m_distUnit, 0, static_cast<int>(units::Dist::Count) - 1)));
}

// Timeline transport, shared by the Timeline group and the dock.
void Application::TogglePlayback()
{
    if (!m_playing && m_playhead >= m_timeline.Duration()) m_playhead = 0.0;
    m_playing = !m_playing;
}

void Application::StopPlayback()
{
    m_playing  = false;
    m_playhead = 0.0;
    ApplyTimelineSample(0.0);
}

void Application::SeekTimeline(double t)
{
    m_playhead = t;
    m_playing  = false;
    ApplyTimelineSample(t);
}

units::Value Application::HudSpeed(double inC) const
{
    return units::ToSpeed(inC, static_cast<units::Speed>(std::clamp(m_speedUnit, 0, static_cast<int>(units::Speed::Count) - 1)));
}

void Application::DrawHud()
{
    const float dtMs = m_timer.DeltaTime() * 1000.0f;
    const bool tracing = EffectiveMode() == RenderMode::Full && !m_tile.IsComplete();
    m_histFrameMs.Push(dtMs);
    m_histTraceMs.Push(tracing ? static_cast<float>(m_tile.GetTraceMsPerFrame()) : 0.0f);

    // Flight instruments belong to the realtime view (progressive preview, sky only).
    // A full render is not flown: while it traces only its progress is shown, and
    // once it is finished the picture is left clean.
    const bool realtime = EffectiveMode() != RenderMode::Full;
    {
        const double now = glfwGetTime();
        const double p = m_tile.GetProgress();
        if (!tracing)
        {
            if (m_hudWasTracing) m_hudDoneAt = now;       // just finished
        }
        else if (!m_hudWasTracing || p < m_hudLastProgress)
            m_hudTraceStart = now;                         // started or restarted
        m_hudWasTracing = tracing;
        m_hudLastProgress = p;
    }

    if (!m_toast.empty() && glfwGetTime() < m_toastUntil)
    {
        ImGuiViewport* tvp = ImGui::GetMainViewport();
        const float tsc = ui::Scale(), fs = 13.0f * tsc;
        const ui::Fonts& tf = ui::GetFonts();
        const float tw = tf.body->CalcTextSizeA(fs, FLT_MAX, 0.0f, m_toast.c_str()).x;
        const ImVec2 p(tvp->Pos.x + (tvp->Size.x - tw) * 0.5f, tvp->Pos.y + 14.0f * tsc);
        ImDrawList* tdl = ImGui::GetForegroundDrawList();
        tdl->AddRectFilled(ImVec2(p.x - 10.0f * tsc, p.y - 5.0f * tsc), ImVec2(p.x + tw + 10.0f * tsc, p.y + fs + 6.0f * tsc),
                           IM_COL32(0, 0, 0, 170), 4.0f * tsc);
        tdl->AddText(tf.body, fs, p, ui::DisplayU32(0.92f, 0.94f, 0.97f), m_toast.c_str());
    }

    if (m_uiState == UiState::Render)
    {
        if (!realtime) DrawRenderProgressHud();
        if (m_showStats) DrawStatsOverlay();
        return;
    }

    const bool menu = m_uiState == UiState::Menu || m_panelAnim > 0.0f;
    const bool flying = m_uiState == UiState::Fly && !JobActive();
    if (menu || JobActive())
        DrawStatusBar();
    else if (m_showHud)
    {
        // Flight instruments belong to flight mode only.
        if (!realtime)          DrawRenderProgressHud();
        else if (FlightActive()) DrawCornerHud();
    }
    if (flying && realtime && m_showFlight && FlightActive())
        DrawCockpit();
    shell::OverlayInputs ov;
    ov.s = ShellState();
    ov.jobActive = JobActive();
    ov.realtime = realtime;
    ov.playing = m_playing;
    ov.timelineEmpty = m_timeline.Empty();
    ov.panelOpening = m_panelAnim > 0.0f;
    if (shell::PlaybackOverlayVisible(ov))
        DrawPlaybackOverlay();
    if (shell::TimelineDockVisible(ov))
        DrawTimelineDock();
    if (m_showStats)
        DrawStatsOverlay();
}

// Render state for the HUD ("PREVIEW", "FINAL 42 %", "JOB 12.0 %", ...). Returns whether
// a full render is tracing.
bool Application::RenderStateText(char* buf, size_t n, bool job) const
{
    const RenderMode eff = EffectiveMode();
    const bool full     = eff == RenderMode::Full;
    const bool tracing  = full && !m_tile.IsComplete();
    const char* q       = EffectiveQuality() == FullQuality::Draft ? "DRAFT" : "FINAL";
    const double progress = m_tile.GetProgress();
    const double seconds  = (m_previewSettled && !full) ? -1.0 : m_tile.GetTraceSeconds();
    if (job)               std::snprintf(buf, n, "JOB %.1f %%", progress * 100.0);
    else if (tracing)      std::snprintf(buf, n, "%s %.0f %%", q, progress * 100.0);
    else if (full)         std::snprintf(buf, n, "%s  %.1f s", q, seconds);
    else                   std::snprintf(buf, n, "%s", eff == RenderMode::SkyOnly ? "SKY"
                                                       : (seconds < 0.0 ? "PREVIEW  idle" : "PREVIEW"));
    return tracing;
}

// ---- Status bar (menu open, or a job running) -----------------------------------
void Application::DrawStatusBar()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 o = vp->Pos, d = vp->Size;
    const float sc = ui::Scale();
    const ui::Fonts& fonts = ui::GetFonts();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const BlackHoleParams& bp = m_blackHole.Params();
    double r, alt, lat;
    HudValues(r, alt, lat);

    const float barH = StatusBarHeight();
    const ImVec2 b0(o.x, o.y + d.y - barH), b1(o.x + d.x, o.y + d.y);
    dl->AddRectFilled(b0, b1, ui::DisplayU32(0.035f, 0.040f, 0.048f, 0.86f));
    dl->AddLine(b0, ImVec2(b1.x, b0.y), IM_COL32(255, 255, 255, 18));
    const float fs = 13.0f * sc;
    const float ty = b0.y + (barH - fs) * 0.5f - 1.0f;
    char buf[200];
    float x = b0.x + 14.0f * sc;
    auto put = [&](ImU32 col, const char* text) {
        dl->AddText(fonts.mono, fs, ImVec2(x, ty), col, text);
        x += fonts.mono->CalcTextSizeA(fs, FLT_MAX, 0.0f, text).x + 22.0f * sc;
    };
    const ImU32 cText = ui::DisplayU32(0.86f, 0.88f, 0.92f), cDim = ui::DisplayU32(0.56f, 0.60f, 0.66f);
    const bool tracing = RenderStateText(buf, sizeof(buf), JobActive());
    put(tracing || JobActive() ? ImGui::GetColorU32(ui::Accent()) : cText, buf);
    if (RenderLocked())
    {
        std::snprintf(buf, sizeof(buf), "LOCKED: %s", LockReason());
        put(ImGui::GetColorU32(ui::Warn()), buf);
    }
    {
        char q[64];
        units::FormatWithUnit(q, sizeof(q), HudDist(r));
        std::snprintf(buf, sizeof(buf), "r %s", q);            put(cText, buf);
        units::FormatWithUnit(q, sizeof(q), HudDist(alt));
        std::snprintf(buf, sizeof(buf), "r - r+ %s", q);       put(cText, buf);
    }
    std::snprintf(buf, sizeof(buf), "a %.3f", bp.spin / bp.mass); put(cDim, buf);
    const float dtMs = m_histFrameMs.Last();
    const auto ext = m_renderer.GetRenderExtent();
    std::snprintf(buf, sizeof(buf), "%s%u x %u   %5.1f fps  %6.1f ms", m_renderer.HasRenderExtentOverride() ? "offscreen " : "",
                  ext.width, ext.height, dtMs > 0.0f ? 1000.0f / dtMs : 0.0f, dtMs);
    const float w = fonts.mono->CalcTextSizeA(fs, FLT_MAX, 0.0f, buf).x;
    dl->AddText(fonts.mono, fs, ImVec2(b1.x - w - 14.0f * sc, ty), cDim, buf);
}

// ---- Full render: progress only, then nothing -------------------------------------
void Application::DrawRenderProgressHud()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 o = vp->Pos, d = vp->Size;
    const float sc = ui::Scale();
    const ui::Fonts& fonts = ui::GetFonts();
    const HudDraw h{ImGui::GetBackgroundDrawList(), sc};
    const float m = 16.0f * sc, big = 17.0f * sc, small = 11.0f * sc;
    const double now = glfwGetTime();
    const bool tracing = !m_tile.IsComplete();
    const char* q = EffectiveQuality() == FullQuality::Draft ? "DRAFT" : "FINAL";
    char buf[160];

    // Finished: the summary stays for a few seconds and fades out.
    float alpha = 1.0f;
    if (!tracing)
    {
        const double since = now - m_hudDoneAt;
        if (since > 4.0) return;
        alpha = static_cast<float>(std::clamp(1.0 - (since - 2.5) / 1.5, 0.0, 1.0));
    }
    const ImVec4 acc = ui::Accent();
    const ImU32 cMain = tracing ? ImGui::GetColorU32(ImVec4(acc.x, acc.y, acc.z, alpha)) : ui::DisplayU32(0.90f, 0.92f, 0.95f, 0.95f * alpha);
    const ImU32 cDim = ui::DisplayU32(0.62f, 0.66f, 0.72f, 0.90f * alpha);

    float y = o.y + m;
    const double p = m_tile.GetProgress();
    if (tracing) std::snprintf(buf, sizeof(buf), "%s %.0f %%", q, p * 100.0);
    else         std::snprintf(buf, sizeof(buf), "%s  %.1f s", q, m_tile.GetTraceSeconds());
    h.Text(fonts.title, big, ImVec2(o.x + m, y), cMain, buf);
    y += big + 5.0f * sc;
    if (tracing)
        y = h.Progress(ImVec2(o.x + m, y), 160.0f * sc, p, cMain);
    const auto ext = m_renderer.GetRenderExtent();
    const double elapsed = now - m_hudTraceStart;
    if (tracing && p > 0.02 && elapsed > 1.0)
    {
        const double eta = elapsed * (1.0 - p) / p;
        std::snprintf(buf, sizeof(buf), "%u x %u   %d:%02d left", ext.width, ext.height,
                      static_cast<int>(eta) / 60, static_cast<int>(eta) % 60);
    }
    else
        std::snprintf(buf, sizeof(buf), "%u x %u", ext.width, ext.height);
    h.Text(fonts.mono, small, ImVec2(o.x + m, y), cDim, buf);
    if (RenderLocked())
    {
        std::snprintf(buf, sizeof(buf), "LOCKED: %s", LockReason());
        h.Text(fonts.mono, small, ImVec2(o.x + m, y + 16.0f * sc), ImGui::GetColorU32(ui::Warn()), buf);
    }
    if (tracing)
        h.Text(fonts.body, small, ImVec2(o.x + d.x - m, o.y + d.y - m - small), ui::DisplayU32(0.9f, 0.92f, 0.95f, 0.40f), "ESC menu", 1);
}

// ---- Corner HUD (layout B): everything in the four corners, the centre left free ---
void Application::DrawCornerHud()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 o = vp->Pos, d = vp->Size;
    const float sc = ui::Scale();
    const ui::Fonts& fonts = ui::GetFonts();
    const HudDraw h{ImGui::GetBackgroundDrawList(), sc};

    const float m = 16.0f * sc;                 // margin
    const float big = 17.0f * sc, val = 12.5f * sc, cap = 10.0f * sc, line = 16.0f * sc;
    const ImU32 cText = ui::DisplayU32(0.90f, 0.92f, 0.95f, 0.95f), cDim = ui::DisplayU32(0.62f, 0.66f, 0.72f, 0.90f);
    const ImU32 cAccent = ImGui::GetColorU32(ui::Accent());
    char buf[160];
    double r, alt, lat;
    HudValues(r, alt, lat);

    // Top left: render state.
    {
        const bool tracing = RenderStateText(buf, sizeof(buf), false);
        float y = o.y + m;
        h.Text(fonts.title, big, ImVec2(o.x + m, y), tracing ? cAccent : cText, buf);
        y += big + 5.0f * sc;
        if (tracing)
            y = h.Progress(ImVec2(o.x + m, y), 120.0f * sc, m_tile.GetProgress(), cAccent);
        const auto ext = m_renderer.GetRenderExtent();
        std::snprintf(buf, sizeof(buf), "%u x %u", ext.width, ext.height);
        h.Text(fonts.mono, cap + 1.0f * sc, ImVec2(o.x + m, y), cDim, buf);
        if (RenderLocked())
        {
            std::snprintf(buf, sizeof(buf), "LOCKED: %s", LockReason());
            h.Text(fonts.mono, cap + 1.0f * sc, ImVec2(o.x + m, y + line), ImGui::GetColorU32(ui::Warn()), buf);
        }
    }
    // Top right: frame counter with a small frame-time trace.
    {
        const float ms = m_histFrameMs.Last();
        const float xr = o.x + d.x - m;
        float y = o.y + m;
        std::snprintf(buf, sizeof(buf), "%.1f FPS", ms > 0.0f ? 1000.0f / ms : 0.0f);
        h.Text(fonts.title, big, ImVec2(xr, y), cText, buf, 1);
        y += big + 5.0f * sc;
        const float gw = 120.0f * sc, gh = 22.0f * sc;
        const int n = m_histFrameMs.Size();
        const float top = std::max(33.4f, m_histFrameMs.Max());
        ImVec2 pts[240];
        const int count = std::min(n, 240);
        for (int i = 0; i < count; ++i)
        {
            const float v = m_histFrameMs.Data()[n - count + i];
            pts[i] = ImVec2(xr - gw + gw * static_cast<float>(i) / static_cast<float>(count - 1),
                            y + gh - gh * std::min(v / top, 1.0f));
        }
        h.dl->AddPolyline(pts, count, ImGui::GetColorU32(ImVec4(ui::Accent().x, ui::Accent().y, ui::Accent().z, 0.85f)), 0, std::max(1.0f, sc));
        y += gh + 4.0f * sc;
        std::snprintf(buf, sizeof(buf), "frame %.1f ms   trace %.1f ms", ms, m_histTraceMs.Last());
        h.Text(fonts.mono, cap + 1.0f * sc, ImVec2(xr, y), cDim, buf, 1);
    }
    // Bottom left: position.
    {
        float y = o.y + d.y - m - 3.0f * line - cap - 4.0f * sc;
        SpacedText(h.dl, fonts.title, cap, ImVec2(o.x + m, y), cDim, "POSITION", cap * 0.22f);
        y += cap + 5.0f * sc;
        char q[64];
        const units::Value vr = HudDist(r), va = HudDist(alt);
        units::Format(q, sizeof(q), vr.v);
        std::snprintf(buf, sizeof(buf), "r      %9s %s", q, vr.unit);  h.Text(fonts.mono, val, ImVec2(o.x + m, y), cText, buf); y += line;
        units::Format(q, sizeof(q), va.v);
        std::snprintf(buf, sizeof(buf), "r - r+ %9s %s", q, va.unit);  h.Text(fonts.mono, val, ImVec2(o.x + m, y), cText, buf); y += line;
        std::snprintf(buf, sizeof(buf), "lat    %+9.2f deg", lat);   h.Text(fonts.mono, val, ImVec2(o.x + m, y), cText, buf);
    }
    // Bottom right: attitude and the key hint.
    {
        const double deg = 180.0 / PI;
        const float xr = o.x + d.x - m;
        float y = o.y + d.y - m - 3.0f * line - cap - 4.0f * sc;
        const float cw = SpacedText(nullptr, fonts.title, cap, ImVec2(0, 0), 0, "ATTITUDE", cap * 0.22f);
        SpacedText(h.dl, fonts.title, cap, ImVec2(xr - cw, y), cDim, "ATTITUDE", cap * 0.22f);
        y += cap + 5.0f * sc;
        std::snprintf(buf, sizeof(buf), "yaw %+7.1f  pitch %+6.1f", m_camera.GetYaw() * deg, m_camera.GetPitch() * deg);
        h.Text(fonts.mono, val, ImVec2(xr, y), cText, buf, 1); y += line;
        std::snprintf(buf, sizeof(buf), "roll %+6.1f  fov %5.1f", m_camera.GetRoll() * deg, m_camera.GetFovY() * deg);
        h.Text(fonts.mono, val, ImVec2(xr, y), cText, buf, 1); y += line;
        const bool bright = glfwGetTime() < m_hintUntil;
        const bool freefly = m_camera.GetMode() == CameraMode::FreeFly;
        char hint[256];
        auto kn = [this](Action act) { return ImGui::GetKeyName(Key(act)); };
        if (!bright)
            std::snprintf(hint, sizeof(hint), "%s menu", kn(Action::Menu));
        else if (freefly)
            std::snprintf(hint, sizeof(hint), "%s menu   %s%s%s%s fly   wheel speed   %s orbit   %s cockpit   %s render   %s quick render   %s screenshot",
                          kn(Action::Menu), kn(Action::Forward), kn(Action::Left), kn(Action::Back), kn(Action::Right),
                          kn(Action::Orbit), kn(Action::Cockpit), kn(Action::RenderMode), kn(Action::QuickRender), kn(Action::Screenshot));
        else
            std::snprintf(hint, sizeof(hint), "%s menu   drag orbit   wheel zoom   %s free-fly   %s cockpit   %s render   %s quick render   %s screenshot",
                          kn(Action::Menu), kn(Action::FreeFly), kn(Action::Cockpit), kn(Action::RenderMode), kn(Action::QuickRender),
                          kn(Action::Screenshot));
        h.Text(fonts.body, cap + 1.5f * sc, ImVec2(xr, y), ui::DisplayU32(0.9f, 0.92f, 0.95f, bright ? 0.9f : 0.45f), hint, 1);
    }
}

// ---- Cockpit overlay (layout D, toggled with H) ---------------------------------------
// Altitude and speed tapes, a reticle with a pitch ladder whose zero line is the disk
// plane, and a heading strip. Sized small on purpose.
void Application::DrawCockpit()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 o = vp->Pos, d = vp->Size;
    const float sc = ui::Scale();
    const ui::Fonts& fonts = ui::GetFonts();
    const HudDraw h{ImGui::GetBackgroundDrawList(), sc};
    ImDrawList* dl = h.dl;
    const ImU32 cLine = IM_COL32(255, 255, 255, 170), cFaint = IM_COL32(255, 255, 255, 70);
    const ImU32 cText = ui::DisplayU32(0.90f, 0.92f, 0.95f, 0.95f), cDim = ui::DisplayU32(0.66f, 0.70f, 0.76f, 0.9f);
    const ImU32 cAccent = ImGui::GetColorU32(ui::Accent());
    const float fs = 11.0f * sc, cap = 9.5f * sc;
    const double deg = 180.0 / PI;
    char buf[64];
    double r, alt, lat;
    HudValues(r, alt, lat);

    const ImVec2 c(o.x + d.x * 0.5f, o.y + d.y * 0.5f);

    // In the headset the HUD is a head-locked cylinder (see SubmitVRPanel): angles map to pixels at
    // image width / the wrapped angle, and every marker is read against the head, not the rig.
    DVec3 hf, hr, hu;
    const bool vrHud = m_vr.IsActive() && VrHeadBasis(hf, hr, hu);
    const float vrPxPerRad = d.x / static_cast<float>(glm::radians(static_cast<double>(std::clamp(m_vrHudFovDeg, 40.0f, 160.0f))));

    // Reticle.
    const float g = 5.0f * sc, a = 16.0f * sc;
    dl->AddCircle(c, 2.5f * sc, cLine, 12, std::max(1.0f, sc));
    dl->AddLine(ImVec2(c.x - a, c.y), ImVec2(c.x - g, c.y), cLine, std::max(1.0f, sc));
    dl->AddLine(ImVec2(c.x + g, c.y), ImVec2(c.x + a, c.y), cLine, std::max(1.0f, sc));
    dl->AddLine(ImVec2(c.x, c.y - a), ImVec2(c.x, c.y - g), cLine, std::max(1.0f, sc));
    dl->AddLine(ImVec2(c.x, c.y + g), ImVec2(c.x, c.y + a), cLine, std::max(1.0f, sc));

    double attPitch, attRoll, attHdg;
    HudAttitude(attPitch, attRoll, attHdg);

    // Prograde / retrograde: where the ship is going, and the opposite, relative to the hole.
    if (m_flight.on && glm::dot(m_flight.mom, m_flight.mom) > 1e-12)
    {
        DVec3 bf, br, bu;
        if (!vrHud)
            m_camera.GetBasis(bf, br, bu);
        else
            VrHeadBasis(bf, br, bu);
        const DVec3 vd = glm::normalize(m_flight.mom);
        const float focal = d.y * 0.5f / static_cast<float>(std::tan(m_camera.GetFovY() * 0.5));
        const ImU32 cMark = ui::DisplayU32(0.78f, 0.96f, 0.30f, 0.95f);
        const float th = std::max(1.5f, 1.5f * sc), rad = 9.0f * sc, pad = 34.0f * sc;
        auto mark = [&](const DVec3& v, bool pro) {
            const double z = glm::dot(v, bf);
            ImVec2 p;
            if (vrHud)
            {
                // The HUD is a cylinder around the head: x is the azimuth, y the height on the cylinder.
                const double hz = std::sqrt(z * z + glm::dot(v, br) * glm::dot(v, br));
                p = ImVec2(c.x + static_cast<float>(std::atan2(glm::dot(v, br), z)) * vrPxPerRad,
                           c.y - static_cast<float>(hz > 1e-9 ? glm::dot(v, bu) / hz : 0.0) * vrPxPerRad);
            }
            else
            {
                if (z <= 1e-3) return;                          // behind the ship
                p = ImVec2(c.x + static_cast<float>(glm::dot(v, br) / z) * focal, c.y - static_cast<float>(glm::dot(v, bu) / z) * focal);
            }
            const bool off = p.x < o.x + pad || p.x > o.x + d.x - pad || p.y < o.y + pad || p.y > o.y + d.y - pad;
            p.x = std::clamp(p.x, o.x + pad, o.x + d.x - pad);
            p.y = std::clamp(p.y, o.y + pad, o.y + d.y - pad);
            const ImU32 col = off ? ui::DisplayU32(0.78f, 0.96f, 0.30f, 0.45f) : cMark;
            dl->AddCircle(p, rad, col, 24, th);
            dl->AddLine(ImVec2(p.x - rad, p.y), ImVec2(p.x - rad * 1.9f, p.y), col, th);
            dl->AddLine(ImVec2(p.x + rad, p.y), ImVec2(p.x + rad * 1.9f, p.y), col, th);
            dl->AddLine(ImVec2(p.x, p.y - rad), ImVec2(p.x, p.y - rad * 1.9f), col, th);
            if (pro)
                dl->AddCircleFilled(p, 1.8f * sc, col, 8);
            else
            {
                const float k = rad * 0.7071f;
                dl->AddLine(ImVec2(p.x - k, p.y - k), ImVec2(p.x + k, p.y + k), col, th);
                dl->AddLine(ImVec2(p.x - k, p.y + k), ImVec2(p.x + k, p.y - k), col, th);
            }
            h.Text(fonts.title, cap, ImVec2(p.x, p.y + rad + 4.0f * sc), col, pro ? "PROGRADE" : "RETROGRADE", 2);
        };
        mark(vd, true);
        mark(-vd, false);
    }

    // Pitch ladder. Pitch is measured from the chosen reference: the disk (equatorial)
    // plane, or the local horizon of the hole. It tilts with the roll in that reference.
    {
        const double pitch = attPitch, roll = attRoll;
        const float ppd = vrHud ? vrPxPerRad * static_cast<float>(PI / 180.0)
                                : d.y / static_cast<float>(std::max(m_camera.GetFovY() * deg, 1.0));   // pixels per degree
        const float cr = std::cos(static_cast<float>(-roll)), sr = std::sin(static_cast<float>(-roll));
        const float reach = d.y * 0.38f;
        for (int k = -9; k <= 9; ++k)
        {
            const float yoff = vrHud ? static_cast<float>(std::tan((pitch - k * 10.0) / deg)) * vrPxPerRad    // a cylinder
                                     : static_cast<float>(pitch - k * 10.0) * ppd;
            if (std::abs(yoff) > reach) continue;
            const bool zero = k == 0;
            const float half = (zero ? 90.0f : 34.0f) * sc, gap = (zero ? 26.0f : 14.0f) * sc;
            auto rot = [&](float x, float y) { return ImVec2(c.x + x * cr - y * sr, c.y + x * sr + y * cr); };
            const ImU32 col = zero ? cAccent : cFaint;
            dl->AddLine(rot(-half, yoff), rot(-gap, yoff), col, std::max(1.0f, sc));
            dl->AddLine(rot(gap, yoff), rot(half, yoff), col, std::max(1.0f, sc));
            if (zero)
                h.Text(fonts.title, cap, rot(half + 6.0f * sc, yoff - cap * 0.5f), cAccent, m_flight.hudFrame ? "HORIZON" : "DISK PLANE");
            else
            {
                std::snprintf(buf, sizeof(buf), "%+d", k * 10);
                h.Text(fonts.mono, cap, rot(half + 5.0f * sc, yoff - cap * 0.5f), cDim, buf);
            }
        }
    }

    // Vertical tapes.
    const TimelineTelemetry* tm = CurrentTelemetry();
    const bool haveC = m_flight.on || (tm && std::isfinite(tm->speedLocal));
    const double speed = m_flight.on ? FlightSpeed() : haveC ? tm->speedLocal : m_camera.GetMoveSpeed();
    // nines: a speed tape near c. The scale is N = -log10(1 - v) (one major tick per extra 9:
    // 0.9, 0.99, 0.999, ...), so it keeps climbing and never reaches 1; eps = 1 - v, accurate.
    auto tape = [&](float x, bool right, double value, const char* label, bool nines = false, double eps = 1.0) {
        if (nines) value = -std::log10(std::max(eps, 1e-300));
        const float w = 50.0f * sc, th = d.y * 0.30f;
        const float y0 = c.y - th * 0.5f, y1 = c.y + th * 0.5f;
        const float x0 = right ? x - w : x, x1 = x0 + w;
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(0, 0, 0, 70));
        dl->AddLine(ImVec2(right ? x0 : x1, y0), ImVec2(right ? x0 : x1, y1), cFaint, std::max(1.0f, sc));
        const double step = nines ? 0.5 : NiceStep(std::max(std::abs(value), 1e-3) * 0.12);
        const double pxPerUnit = static_cast<double>(th) / (8.0 * step);
        const double first = std::floor((value - 4.0 * step) / step) * step;
        dl->PushClipRect(ImVec2(x0, y0), ImVec2(x1, y1), true);
        for (int i = 0; i <= 9; ++i)
        {
            const double v = first + i * step;
            const float y = c.y - static_cast<float>((v - value) * pxPerUnit);
            const float tx = right ? x0 : x1;
            dl->AddLine(ImVec2(tx, y), ImVec2(tx + (right ? 6.0f : -6.0f) * sc, y), cLine, std::max(1.0f, sc));
            if (nines)
            {
                // Label whole nines only: 0.9, 0.99, ... then 1-1e-k.
                const double k = std::round(v);
                if (std::abs(v - k) > 1e-6 || k < 1.0) continue;
                if (k <= 8.0)
                {
                    int q = 0;
                    buf[0] = '0'; buf[1] = '.';
                    for (; q < static_cast<int>(k); ++q) buf[2 + q] = '9';
                    buf[2 + q] = 0;
                }
                else
                    std::snprintf(buf, sizeof(buf), "1-1e-%d", static_cast<int>(k));
            }
            else
                std::snprintf(buf, sizeof(buf), "%.6g", std::abs(v) < step * 1e-6 ? 0.0 : v);
            h.Text(fonts.mono, cap, ImVec2(right ? x0 + 9.0f * sc : x1 - 9.0f * sc, y - cap * 0.5f), cDim, buf, right ? 0 : 1);
        }
        dl->PopClipRect();
        // Current value.
        const float bh = 18.0f * sc;
        dl->AddRectFilled(ImVec2(x0, c.y - bh * 0.5f), ImVec2(x1, c.y + bh * 0.5f), IM_COL32(0, 0, 0, 210));
        dl->AddRect(ImVec2(x0, c.y - bh * 0.5f), ImVec2(x1, c.y + bh * 0.5f), cAccent, 0.0f, 0, std::max(1.0f, sc));
        if (nines) units::FormatFractionOfC(buf, sizeof(buf), 1.0 - eps, eps);
        else       units::Format(buf, sizeof(buf), value);
        h.Text(fonts.title, 13.0f * sc, ImVec2((x0 + x1) * 0.5f, c.y - 7.0f * sc), cText, buf, 2);
        const float lw = SpacedText(nullptr, fonts.title, cap, ImVec2(0, 0), 0, label, cap * 0.2f);
        SpacedText(dl, fonts.title, cap, ImVec2((x0 + x1) * 0.5f - lw * 0.5f, y0 - cap - 5.0f * sc), cDim, label, cap * 0.2f);
    };
    const float inset = std::max(70.0f * sc, d.x * 0.16f);
    {
        // Labels carry the unit in capitals; "M" is the hole's GM/c^2, "m" the metre.
        auto label = [](char* out, size_t n, const char* prefix, const char* unit) {
            const bool geom = std::strcmp(unit, "M") == 0, metre = std::strcmp(unit, "m") == 0;
            char u[16];
            size_t i = 0;
            for (; unit[i] && i + 1 < sizeof(u); ++i) u[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(unit[i])));
            u[i] = 0;
            std::snprintf(out, n, "%s %s", prefix, geom ? "M" : metre ? "METRES" : u);
        };
        char la[32], ls[32];
        const units::Value va = HudDist(alt);
        label(la, sizeof(la), "ALT", va.unit);
        tape(o.x + inset, false, va.v, la);
        // Free-fly camera speed is world units per real second: a coordinate rate, shown in
        // the same units for scale (it is not a physical speed and can exceed c).
        const BlackHoleParams& bpU = m_blackHole.Params();
        const double inC = haveC ? speed
                                 : speed / bpU.mass * units::MetresPerM(bpU.bhLog10SolarMass) / units::kC;
        const units::Value vs = HudSpeed(inC);
        label(ls, sizeof(ls), haveC ? "SPEED" : "FLY", vs.unit);
        // Near c the c tape switches to the nines scale. eps = 1 - v from the flight model (exact
        // to the last nine) or from the timeline telemetry's speed.
        const double eps = m_flight.on ? m_flight.SpeedDeficit(m_camera, bpU) : 1.0 - inC;
        const bool nines = haveC && std::strcmp(vs.unit, "c") == 0 && eps < 0.1;
        tape(o.x + d.x - inset, true, vs.v, ls, nines, eps);
    }

    // Heading strip (camera yaw, degrees, 0..360).
    {
        const double hdg = attHdg;
        const float w = std::min(d.x * 0.24f, 320.0f * sc), sh = 18.0f * sc;
        const float y0 = c.y + d.y * 0.30f, x0 = c.x - w * 0.5f;
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + w, y0 + sh), IM_COL32(0, 0, 0, 70));
        const float ppd = w / 60.0f;                    // 60 degrees across the strip
        dl->PushClipRect(ImVec2(x0, y0 - 2.0f), ImVec2(x0 + w, y0 + sh), true);
        for (int t = -35; t <= 35; t += 5)
        {
            const double v = std::floor(hdg / 5.0) * 5.0 + t;
            const float x = c.x + static_cast<float>(v - hdg) * ppd;
            const bool major = (static_cast<int>(std::lround(v)) % 15) == 0;
            dl->AddLine(ImVec2(x, y0), ImVec2(x, y0 + (major ? 5.0f : 3.0f) * sc), cLine, std::max(1.0f, sc));
            if (major)
            {
                int lab = static_cast<int>(std::lround(v)) % 360;
                if (lab < 0) lab += 360;
                std::snprintf(buf, sizeof(buf), "%03d", lab);
                h.Text(fonts.mono, cap, ImVec2(x, y0 + 6.0f * sc), cDim, buf, 2);
            }
        }
        dl->PopClipRect();
        dl->AddTriangleFilled(ImVec2(c.x - 4.0f * sc, y0 - 6.0f * sc), ImVec2(c.x + 4.0f * sc, y0 - 6.0f * sc), ImVec2(c.x, y0 - 1.0f * sc), cAccent);
        std::snprintf(buf, sizeof(buf), "%05.1f", hdg);
        h.Text(fonts.title, fs + 1.0f * sc, ImVec2(c.x, y0 - 20.0f * sc), cText, buf, 2);
    }
}

// ---- Playback strip (layout A, small): only while a timeline plays -------------------
// Geometry in App/PlaybackStrip (tested for size); this only paints it.
void Application::DrawPlaybackOverlay()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ui::Scale();
    const ui::Fonts& fonts = ui::GetFonts();
    const HudDraw h{ImGui::GetBackgroundDrawList(), sc};
    ImDrawList* dl = h.dl;

    // Telemetry at the playhead: speed and tidal g when the timeline carries them, the
    // altitude above the horizon always.
    struct Cell { std::string value, label; };
    std::vector<Cell> cells;
    auto upper = [](std::string s) { for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c))); return s; };
    char buf[48];
    const TimelineTelemetry* tm = CurrentTelemetry();
    if (tm && std::isfinite(tm->speedLocal))
    {
        const units::Value vs = HudSpeed(tm->speedLocal);
        units::Format(buf, sizeof(buf), vs.v);
        cells.push_back({buf, upper(std::string("SPEED ") + vs.unit)});
    }
    {
        double r, alt, lat;
        HudValues(r, alt, lat);
        const units::Value va = HudDist(alt);
        units::Format(buf, sizeof(buf), va.v);
        // "M" is the hole's GM/c^2, "m" the metre: spelled out, as on the cockpit tapes.
        cells.push_back({buf, std::strcmp(va.unit, "M") == 0   ? std::string("ALT M")
                              : std::strcmp(va.unit, "m") == 0 ? std::string("ALT METRES")
                                                               : upper(std::string("ALT ") + va.unit)});
    }
    if (tm && std::isfinite(tm->tidal_g))
    {
        std::snprintf(buf, sizeof(buf), "%.3g", tm->tidal_g);
        cells.push_back({buf, "TIDAL G"});
    }

    playback::StripInput in;
    in.viewX = vp->Pos.x;
    in.viewY = vp->Pos.y;
    in.viewW = vp->Size.x;
    in.viewH = vp->Size.y;
    in.scale = sc;
    in.duration = m_timeline.Duration();
    in.playhead = m_playhead;
    for (const TimelineKey& k : m_timeline.keys)
    {
        in.keyTimes.push_back(k.t);
        in.keyNames.push_back(upper(k.name));
    }
    in.cells = static_cast<int>(cells.size());
    in.textWidth = [&](const std::string& t, float size) {
        return SpacedText(nullptr, fonts.title, size, ImVec2(0, 0), 0, t.c_str(), size * 0.18f);
    };
    const playback::StripLayout L = playback::LayoutStrip(in);

    const ImU32 cLine = IM_COL32(255, 255, 255, 60), cKey = IM_COL32(255, 255, 255, 190);
    const ImU32 cDim = ui::DisplayU32(0.66f, 0.70f, 0.76f, 0.85f), cText = ui::DisplayU32(0.92f, 0.94f, 0.97f, 0.95f);
    const ImU32 cAccent = ImGui::GetColorU32(ui::Accent());
    dl->AddLine(ImVec2(L.lineX0, L.lineY), ImVec2(L.lineX1, L.lineY), cLine, L.lineThickness);
    // The part already played, in the accent colour.
    dl->AddLine(ImVec2(L.lineX0, L.lineY), ImVec2(L.headX, L.lineY), (cAccent & 0x00FFFFFFu) | (140u << 24), L.lineThickness);
    for (float x : L.keyX)
        dl->AddCircleFilled(ImVec2(x, L.lineY), L.keyRadius, cKey, 8);
    for (const playback::StripLabel& lab : L.labels)
        SpacedText(dl, fonts.title, L.labelSize, ImVec2(lab.x, lab.y), lab.passed ? cDim : cText,
                   in.keyNames[lab.key].c_str(), L.labelSize * 0.18f);
    dl->AddCircleFilled(ImVec2(L.headX, L.lineY), L.headRadius, cAccent, 12);
    h.Text(fonts.title, L.tplusSize, ImVec2(L.headX, L.tplusY), cText, playback::FormatTPlus(m_playhead).c_str(), 2);

    for (size_t i = 0; i < cells.size() && i < L.cellX.size(); ++i)
    {
        h.Text(fonts.title, L.valueSize, ImVec2(L.cellX[i], L.valueY), cText, cells[i].value.c_str(), 2);
        const float lw = SpacedText(nullptr, fonts.title, L.captionSize, ImVec2(0, 0), 0, cells[i].label.c_str(), L.captionSize * 0.18f);
        SpacedText(dl, fonts.title, L.captionSize, ImVec2(L.cellX[i] - lw * 0.5f, L.captionY), cDim, cells[i].label.c_str(),
                   L.captionSize * 0.18f);
    }
}

// ---- Timeline dock (layout C): transport and a scrubber along the bottom ---------------
void Application::DrawTimelineDock()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ui::Scale();
    const float barH = StatusBarHeight();
    const float dockH = std::round(78.0f * sc);
    const float w = vp->Size.x - m_panelWidthPx;
    if (w < 260.0f * sc)
        return;
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x, vp->Pos.y + vp->Size.y - barH - dockH));
    ImGui::SetNextWindowSize(ImVec2(w, dockH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##timelinedock", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
                                            | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();

    const bool empty = m_timeline.Empty();
    const bool locked = RenderLocked();
    const double dur = m_timeline.Duration();

    ImGui::BeginDisabled(empty || m_recording || locked);
    if (ImGui::Button(m_playing ? "Pause" : "Play", ImVec2(64.0f * sc, 0)))
        TogglePlayback();
    ImGui::SameLine();
    if (ImGui::Button("Stop"))
        StopPlayback();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(m_recording || JobActive());
    if (ImGui::Button("Add key"))
        m_timeline.AddKey(CaptureKey(m_playhead));
    ImGui::SetItemTooltip("Stores the current view and settings as a key at the playhead.");
    ImGui::SameLine();
    if (ImGui::Button("Append key"))
    {
        const double t = empty ? 0.0 : dur + m_keySpacing;
        m_timeline.AddKey(CaptureKey(t));
        m_playhead = t;
    }
    ImGui::SetItemTooltip("Adds a key after the last one (spacing is set in the Timeline group).");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Checkbox("Loop", &m_loop);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    {
        const int pm = static_cast<int>(m_playhead) / 60, dm = static_cast<int>(dur) / 60;
        ui::Readout("%02d:%05.2f / %02d:%05.2f   %zu keys   %.0f fps%s", pm, m_playhead - pm * 60.0, dm, dur - dm * 60.0,
                    m_timeline.keys.size(), m_timeline.fps, m_recording ? "   RECORDING" : "");
    }

    // Scrubber: click or drag to move the playhead; the ticks are the keys.
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float tw = ImGui::GetContentRegionAvail().x, th = 24.0f * sc;
    ImGui::InvisibleButton("##scrub", ImVec2(tw, th));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + tw, p0.y + th), IM_COL32(255, 255, 255, 12), 3.0f * sc);
    if (empty)
        dl->AddText(ImVec2(p0.x + 8.0f * sc, p0.y + (th - ImGui::GetFontSize()) * 0.5f), ImGui::GetColorU32(ui::Dim()),
                    "No keys yet. Add key stores the current view.");
    else
    {
        const double span = std::max(dur, 1e-6);
        if (ImGui::IsItemActive() && !locked && !m_recording)
        {
            SeekTimeline(std::clamp(static_cast<double>((ImGui::GetIO().MousePos.x - p0.x) / tw), 0.0, 1.0) * span);
        }
        for (const TimelineKey& k : m_timeline.keys)
        {
            const float x = p0.x + tw * static_cast<float>(k.t / span);
            dl->AddRectFilled(ImVec2(x - sc, p0.y + 5.0f * sc), ImVec2(x + sc, p0.y + th - 5.0f * sc), IM_COL32(255, 255, 255, 150));
        }
        const float px = p0.x + tw * static_cast<float>(std::clamp(m_playhead / span, 0.0, 1.0));
        const ImU32 acc = ImGui::GetColorU32(ui::Accent());
        dl->AddLine(ImVec2(px, p0.y), ImVec2(px, p0.y + th), acc, std::max(1.5f, 1.5f * sc));
        dl->AddTriangleFilled(ImVec2(px - 5.0f * sc, p0.y - 1.0f), ImVec2(px + 5.0f * sc, p0.y - 1.0f), ImVec2(px, p0.y + 6.0f * sc), acc);
    }
    ImGui::End();
}

void Application::DrawStatsOverlay()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ui::Scale();
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + 14.0f * sc, vp->Pos.y + 40.0f * sc));
    ImGui::SetNextWindowBgAlpha(0.72f);
    ImGui::Begin("##stats", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove
                                     | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing
                                     | ImGuiWindowFlags_NoNav);
    const float ms = m_histFrameMs.Last();
    ui::Caption("Frame");
    ui::Readout("%6.1f fps   %6.2f ms   peak %6.1f ms", ms > 0.0f ? 1000.0f / ms : 0.0f, ms, m_histFrameMs.Max());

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
        ImPlot::SetupAxisLimits(ImAxis_X1, 0, m_histFrameMs.Size() - 1, ImPlotCond_Always);
        ImPlot::SetupAxisLimits(ImAxis_Y1, 0, std::max(33.4f, m_histFrameMs.Max() * 1.15f), ImPlotCond_Always);
        ImPlotSpec fill;
        fill.FillColor = ui::Accent();
        fill.FillAlpha = 0.22f;
        ImPlot::PlotShaded("frame", m_histFrameMs.Data(), m_histFrameMs.Size(), 0.0, 1.0, 0.0, fill);
        ImPlotSpec line;
        line.LineColor = ui::Accent();
        line.LineWeight = 1.5f * sc;
        ImPlot::PlotLine("frame", m_histFrameMs.Data(), m_histFrameMs.Size(), 1.0, 0.0, line);
        ImPlot::EndPlot();
    }
    ui::Caption("GPU trace per frame");
    ui::Readout("%6.1f ms   %u units", m_histTraceMs.Last(), m_tile.GetUnitsLastFrame());
    if (ImPlot::BeginPlot("##trace", plotSize, pf))
    {
        ImPlot::SetupAxes(nullptr, nullptr, ax, ax);
        ImPlot::SetupAxisLimits(ImAxis_X1, 0, m_histTraceMs.Size() - 1, ImPlotCond_Always);
        ImPlot::SetupAxisLimits(ImAxis_Y1, 0, std::max(16.0f, m_histTraceMs.Max() * 1.15f), ImPlotCond_Always);
        ImPlotSpec fill;
        fill.FillColor = ui::Warn();
        fill.FillAlpha = 0.22f;
        ImPlot::PlotShaded("trace", m_histTraceMs.Data(), m_histTraceMs.Size(), 0.0, 1.0, 0.0, fill);
        ImPlotSpec line;
        line.LineColor = ui::Warn();
        line.LineWeight = 1.5f * sc;
        ImPlot::PlotLine("trace", m_histTraceMs.Data(), m_histTraceMs.Size(), 1.0, 0.0, line);
        ImPlot::EndPlot();
    }
    ImPlot::PopStyleColor();
    ImPlot::PopStyleVar();

    if (EffectiveMode() == RenderMode::Full)
    {
        char overlay[48];
        std::snprintf(overlay, sizeof(overlay), "full render %.1f %%", m_tile.GetProgress() * 100.0);
        ImGui::ProgressBar(static_cast<float>(m_tile.GetProgress()), ImVec2(plotSize.x, 0.0f), overlay);
    }
    ui::Caption("GPU passes");
    for (auto& [name, passMs] : m_renderer.GetTimestamps().GetAllTimesMs())
        ui::Readout("%-20s %6.2f ms", name.c_str(), passMs);
    ImGui::End();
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

void Application::ToggleFullscreen()
{
    if (RenderLocked() || m_vr.IsActive())
    {
        ShowToast(m_vr.IsActive() ? "Full screen is not available in VR" : "Full screen cannot change while the render is locked", 3.0);
        return;
    }
    GLFWwindow* win = m_window.GetHandle();
    if (!m_fullscreen)
    {
        glfwGetWindowPos(win, &m_windowedRect[0], &m_windowedRect[1]);
        glfwGetWindowSize(win, &m_windowedRect[2], &m_windowedRect[3]);
        // The monitor the window is mostly on.
        int count = 0;
        GLFWmonitor** mons = glfwGetMonitors(&count);
        GLFWmonitor* best = glfwGetPrimaryMonitor();
        long bestArea = -1;
        for (int i = 0; i < count; ++i)
        {
            int mx = 0, my = 0;
            glfwGetMonitorPos(mons[i], &mx, &my);
            const GLFWvidmode* vm = glfwGetVideoMode(mons[i]);
            if (!vm) continue;
            const long ox = std::max(0, std::min(m_windowedRect[0] + m_windowedRect[2], mx + vm->width) - std::max(m_windowedRect[0], mx));
            const long oy = std::max(0, std::min(m_windowedRect[1] + m_windowedRect[3], my + vm->height) - std::max(m_windowedRect[1], my));
            if (ox * oy > bestArea) { bestArea = ox * oy; best = mons[i]; }
        }
        const GLFWvidmode* mode = best ? glfwGetVideoMode(best) : nullptr;
        if (!mode) return;
        int mx = 0, my = 0;
        glfwGetMonitorPos(best, &mx, &my);
        glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_FALSE);
        glfwSetWindowMonitor(win, nullptr, mx, my, mode->width, mode->height, GLFW_DONT_CARE);
        m_fullscreen = true;
    }
    else
    {
        glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_TRUE);
        glfwSetWindowMonitor(win, nullptr, m_windowedRect[0], m_windowedRect[1], m_windowedRect[2], m_windowedRect[3], GLFW_DONT_CARE);
        // Getting the frame back makes Windows pick a size of its own; state ours again.
        glfwSetWindowSize(win, m_windowedRect[2], m_windowedRect[3]);
        glfwSetWindowPos(win, m_windowedRect[0], m_windowedRect[1]);
        m_fullscreen = false;
    }
}

// The picture on screen: the GPU post chain's image when one is shown, else the display image.
bool Application::SaveShownView(const std::string& path, const std::string& metadata)
{
    if (m_shownPost == nullptr)
        return m_renderer.SaveExr(path, metadata);
    const auto ext = m_renderer.GetRenderExtent();
    const std::vector<uint16_t> px = m_renderer.ReadbackImageRGBA16F(m_shownPost->GetOutputImage(), ext.width, ext.height);
    std::vector<ExrLayer> layers;
    layers.push_back({"", ExrLayer::Format::RGBA16F, px.data()});
    return !px.empty() && WriteMultiLayerExr(path, ext.width, ext.height, layers, metadata);
}

// Fast screenshot: the picture on screen now (the realtime preview, with its post FX
// when they are on; or the full render as far as it has got), as a linear EXR.
void Application::QuickScreenshot()
{
    const auto ext = m_renderer.GetRenderExtent();
    const std::string path = "screenshots/" + Stamp() + "_view.exr";
    std::error_code ec;
    std::filesystem::create_directories("screenshots", ec);
    const bool ok = SaveShownView(path, BuildScreenshotMetadata());
    ShowToast(ok ? "Saved " + path : "Could not write " + path, 3.5);
    if (ok) LOG_INFO("Screenshot: {}", path);
    else    LOG_ERROR("Screenshot failed: {}", path);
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

// ---------------------------------------------------------------------------
// Settings that belong to the user, not to a scenario (user/settings.json).
// The generic part (rows, clamping, old keys, the debounce) is App/UserSettings.
// ---------------------------------------------------------------------------
namespace { const char* const kSettingsFile = "user/settings.json"; }

// One row per setting. A new setting is one more line here (post settings: one line in
// PostProcessCore/PostSettingsJson's visitor). Never rename a key: add oldPath instead.
std::vector<settings::Row> Application::SettingsTable()
{
    return {
        {"flight", "on", &m_flight.on},            {"flight", "gravity", &m_flight.gravity},
        {"flight", "stabilize", &m_flight.stabilize}, {"flight", "shipView", &m_flight.shipView},
        {"flight", "thrust", &m_flight.thrust, 0.0005, 2.0},
        {"flight", "turn", &m_flight.turn, 0.1, 20.0},
        {"flight", "mouse", &m_flight.mouse, 0.5, 12.0},
        {"flight", "spinDamping", &m_flight.spinDamping, 0.0, 8.0},
        {"flight", "timeRate", &m_flight.timeRate, 0.1, 100.0},
        {"flight", "hudFrame", &m_flight.hudFrame, 0, 1},
        {"hud", "corner", &m_showHud}, {"hud", "cockpit", &m_showFlight}, {"hud", "graphs", &m_showStats},
        {"hud", "page", &m_panelPage},
        {"units", "distance", &m_distUnit, 0, static_cast<int>(units::Dist::Count) - 1},
        {"units", "speed", &m_speedUnit, 0, static_cast<int>(units::Speed::Count) - 1},
        {"vr", "minScale", &m_vrMinScale, 0.25, 1.0},
        {"vr", "minDensity", &m_vrMinDensity, 1.0 / 12.0, 1.0},
        // InitVR has already chosen a target from the headset's refresh rate; a saved one wins.
        {"vr", "targetFps", &m_vrTargetFps, kVRMinFps, 240.0},
        {"vr", "maxSteps", &m_vrMaxSteps, 16, 192},
        {"vr", "weakFieldM", &m_vrWeakFieldM, 0.0, 100.0},
        {"vr", "turnRate", &m_vrTurnRate, 10.0, 360.0},
        {"vr", "hudFov", &m_vrHudFovDeg, 40.0, 160.0},
        {"vr", "panel", &m_vrPanelEnabled}, {"vr", "hudInHeadset", &m_vrHudInHeadset},
        {"vr", "mirrorBoth", &m_vrMirrorBoth},
        {"far", "on", &m_farCull}, {"far", "pixels", &m_farPixels, 0.25, 8.0},
        {"preview", "steps", &m_previewSteps, kPreviewSteps.lo, kPreviewSteps.hi},
        {"preview", "hold", &m_previewHold}, {"preview", "idleRefine", &m_idleRefine},
        {"preview", "idleRefineDelay", &m_idleRefineDelay, 0.2, 60.0},
        {"preview", "quickQuality", &m_set.quickQuality, 0, 1},
        {"preview", "quality", &m_set.previewQuality, 0, 3},
        {"render", "fullQuality", &m_set.fullQuality, 0, 1},
        {"render", "width", &m_jobRenderW, 0, 16384}, {"render", "height", &m_jobRenderH, 0, 16384},
        {"gpu", "share", &m_dutyCycle, kGpuShare.lo, kGpuShare.hi},
        {"gpu", "jobBudgetMs", &m_jobBudgetMs, kJobBudgetMs.lo, kJobBudgetMs.hi},
        {"gpu", "liveBudgetMs", &m_liveBudgetMs, kLiveBudgetMs.lo, kLiveBudgetMs.hi},
        {"input", "rollRate", &m_rollRate, 5.0, 360.0},
        {"input", "lookSensitivity", &m_set.lookSensitivity, 1e-5, 0.05},
        {"timeline", "loop", &m_loop},
        {"timeline", "keySpacing", &m_keySpacing, 0.05, 600.0},
        {"timeline", "recordInterval", &m_recordInterval, 0.02, 10.0},
        {"window", "display", &m_startup.display, 0, 64},
    };
}

// Values that are not plain variables go through m_set: copied out before a save ...
void Application::SettingsGather()
{
    m_set.quickQuality    = static_cast<int>(m_quickQuality);
    m_set.fullQuality     = static_cast<int>(m_fullQuality);
    m_set.previewQuality  = static_cast<int>(m_sparse.GetQuality());
    m_set.lookSensitivity = m_camera.GetLookSensitivity();
}

// ... and back after a load.
void Application::SettingsScatter()
{
    m_quickQuality = static_cast<FullQuality>(std::clamp(m_set.quickQuality, 0, 1));
    m_fullQuality  = static_cast<FullQuality>(std::clamp(m_set.fullQuality, 0, 1));
    if (m_set.previewQuality != static_cast<int>(m_sparse.GetQuality()))
    {
        m_sparse.SetQuality(static_cast<SparseRenderer::QualityPreset>(std::clamp(m_set.previewQuality, 0, 3)));
        m_sparse.Invalidate();
    }
    m_camera.SetLookSensitivity(m_set.lookSensitivity);
}

nlohmann::json Application::SettingsJson()
{
    SettingsGather();
    nlohmann::json j = nlohmann::json::object();
    settings::Write(j, SettingsTable());
    j["post"] = PostToJson(m_vrPostEnabled, m_postSettings);
    return j;
}

void Application::SaveSettings()
{
    if (Scripted())
        return;
    const nlohmann::json j = SettingsJson();
    if (settings::SaveFile(kSettingsFile, j))
        m_autosave.MarkWritten(j.dump());
    else
        LOG_WARN("Could not write {}", kSettingsFile);
}

// Save on change: polled from the main loop a few times a second; writes once the
// settings have stopped changing for a second (Shutdown writes the rest).
void Application::AutosaveSettings()
{
    if (Scripted())
        return;
    const double now = glfwGetTime();
    if (now < m_autosaveNext)
        return;
    m_autosaveNext = now + 0.25;
    if (m_autosave.Poll(now, SettingsJson().dump()))
        SaveSettings();
}

void Application::LoadSettings()
{
    // A headless job or a BHR_SHOT capture renders what its command line and environment
    // say, never what the last interactive session left behind.
    if (Scripted())
        return;
    std::string warning;
    const nlohmann::json j = settings::LoadFile(kSettingsFile, &warning);
    if (!warning.empty())
        LOG_WARN("{}", warning);
    SettingsGather();                   // missing values keep the current ones
    if (j.is_object())
    {
        settings::Read(j, SettingsTable());
        if (const auto p = j.find("post"); p != j.end())
            PostFromJson(*p, m_vrPostEnabled, m_postSettings);
    }
    SettingsScatter();
    m_autosave.MarkWritten(SettingsJson().dump());   // what is in effect now; no write at start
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

// ============================================================================
// Scenarios
// ============================================================================
int         Application::PresetCount() const { return IM_ARRAYSIZE(kPresets); }
const char* Application::PresetName(int i) const { return kPresets[i].name; }
const char* Application::PresetNote(int i) const { return kPresets[i].note; }

void Application::ApplyPreset(int i)
{
    const Preset& pr = kPresets[std::clamp(i, 0, PresetCount() - 1)];
    BlackHoleParams p;                          // start from the defaults
    p.skyProcedural = m_blackHole.Params().skyProcedural;   // the sky source is not part of a preset
    p.spin = pr.spin * p.mass;
    if (pr.spin == 0.0) p.diskInnerRadius = 6.0;
    if (pr.tweak) pr.tweak(p);
    Timeline::ApplyInvariants(p);
    m_blackHole.Params() = p;

    m_camera.SwitchToOrbit();
    m_camera.SetTarget(DVec3(0.0));
    m_camera.SetDistance(pr.distance);
    m_camera.SetElevation(pr.elevation);
    m_camera.SetAzimuth(0.0);
    m_sampleHasTelemetry = false;
    m_sparse.Invalidate();
    m_tile.Restart();
}

bool Application::SaveScenario(const std::string& path, std::string& err) const
{
    try
    {
        if (path.empty()) { err = "no file name"; return false; }
        json root = json::object();
        root["scenario"] = 1;
        root["name"] = FileStem(path);

        const DVec3 pos = m_camera.GetWorldPosition();
        json cam = json::object();
        cam["pos"]   = json::array({pos.x, pos.y, pos.z});
        cam["yaw"]   = m_camera.GetYaw();
        cam["pitch"] = m_camera.GetPitch();
        cam["roll"]  = m_camera.GetRoll();
        cam["fovY"]  = m_camera.GetFovY();
        cam["mode"]  = m_camera.GetMode() == CameraMode::FreeFly ? "freefly" : "orbit";
        cam["moveSpeed"] = m_camera.GetMoveSpeed();
        root["camera"] = cam;

        {
            BlackHoleParams sp = m_blackHole.Params();
            if (m_flightBlendHeld)                  // flight mode holds the blend at 1: store the scene's own value
                sp.cameraVelocityBlend = m_flightPrevBlend;
            root["params"] = json::parse(Timeline::ParamsToJsonText(sp));
        }

        json r = json::object();
        // A running job forces Full; store the mode it will restore.
        r["mode"]               = static_cast<int>(RenderMode::Progressive);   // kept for old readers; not used on load
        r["fullQuality"]        = static_cast<int>(m_fullQuality);
        r["progressiveQuality"] = static_cast<int>(m_sparse.GetQuality());
        r["exposureEV"]         = m_tile.GetExposureEV();
        r["bloom"]              = m_tile.GetBloomIntensity();
        r["analyticShadow"]     = m_tile.GetAnalyticMode();
        root["render"] = r;

        // Realtime post FX: part of how the scenario looks.
        root["livePost"] = PostToJson(m_vrPostEnabled, m_postSettings);

        json sky = json::object();
        sky["layout"]   = static_cast<int>(m_skyUI.layout);
        sky["equirect"] = m_skyUI.equirectPath;
        sky["merged"]   = m_skyUI.mergedCubePath;
        json faces = json::array();
        for (const auto& f : m_skyUI.facePaths) faces.push_back(std::string(f));
        sky["faces"] = faces;
        root["sky"] = sky;

        root["timeline"] = m_timelinePath;
        root["mesh"]     = m_meshPath;

        const std::filesystem::path fp(path);
        if (fp.has_parent_path())
        {
            std::error_code ec;
            std::filesystem::create_directories(fp.parent_path(), ec);
        }
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) { err = "cannot write " + path; return false; }
        out << root.dump(2) << "\n";
        return static_cast<bool>(out);
    }
    catch (const std::exception& e)
    {
        err = e.what();
        return false;
    }
}

bool Application::LoadScenario(const std::string& path, std::string& err)
{
    // A file that fails half way (a wrong type further down) must not leave the scene half
    // loaded: the parameters are put back.
    const BlackHoleParams paramsBefore = m_blackHole.Params();
    try
    {
        std::ifstream in(path, std::ios::binary);
        if (!in) { err = "cannot open " + path; return false; }
        const json root = json::parse(in);
        if (!root.is_object() || !root.contains("params"))
        {
            err = "not a scenario file";
            return false;
        }

        BlackHoleParams p = m_blackHole.Params();
        if (!Timeline::ParamsFromJsonText(root["params"].dump(), p))
        {
            err = "bad params";
            return false;
        }
        p.cameraVel = DVec4(0.0);
        Timeline::ApplyInvariants(p);
        m_blackHole.Params() = p;
        m_sampleHasTelemetry = false;

        if (auto it = root.find("camera"); it != root.end() && it->is_object())
        {
            const json& c = *it;
            DVec3 pos = m_camera.GetWorldPosition();
            if (c.contains("pos") && c["pos"].is_array() && c["pos"].size() == 3)
                pos = DVec3(c["pos"][0].get<double>(), c["pos"][1].get<double>(), c["pos"][2].get<double>());
            m_camera.SetLook(pos, c.value("yaw", m_camera.GetYaw()), c.value("pitch", m_camera.GetPitch()),
                             c.value("roll", 0.0));
            m_camera.SetFovY(c.value("fovY", m_camera.GetFovY()));
            m_camera.SetMoveSpeed(c.value("moveSpeed", m_camera.GetMoveSpeed()));
            if (c.value("mode", std::string("orbit")) != "freefly")
                m_camera.SwitchToOrbit();
        }

        if (auto it = root.find("livePost"); it != root.end() && it->is_object())
        {
            PostFromJson(*it, m_vrPostEnabled, m_postSettings);
            m_livePostValid   = false;
            m_postDirty       = true;
        }
        if (auto it = root.find("render"); it != root.end() && it->is_object())
        {
            const json& r = *it;
            m_fullQuality    = static_cast<FullQuality>(std::clamp(r.value("fullQuality", static_cast<int>(m_fullQuality)), 0, 1));
            m_sparse.SetQuality(static_cast<SparseRenderer::QualityPreset>(
                std::clamp(r.value("progressiveQuality", static_cast<int>(m_sparse.GetQuality())), 0, 3)));
            m_tile.SetExposureEV(r.value("exposureEV", m_tile.GetExposureEV()));
            m_tile.SetBloomIntensity(r.value("bloom", m_tile.GetBloomIntensity()));
            m_tile.SetAnalyticMode(r.value("analyticShadow", m_tile.GetAnalyticMode()));
        }

        if (auto it = root.find("timeline"); it != root.end() && it->is_string())
            std::snprintf(m_timelinePath, sizeof(m_timelinePath), "%s", it->get<std::string>().c_str());

        // Sky source and mesh: reload only when the file names one that differs from
        // what is loaded (both are slow).
        if (auto it = root.find("sky"); it != root.end() && it->is_object())
        {
            const json& sk = *it;
            const auto layout = static_cast<SkyLayout>(std::clamp(sk.value("layout", 0), 0, 3));
            const std::string eq = sk.value("equirect", std::string());
            const std::string mg = sk.value("merged", std::string());
            if (layout == SkyLayout::Equirectangular && !eq.empty()
                && (m_skyUI.layout != layout || eq != m_skyUI.equirectPath))
            {
                std::snprintf(m_skyUI.equirectPath, sizeof(m_skyUI.equirectPath), "%s", eq.c_str());
                m_skyUI.layout = layout;
                ReloadSkyEquirect(eq);
            }
            else if (layout == SkyLayout::MergedCube && !mg.empty()
                     && (m_skyUI.layout != layout || mg != m_skyUI.mergedCubePath))
            {
                std::snprintf(m_skyUI.mergedCubePath, sizeof(m_skyUI.mergedCubePath), "%s", mg.c_str());
                m_skyUI.layout = layout;
                ReloadSkyMergedCube(mg);
            }
            else if (layout == SkyLayout::CubeFaces && sk.contains("faces") && sk["faces"].is_array()
                     && sk["faces"].size() == 6)
            {
                std::array<std::string, 6> faces;
                bool differs = m_skyUI.layout != layout, complete = true;
                for (size_t i = 0; i < 6; ++i)
                {
                    faces[i] = sk["faces"][i].get<std::string>();
                    complete = complete && !faces[i].empty();
                    differs = differs || faces[i] != m_skyUI.facePaths[i];
                }
                if (complete && differs)
                {
                    for (size_t i = 0; i < 6; ++i)
                        std::snprintf(m_skyUI.facePaths[i], sizeof(m_skyUI.facePaths[i]), "%s", faces[i].c_str());
                    m_skyUI.layout = layout;
                    ReloadSkyCubeFaces(faces);
                }
            }
            else if (layout == SkyLayout::Procedural && m_skyUI.layout != SkyLayout::Procedural)
            {
                m_skyUI.layout = layout;
                ReloadSkyProcedural();
            }
        }
        if (auto it = root.find("mesh"); it != root.end() && it->is_string())
        {
            const std::string mesh = it->get<std::string>();
            if (!mesh.empty() && mesh != m_meshPath)
            {
                std::snprintf(m_meshPath, sizeof(m_meshPath), "%s", mesh.c_str());
                LoadSceneMesh(mesh);
            }
        }

        m_sparse.Invalidate();
        m_tile.Restart();
        m_havePrevCam = false;
        return true;
    }
    catch (const std::exception& e)
    {
        m_blackHole.Params() = paramsBefore;
        err = e.what();
        return false;
    }
}

void Application::InitScenarios()
{
    std::error_code ec;
    m_startup.hasLastSession = std::filesystem::exists(kLastSession, ec);
    m_startup.kind = m_startup.hasLastSession ? 1 : 0;
    try
    {
        std::ifstream in(kRecentFile, std::ios::binary);
        if (in)
        {
            const json root = json::parse(in);
            if (root.contains("recent") && root["recent"].is_array())
                for (const auto& e : root["recent"])
                    if (e.is_string() && std::filesystem::exists(e.get<std::string>(), ec)
                        && m_startup.recents.size() < kMaxRecent)
                        m_startup.recents.push_back(e.get<std::string>());
        }
    }
    catch (const std::exception& e)
    {
        LOG_WARN("Recent scenario list ignored: {}", e.what());
    }
    // The main-menu background (a still rendered ahead of time). Only needed when
    // the menu can show.
    if (m_headless.kind == HeadlessRequest::Kind::None)
        m_menuBg = m_imgui.LoadTexture(kMenuImage);
}

void Application::AddRecent(const std::string& path)
{
    if (path.empty() || path == kLastSession)
        return;
    auto& r = m_startup.recents;
    PushRecent(r, path, kMaxRecent);
    try
    {
        std::error_code ec;
        std::filesystem::create_directories(kUserDir, ec);
        json root = json::object();
        root["recent"] = r;
        std::ofstream out(kRecentFile, std::ios::binary | std::ios::trunc);
        out << root.dump(2) << "\n";
    }
    catch (const std::exception& e)
    {
        LOG_WARN("Could not write {}: {}", kRecentFile, e.what());
    }
}

void Application::SaveSession()
{
    // Only interactive desktop sessions that actually entered the render: a headless
    // job, a VR run or quitting from the main menu must not overwrite it.
    if (m_uiState == UiState::Startup || Scripted() || m_vr.IsActive())
        return;
    std::string err;
    if (!SaveScenario(kLastSession, err))
        LOG_WARN("Could not save the session: {}", err);
}

} // namespace bhr
