#pragma once

// App/Ui/UiCommands.h - what the GUI asks the application to do. The panels draw from a
// once-per-frame snapshot (App/Ui/UiView.h) and edit their own state structs directly; any
// side effect beyond that (start a job, load a scenario, leave a mode, ...) is pushed here
// as a command and run by Exec at one fixed point of the frame, right after the GUI. The
// queue is a fixed-capacity array reused every frame: pushing allocates nothing (a command
// that carries a path copies it into its std::string, on the click that made it).

#include "App/State/UiShell.h"
#include "Universe/NearStars.h"

#include <array>
#include <cstddef>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace bhr {

// How the application starts (main() relaunches it to enter or leave a headset).
enum class VrLaunch { Off, SteamVR, Simulated };

namespace cmd {

// Where a scenario save / load reports its result.
enum class Report { Toast, Status };

// Render jobs and render mode.
struct StartStillJob     { std::string path; bool exitWhenDone = false; };
struct StartSequenceJob  { std::string dir, name; bool exitWhenDone = false; };
struct FinishJob         { bool ok = false; std::string message; };
struct StartQuickRender  {};
struct EnterRenderStudio {};
struct ExitRenderStudio  {};
struct StartStudioRender {};
struct StopStudioRender  {};
struct SaveStudioExr     { std::string path; };      // the finished render, every channel
struct SaveStudioPicture { std::string path; };      // the finished render as shown, a display file
struct SetAnalyticShadow { bool on = false; };
struct SetTileDebugView  { int view = 0; };          // TileRenderer::DebugView
struct SetTileExposure   { float ev = 0.0f; };
struct SetTileBloom      { float intensity = 0.0f; };
struct SetPreviewQuality { int preset = 2; bool invalidate = true; };   // SparseRenderer::QualityPreset
struct PostEdited        {};                         // the grade changed: the live post chain re-grades
struct QuickScreenshot   {};                         // what is on screen, saved at the end of the frame

// Scenarios, presets and the shell.
// The main menu's selection (preset, last session or file), then fly; or then start a job
// on it: a still to `path`, or the sequence of the timeline `path` into dir/name.
struct EnterRender
{
    enum class Then { Fly, Still, Sequence };
    Then        then = Then::Fly;
    std::string path, dir, name;
};
struct SaveScenario      { std::string path; Report report = Report::Status; };
struct LoadScenario      { std::string path; };       // reports to the menu status line
struct ApplyPreset       { int index = 0; };
struct SetUiState        { shell::UiState state = shell::UiState::Fly; };
struct ApplyShell        { shell::State next; };
struct ExitToMenu        {};                         // save the session, back to the main menu
struct Quit              {};
struct Relaunch          { VrLaunch vr = VrLaunch::Off; };
struct ShowToast         { std::string text; double seconds = 3.0; };

// Ship and camera.
struct SetFlightMode     { bool on = false; };
struct StopShip          {};
struct LevelShip         {};
struct HomeOrbit {};
struct FlyToStar { universe::NearStarInfo star; bool autopilot = false; int planet = -1; };
struct RecenterVR        {};

// Timeline.
struct TogglePlay        {};
struct StopPlayback      {};
struct SeekTimeline      { double t = 0.0; };
struct AddKey            { double t = 0.0; bool movePlayhead = false; };
struct SetKey            { std::size_t index = 0; };  // replace key `index` with the current view

// Scene files.
struct LoadSceneMesh     { std::string path; };
struct ReloadSkyProcedural {};
struct ReloadSkyEquirect   { std::string path; };
struct ReloadSkyMergedCube { std::string path; };
struct ReloadSkyCubeFaces  { std::array<std::string, 6> faces; };

} // namespace cmd

using UiCommand = std::variant<std::monostate,
    cmd::StartStillJob, cmd::StartSequenceJob, cmd::FinishJob, cmd::StartQuickRender,
    cmd::EnterRenderStudio, cmd::ExitRenderStudio, cmd::StartStudioRender, cmd::StopStudioRender,
    cmd::SaveStudioExr, cmd::SaveStudioPicture, cmd::SetAnalyticShadow, cmd::SetTileDebugView, cmd::SetTileExposure, cmd::SetTileBloom,
    cmd::PostEdited, cmd::QuickScreenshot, cmd::SetPreviewQuality,
    cmd::EnterRender, cmd::SaveScenario, cmd::LoadScenario, cmd::ApplyPreset, cmd::SetUiState,
    cmd::ApplyShell, cmd::ExitToMenu, cmd::Quit, cmd::Relaunch, cmd::ShowToast,
    cmd::SetFlightMode, cmd::StopShip, cmd::LevelShip, cmd::HomeOrbit, cmd::FlyToStar, cmd::RecenterVR,
    cmd::TogglePlay, cmd::StopPlayback, cmd::SeekTimeline, cmd::AddKey, cmd::SetKey,
    cmd::LoadSceneMesh, cmd::ReloadSkyProcedural, cmd::ReloadSkyEquirect, cmd::ReloadSkyMergedCube,
    cmd::ReloadSkyCubeFaces>;

// The frame's commands, in the order the GUI pushed them. A push past the capacity is
// dropped and counted (a person cannot click 32 things in one frame; the app logs it).
class UiCommands
{
public:
    static constexpr std::size_t kCapacity = 32;

    template <class C>
    bool Push(C&& c)
    {
        if (m_count == kCapacity)
        {
            ++m_dropped;
            return false;
        }
        m_items[m_count++] = std::forward<C>(c);
        return true;
    }

    [[nodiscard]] std::size_t Size() const { return m_count; }
    [[nodiscard]] bool        Empty() const { return m_count == 0; }
    [[nodiscard]] std::size_t Dropped() const { return m_dropped; }
    [[nodiscard]] const UiCommand& operator[](std::size_t i) const { return m_items[i]; }

    // Empties the queue (and releases what the commands held); the drop count stays until
    // TakeDropped.
    void Clear()
    {
        for (std::size_t i = 0; i < m_count; ++i)
            m_items[i] = std::monostate{};
        m_count = 0;
    }
    std::size_t TakeDropped() { return std::exchange(m_dropped, std::size_t{0}); }

private:
    std::array<UiCommand, kCapacity> m_items{};
    std::size_t m_count   = 0;
    std::size_t m_dropped = 0;
};

// Runs every queued command through `sink` (one overload per command type, no virtual
// call), in push order, then empties the queue.
template <class Sink>
void Exec(UiCommands& q, Sink&& sink)
{
    for (std::size_t i = 0; i < q.Size(); ++i)
        std::visit([&sink](const auto& c) {
            if constexpr (!std::is_same_v<std::decay_t<decltype(c)>, std::monostate>)
                sink(c);
        }, q[i]);
    q.Clear();
}

// Overload set for Exec: `Exec(q, Overloaded{[&](const cmd::Quit&) {...}, ...})`.
template <class... F>
struct Overloaded : F... { using F::operator()...; };
template <class... F>
Overloaded(F...) -> Overloaded<F...>;

} // namespace bhr
