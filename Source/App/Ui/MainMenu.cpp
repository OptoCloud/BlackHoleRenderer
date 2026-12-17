// Main menu: nothing is traced while it shows. New, load, options, render job and VR
// pages, and starting the chosen scenario.

#include "App/AppUtil.h"
#include "App/KeyBindings.h"
#include "App/Presets.h"
#include "App/State/DesktopInput.h"
#include "App/State/JobRunner.h"
#include "App/State/SettingRanges.h"
#include "App/State/WindowPacing.h"
#include "App/Ui/DisplayChoices.h"
#include "App/Ui/Panels.h"
#include "App/Ui/UiCommands.h"
#include "App/Ui/UiHelpers.h"
#include "App/Ui/UiState.h"
#include "App/Ui/UiView.h"
#include "BlackHole/BlackHoleParams.h"
#include "UI/GuiTexture.h"
#include "UI/UiKit.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>

namespace bhr {


// ============================================================================
// Main menu. Nothing is traced while it shows (MainLoop skips the render): the
// background is a still image rendered ahead of time, the title is drawn over it.
// ============================================================================
namespace {

// The main menu's pages (the column on the right of the menu).
void DrawNewPage(const UiView&, const MainMenuRefs& s, UiCommands&, float sc, bool& startNow)
{
    StartupUI& startup = s.startup;
        ui::Caption("New session");
        ImGui::Spacing();
        for (int i = 0; i < PresetCount(); ++i)
            if (ui::ListRow(PresetName(i), PresetNote(i), startup.kind == 0 && startup.preset == i))
            {
                startup.kind = 0;
                startup.preset = i;
            }
        ImGui::Spacing();
        if (ui::AccentButton("Start", ImVec2(150.0f * sc, 34.0f * sc)))
        {
            startup.kind = 0;
            startNow = true;
        }
}

void DrawLoadPage(const UiView&, const MainMenuRefs& s, UiCommands&, float sc, bool& startNow)
{
    StartupUI& startup = s.startup;
        ui::Caption("Load a scenario");
        ImGui::Spacing();
        if (startup.hasLastSession
            && ui::ListRow("Last session", "Camera and settings from when you last quit", startup.kind == 1))
            startup.kind = 1;
        for (size_t i = 0; i < startup.recents.size(); ++i)
        {
            const std::string& path = startup.recents[i];
            const std::string title = FileStem(path) + "##recent" + std::to_string(i);
            if (ui::ListRow(title.c_str(), path.c_str(), startup.kind == 2 && startup.file == path))
            {
                startup.kind = 2;
                startup.file = path;
                startup.loadPath[0] = 0;
            }
        }
        if (!startup.hasLastSession && startup.recents.empty())
            ImGui::TextDisabled("No saved scenarios yet. Save one from the pause menu (Esc) inside the renderer.");
        ImGui::SeparatorText("From a file");
        ImGui::SetNextItemWidth(-90.0f * sc);
        if (ImGui::InputTextWithHint("##loadpath", "path to a scenario .json", startup.loadPath, sizeof(startup.loadPath))
            && startup.loadPath[0])
        {
            startup.kind = 2;
            startup.file = TrimPath(startup.loadPath);
        }
        ImGui::SameLine();
        if (ImGui::Button("Browse...", ImVec2(-FLT_MIN, 0)))
        {
            const std::string path = OpenJsonDialog(false);
            if (!path.empty())
            {
                CopyTo(startup.loadPath, path);
                startup.kind = 2;
                startup.file = path;
            }
        }
        ImGui::Spacing();
        ImGui::BeginDisabled(startup.kind == 0);
        if (ui::AccentButton("Load and start", ImVec2(170.0f * sc, 34.0f * sc)))
            startNow = true;
        ImGui::EndDisabled();
}

void DrawOptionsPage(const UiView& v, const MainMenuRefs& s, UiCommands& cmds, float, bool&)
{
    StartupUI& startup = s.startup;
        ui::Caption("Options");
        ImGui::Spacing();
        std::array<const char*, kDisplays.size()> labels{};
        for (size_t i = 0; i < kDisplays.size(); ++i) labels[i] = kDisplays[i].label;
        ImGui::Combo("Window", &startup.display, labels.data(), static_cast<int>(labels.size()));
        ImGui::TextDisabled("The render size is the window size (now %d x %d). Same as --size.", v.windowW, v.windowH);

        ImGui::SeparatorText("Render");
        {
            // The presets, plus "Custom (N fps)" for any other cap (BHR_FPS_CAP, a hand edit).
            const std::size_t current = FrameLimitIndex(s.pacing.fpsCap);
            if (ImGui::BeginCombo("Frame limit", FrameLimitLabel(current, s.pacing.fpsCap).c_str()))
            {
                const std::size_t count = current < kFrameLimits.size() ? kFrameLimits.size() : current + 1;
                for (std::size_t i = 0; i < count; ++i)
                    if (ImGui::Selectable(FrameLimitLabel(i, s.pacing.fpsCap).c_str(), i == current) && i < kFrameLimits.size())
                        s.pacing.fpsCap = kFrameLimits[i];
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("Caps the live view. Vsync alone lets a fast monitor run the GPU flat out;\n"
                                  "a limit keeps it cooler and quieter. Same as BHR_FPS_CAP.");
        }
        ImGui::BeginDisabled(s.pacing.fpsCap == 0);
        ImGui::Checkbox("Reduce GPU load in distant views", &s.pacing.paceFarSky);
        ImGui::SetItemTooltip("When only the sky is traced, aim to spend half the frame on it.\n"
                              "Keeps full resolution and can slow the preview to 30 fps.");
        ImGui::EndDisabled();
        const char* presets[] = {"Ultra-fast", "Fast", "Balanced", "Quality"};
        int pIdx = v.previewQuality;
        if (ImGui::Combo("Preview quality", &pIdx, presets, IM_ARRAYSIZE(presets)))
            (void)cmds.Push(cmd::SetPreviewQuality{pIdx, /*invalidate=*/false});
        ImGui::Checkbox("Generated sky (off: cubemap texture)", &s.body.skyProcedural);
        ImGui::SetItemTooltip("Same as BHR_SKY=procedural / texture.");

        ImGui::SeparatorText("GPU budget");
        GpuShareSlider("GPU share for jobs", s.jobs);
        ImGui::SetItemTooltip("Same as --duty.");
        BudgetSlider("Job chunk budget", s.jobs.jobBudgetMs, kJobBudgetMs);
        ImGui::SetItemTooltip("GPU time per submission during a job. Same as --budget.");
        BudgetSlider("Live chunk budget", s.jobs.liveBudgetMs, kLiveBudgetMs);

        ImGui::SeparatorText("Overlays");
        ImGui::Checkbox("Frame counter and graphs (F3)", &s.hud.showStats);
}

void DrawRenderJobPage(const UiView&, const MainMenuRefs& s, UiCommands& cmds, float sc, bool&)
{
    StartupUI& startup = s.startup;
    TimelineUiState& tui = s.timelineUi;
        ui::Caption("Render job");
        ImGui::Spacing();
        ImGui::TextWrapped("Renders the selected scenario in the background with progress and ETA, and writes "
                           "linear EXR files (beauty plus data layers). Uses the scenario picked under New or Load.");
        ImGui::TextDisabled("Scenario: %s", startup.kind == 1 ? "last session"
                                          : startup.kind == 2 ? startup.file.c_str()
                                          : PresetName(startup.preset));
        QualityCombo("Quality", s.fullQuality);
        GpuShareSlider("GPU share", s.jobs);

        DrawJobSizeControl(s.jobs);

        ImGui::SeparatorText("Still image");
        ImGui::InputTextWithHint("Output file", "renders/<date_time>.exr", startup.stillOut, sizeof(startup.stillOut));
        if (ImGui::Button("Render still", ImVec2(150.0f * sc, 0)))
            (void)cmds.Push(cmd::EnterRender{cmd::EnterRender::Then::Still,
                                             ResolveOutPath(TrimPath(startup.stillOut), "renders", ".exr"), {}, {}});

        ImGui::SeparatorText("Sequence from a timeline");
        ImGui::InputText("Timeline file", tui.path.data(), tui.path.size());
        ImGui::InputText("Output folder", tui.seqDir.data(), tui.seqDir.size());
        ImGui::InputText("File prefix", tui.seqName.data(), tui.seqName.size());
        ImGui::Checkbox("Skip frames that already exist (resume)", &tui.seqSkipExisting);
        if (ImGui::Button("Render sequence", ImVec2(150.0f * sc, 0)))
            // The timeline is loaded before the menu is left, so a bad path is reported here.
            (void)cmds.Push(cmd::EnterRender{cmd::EnterRender::Then::Sequence, TrimPath(tui.path.data()),
                                             tui.seqDir.data(), tui.seqName.data()});
}

void DrawControlsPage(const UiView&, const MainMenuRefs& s, UiCommands&, float, bool&)
{
        ui::Caption("Controls");
        ImGui::Spacing();
        DrawKeybindsEditor(s.binds, s.input);
}

void DrawVRPage(const UiView&, const MainMenuRefs&, UiCommands& cmds, float sc, bool&)
{
        ui::Caption("Virtual reality");
        ImGui::Spacing();
        ImGui::TextWrapped("VR has to be chosen before the graphics device starts, so entering or leaving it "
                           "restarts the renderer. Leave VR from the pause menu (Esc) inside it. "
                           "The same as launching with --vr.");
        ImGui::Spacing();
        if (ui::AccentButton("Enter VR (SteamVR)", ImVec2(220.0f * sc, 34.0f * sc)))
            (void)cmds.Push(cmd::Relaunch{VrLaunch::SteamVR});
        ImGui::SetItemTooltip("Falls back to the desktop when no headset or SteamVR runtime is found.");
}

} // namespace

void DrawMainMenu(const UiView& v, const MainMenuRefs& s, UiCommands& cmds)
{
    const auto [o, d, sc, fonts, h] = BeginHud();
    ImDrawList* bg = h.dl;
    StartupUI& startup = s.startup;
    ShellUiState& shellUi = s.shellUi;
    TimelineUiState& tui = s.timelineUi;
    const GuiTexture& menuBg = s.menuBg;

    // ---- Background: the still, scaled to cover the window --------------------
    bg->AddRectFilled(o, ImVec2(o.x + d.x, o.y + d.y), IM_COL32(0, 0, 0, 255));
    if (menuBg.id != 0)
    {
        const float imgAspect = static_cast<float>(menuBg.width) / static_cast<float>(menuBg.height);
        const float winAspect = d.x / std::max(d.y, 1.0f);
        ImVec2 uv0(0, 0), uv1(1, 1);
        if (winAspect > imgAspect) { const float k = imgAspect / winAspect; uv0.y = 0.5f - 0.5f * k; uv1.y = 0.5f + 0.5f * k; }
        else                       { const float k = winAspect / imgAspect; uv0.x = 0.5f - 0.5f * k; uv1.x = 0.5f + 0.5f * k; }
        bg->AddImage(menuBg.id, o, ImVec2(o.x + d.x, o.y + d.y), uv0, uv1);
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
        const bool sel = !action && shellUi.menuPage == page;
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
        if (clicked && !action) shellUi.menuPage = page;
        return clicked;
    };
    ImGui::Indent(10.0f * sc);
    if (startup.hasLastSession && item("   CONTINUE", MenuPage::Home, true))
    {
        startup.kind = 1;
        startNow = true;
    }
    item("   NEW", MenuPage::New);
    item("   LOAD", MenuPage::Load);
    item("   OPTIONS", MenuPage::Options);
    item("   CONTROLS", MenuPage::Controls);
    item("   RENDER JOB", MenuPage::RenderJob);
    item("   VIRTUAL REALITY", MenuPage::VR);
    if (item("   QUIT", MenuPage::Home, true))
        (void)cmds.Push(cmd::Quit{});
    ImGui::End();
    ImGui::PopStyleVar(2);

    // ---- Page ----------------------------------------------------------------
    if (shellUi.menuPage != MenuPage::Home)
    {
        const float pageX = o.x + margin + menuW + 14.0f * sc;
        const float pageW = std::min(560.0f * sc, o.x + d.x - pageX - 24.0f * sc);
        ImGui::SetNextWindowPos(ImVec2(pageX, menuY));
        ImGui::SetNextWindowSizeConstraints(ImVec2(pageW, 0.0f), ImVec2(pageW, d.y - (menuY - o.y) - 56.0f * sc));
        ImGui::SetNextWindowBgAlpha(0.93f);
        ImGui::Begin("##menupage", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize
                                            | ImGuiWindowFlags_NoSavedSettings);
        switch (shellUi.menuPage)
        {
            case MenuPage::New: DrawNewPage(v, s, cmds, sc, startNow); break;
            case MenuPage::Load: DrawLoadPage(v, s, cmds, sc, startNow); break;
            case MenuPage::Options: DrawOptionsPage(v, s, cmds, sc, startNow); break;
            case MenuPage::RenderJob: DrawRenderJobPage(v, s, cmds, sc, startNow); break;
            case MenuPage::Controls: DrawControlsPage(v, s, cmds, sc, startNow); break;
            case MenuPage::VR: DrawVRPage(v, s, cmds, sc, startNow); break;
            default: break;
        }
        if (!startup.status.empty())
        {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, ui::Warn());
            ImGui::TextWrapped("%s", startup.status.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::End();
    }

    // ---- Footer ----------------------------------------------------------------
    const float footSize = 13.0f * sc;
    bg->AddText(fonts.body, footSize, ImVec2(o.x + margin, o.y + d.y - footSize - 18.0f * sc),
                ui::DisplayU32(0.60f, 0.64f, 0.70f, 0.9f), "Nothing is rendered until you start.");

    if (startNow)
        (void)cmds.Push(cmd::EnterRender{});
}

} // namespace bhr
