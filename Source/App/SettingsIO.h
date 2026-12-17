#pragma once

// App/SettingsIO.h - the settings that belong to the user, not to a scenario
// (user/settings.json): the table of rows over the state structs they live in, load, save and
// the debounced autosave (App/UserSettings.h is the generic part); and the start-up
// environment overrides of the traced body. A scripted run (a headless job, BHR_SHOT) neither
// reads nor writes the file: the caller checks.

#include "App/State/ExportSettings.h"
#include "App/State/WindowPacing.h"
#include "App/UserSettings.h"

#include <string>
#include <vector>

namespace bhr {

class  Camera;
class  FlightModel;
class  SparseRenderer;
struct BlackHoleParams;
struct DesktopInput;
struct HudState;
struct JobRunner;
struct ModeState;
struct PostState;
struct PreviewSettings;
struct SidePanelState;
struct StartupUI;
struct TimelinePlayer;
struct VrGovernor;
struct VrSettings;

// Values that are not plain variables, copied out before a save and back after a load.
struct SettingProxies
{
    int    quickQuality = 0, fullQuality = 1, previewQuality = 2;
    double lookSensitivity = 0.002;
    std::string displayMode = "auto", ditherMode = "auto";   // DisplaySettings::mode, ::dither
    PictureExportKeys picture;                                // PictureExportSettings format and colour space
    bool   fullscreen = true;                                 // window.*: the mode and the windowed size
    int    windowW = 0, windowH = 0;
};

// The settings file's format version ("version" at the top level).
inline constexpr int kSettingsVersion = 2;

// The settings file's own state: the file (nothing is written before it was loaded), the
// proxies, the autosave's debounce and the launch overrides kept out of the file.
struct SettingsStore
{
    settings::File     file{"user/settings.json"};
    SettingProxies     proxies;
    settings::Autosave autosave;
    double             autosaveNext = 0.0;   // next poll, glfwGetTime seconds
    std::string        loadedText;           // the table as the file gave it (LoadSettings)
    std::vector<settings::Pin> pins;         // PinLaunchOverrides
};

// Every struct a setting lives in.
struct SettingsRefs
{
    FlightModel&     flight;
    HudState&        hud;
    SidePanelState&  panel;
    VrGovernor&      vrGov;
    VrSettings&      vr;
    ModeState&       mode;
    PreviewSettings& preview;
    SparseRenderer&  previewTracer;   // its quality preset
    JobRunner&       jobs;
    DesktopInput&    input;
    TimelinePlayer&  player;
    StartupUI&       startup;
    PostState&       post;
    Camera&          camera;          // look sensitivity
    WindowPacing&    pacing;          // frame limit, full screen and the windowed size
    WindowSize       window;          // the window's size now (0 x 0 when minimised)
};

// Save and autosave do nothing until LoadSettings ran (store.file.Loaded()).
void SaveSettings(SettingsStore& store, const SettingsRefs& r);
// Save on change: polled a few times a second; writes once the settings have stopped changing
// for a second (the application writes the rest on exit). `now` in glfwGetTime seconds.
void AutosaveSettings(SettingsStore& store, const SettingsRefs& r, double now);
void LoadSettings(SettingsStore& store, const SettingsRefs& r);
// After LoadSettings and the launch-time environment overrides (BHR_VR_*, BHR_BG_DUTY,
// BHR_FPS_CAP, BHR_WINDOWED, BHR_SIZE): every value that differs from the file is kept out
// of it while it holds the overridden value, so a for-this-run value never becomes permanent.
void PinLaunchOverrides(SettingsStore& store, const SettingsRefs& r);

// Headless stress and A/B overrides of the camera distance and the traced body
// (docs/Environment-Variables.md).
void ApplyEnvOverrides(Camera& camera, BlackHoleParams& body);

} // namespace bhr
