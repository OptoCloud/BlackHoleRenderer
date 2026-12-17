// The GUI's side effects: every command the panels pushed this frame (App/Ui/UiCommands.h)
// runs here, in push order, at one fixed point right after the GUI.

#include "App/Application.h"
#include "App/State/Ship.h"
#include "App/AppParts.h"
#include "App/AppUtil.h"
#include "App/Capture.h"
#include "App/Presets.h"
#include "App/Ui/UiHelpers.h"
#include "Utils/Log.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <filesystem>
#include <string>
#include <system_error>

namespace bhr {

// Timeline transport, shared by the Timeline group and the dock.
void Application::StopPlayback()
{
    StopAt0(m_player);
    ApplyTimelineSample(0.0);
}

void Application::SeekTimeline(double t)
{
    Seek(m_player, t);
    ApplyTimelineSample(t);
}

void Application::ExecUiCommands()
{
    // The main menu's selection, then a job on it (Then::Still / Then::Sequence).
    auto enterRender = [this](const cmd::EnterRender& c) {
        if (c.then != cmd::EnterRender::Then::Sequence)
        {
            if (EnterRender() && c.then == cmd::EnterRender::Then::Still)
                StartStillJob(c.path, false);
            return;
        }
        // Load the timeline before leaving the menu, so a bad path is reported there.
        Timeline probe;
        std::string err;
        if (!probe.Load(c.path, TracedBody(), err))
            m_gui->startup.status = "Could not load timeline " + c.path + ": " + err;
        else if (EnterRender())
        {
            // EnterRender may load a scenario, which carries its own timeline path: the one
            // typed in the menu wins, and a failed reload stops the job.
            CopyTo(m_gui->timelineUi.path, c.path);
            if (m_timeline.Load(c.path, TracedBody(), err))
                StartSequenceJob(c.dir, c.name, false);
            else
                ShowToast("Could not load timeline " + c.path + ": " + err, 5.0);
        }
    };
    auto saveScenario = [this](const cmd::SaveScenario& c) {
        std::string err;
        const bool ok = SaveScenario(c.path, err);
        if (ok) AddRecent(c.path);
        std::string text = ok ? "Saved " + c.path : "Save failed: " + err;
        if (c.report == cmd::Report::Toast) ShowToast(std::move(text), 3.5);
        else                                m_gui->startup.status = std::move(text);
    };
    auto loadScenario = [this](const cmd::LoadScenario& c) {
        std::string err;
        if (LoadScenario(c.path, err)) { m_gui->startup.status = "Loaded " + c.path; AddRecent(c.path); }
        else                           m_gui->startup.status = "Load failed: " + err;
    };
    auto setKey = [this](const cmd::SetKey& c) {
        if (c.index >= m_timeline.keys.size())
            return;
        TimelineKey& k = m_timeline.keys[c.index];
        std::string name = std::move(k.name);
        k = CaptureKey(k.t);
        k.name = std::move(name);           // "Set" replaces the view, not the event name
    };

    Exec(m_gui->cmds, Overloaded{
        [&](const cmd::StartStillJob& c)     { StartStillJob(c.path, c.exitWhenDone); },
        [&](const cmd::StartSequenceJob& c)  { StartSequenceJob(c.dir, c.name, c.exitWhenDone); },
        [&](const cmd::FinishJob& c)         { FinishJob(c.ok, c.message); },
        [&](const cmd::StartQuickRender&)    { StartQuickRender(); },
        [&](const cmd::EnterRenderStudio&)   { EnterRenderStudio(); },
        [&](const cmd::ExitRenderStudio&)    { ExitRenderStudio(); },
        [&](const cmd::StartStudioRender&)   { StartStudioRender(); },
        [&](const cmd::StopStudioRender&)    { StopStudioRender(); },
        [&](const cmd::SaveStudioExr& c)     {
            m_gui->shellUi.studioStatus = WriteCaptureExr(c.path, BuildScreenshotMetadata()) ? "Saved " + c.path
                                                                                        : "Could not write " + c.path;
        },
        [&](const cmd::SaveStudioPicture& c) {
            const image::PictureOptions o = PictureOptionsFor(m_live->set.picture);
            const std::string err = SaveShownPicture(
                {*m_renderer, *m_tile, m_live->shownPost, RenderMode::Full, m_live->output.headroom}, c.path, o);
            m_gui->shellUi.studioStatus = err.empty() ? "Saved " + c.path + " (" + Describe(o) + ")"
                                                      : "Could not write " + c.path + ": " + err;
        },
        [&](const cmd::SetAnalyticShadow& c) { m_tile->SetAnalyticMode(c.on); },
        [&](const cmd::SetTileDebugView& c)  { m_tile->SetDebugView(static_cast<TileRenderer::DebugView>(c.view)); },
        [&](const cmd::SetTileExposure& c)   { m_tile->SetExposureEV(c.ev); },
        [&](const cmd::SetTileBloom& c)      { m_tile->SetBloomIntensity(c.intensity); },
        [&](const cmd::PostEdited&)          { m_live->livePostValid = false; },
        [&](const cmd::QuickScreenshot&)     { m_quickShotPending = true; },
        [&](const cmd::SetPreviewQuality& c) {
            m_live->sparse.SetQuality(static_cast<SparseRenderer::QualityPreset>(c.preset));
            if (c.invalidate) m_live->sparse.Invalidate();
        },
        [&](const cmd::EnterRender& c)       { enterRender(c); },
        [&](const cmd::SaveScenario& c)      { saveScenario(c); },
        [&](const cmd::LoadScenario& c)      { loadScenario(c); },
        [&](const cmd::ApplyPreset& c)       {
            ApplyPreset(c.index);
            m_gui->startup.status = std::string("Preset: ") + PresetName(c.index);
        },
        [&](const cmd::SetUiState& c)        { SetUiState(c.state); },
        [&](const cmd::ApplyShell& c)        { ApplyShell(c.next); },
        [&](const cmd::ExitToMenu&)          {
            SaveSession();
            std::error_code ec;
            m_gui->startup.hasLastSession = std::filesystem::exists(kLastSession, ec);
            m_gui->startup.status.clear();
            SetUiState(UiState::Startup);
        },
        [&](const cmd::Quit&)                { glfwSetWindowShouldClose(m_window.GetHandle(), GLFW_TRUE); },
        [&](const cmd::Relaunch& c)          {
            m_relaunch = true;
            m_relaunchVR = c.vr;
            glfwSetWindowShouldClose(m_window.GetHandle(), GLFW_TRUE);
        },
        [&](const cmd::ShowToast& c)         { ShowToast(c.text, c.seconds); },
        [&](const cmd::SetFlightMode& c)     { SetFlightMode(c.on); },
        [&](const cmd::StopShip&)            { m_flight.Stop(); },
        [&](const cmd::LevelShip&)           { m_flight.Level(m_scene.camera, TracedBody()); },
        [&](const cmd::HomeOrbit&) { HomeOrbit(m_flight, m_scene, TracedBody()); },
        [&](const cmd::FlyToStar& c)         {
            ShowToast(c.autopilot ? EngageWarp(m_flight, m_scene, TracedBody(), m_nearStars->Field(), c.star, c.planet)
                                  : FlyToStar(m_flight, m_scene, TracedBody(), c.star), 3.0);
        },
        [&](const cmd::RecenterVR&)          { RecenterVR(); },
        [&](const cmd::TogglePlay&)          { TogglePlay(m_player, m_timeline.Duration()); },
        [&](const cmd::StopPlayback&)        { StopPlayback(); },
        [&](const cmd::SeekTimeline& c)      { SeekTimeline(c.t); },
        [&](const cmd::AddKey& c)            {
            m_timeline.AddKey(CaptureKey(c.t));
            if (c.movePlayhead) m_player.playhead = c.t;
        },
        [&](const cmd::SetKey& c)            { setKey(c); },
        [&](const cmd::LoadSceneMesh& c)     { LoadSceneMesh(c.path); },
        [&](const cmd::ReloadSkyProcedural&) { ReloadSkyProcedural(); },
        [&](const cmd::ReloadSkyEquirect& c) { ReloadSkyEquirect(c.path); },
        [&](const cmd::ReloadSkyMergedCube& c) { ReloadSkyMergedCube(c.path); },
        [&](const cmd::ReloadSkyCubeFaces& c)  { ReloadSkyCubeFaces(c.faces); },
    });
    if (const std::size_t dropped = m_gui->cmds.TakeDropped())
        LOG_WARN("GUI: {} commands dropped this frame (queue of {})", dropped, UiCommands::kCapacity);
}

} // namespace bhr
