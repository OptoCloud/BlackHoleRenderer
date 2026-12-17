// Settings that belong to the user, not to a scenario (user/settings.json): the table of
// rows, load, save and the debounced autosave; and the start-up environment overrides.

#include "App/SettingsIO.h"
#include "App/FlightModel.h"
#include "App/ScenarioIO.h"
#include "App/State/DesktopInput.h"
#include "App/State/JobRunner.h"
#include "App/State/ModeState.h"
#include "App/State/PostState.h"
#include "App/State/PreviewSettings.h"
#include "App/State/SettingRanges.h"
#include "App/State/TimelinePlayer.h"
#include "App/State/VrGovernor.h"
#include "App/State/VrSettings.h"
#include "App/Ui/UiState.h"
#include "Universe/Units.h"
#include "Progressive/SparseRenderer.h"
#include "View/Camera.h"
#include "Utils/Env.h"
#include "Utils/Log.h"

#include <fmt/ranges.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

namespace bhr {

// ---------------------------------------------------------------------------
// Settings that belong to the user, not to a scenario (user/settings.json).
// The generic part (rows, clamping, old keys, the debounce) is App/UserSettings.
// ---------------------------------------------------------------------------
namespace {

// One row per setting. A new setting is one more line here (post settings: one line in
// PostProcessCore/PostSettingsJson's visitor). Never rename a key: add oldPath instead.
std::vector<settings::Row> SettingsTable(const SettingsRefs& r, SettingProxies& px)
{
    std::vector<settings::Row> rows = {
        {"flight", "on", &r.flight.on},            {"flight", "gravity", &r.flight.gravity},
        {"flight", "stabilize", &r.flight.stabilize}, {"flight", "shipView", &r.flight.shipView},
        {"flight", "thrust", &r.flight.thrust, 0.0005, 2.0},
        {"flight", "turn", &r.flight.turn, 0.1, 20.0},
        {"flight", "mouse", &r.flight.mouse, 0.5, 12.0},
        {"flight", "spinDamping", &r.flight.spinDamping, 0.0, 8.0},
        {"flight", "timeRate", &r.flight.timeRate, 0.1, 100.0},
        {"flight", "hudFrame", &r.flight.hudFrame, 0, 1},
        {"hud", "corner", &r.hud.showCorner}, {"hud", "cockpit", &r.hud.showCockpit}, {"hud", "graphs", &r.hud.showStats},
        {"hud", "page", &r.panel.page},
        {"units", "distance", &r.hud.distUnit, 0, static_cast<int>(units::Dist::Count) - 1},
        {"units", "speed", &r.hud.speedUnit, 0, static_cast<int>(units::Speed::Count) - 1},
        {"vr", "resolution", &r.vrGov.pinnedLevel, 0, 3},   // 0 = auto, else kVrLevels[n - 1]
        {"vr", "minDensity", &r.vrGov.minDensity, 1.0 / 12.0, 1.0},
        // Only a target the user chose with the slider; 0 = half the headset's rate (VrTargetFps).
        // Not "targetFps": older versions wrote 45 there from every desktop session.
        {"vr", "targetFpsChoice", &r.vrGov.chosenFps, 0.0, 240.0},
        {"vr", "maxSteps", &r.vr.maxSteps, 16, 192},
        {"vr", "weakFieldM", &r.vr.weakFieldM, kVrWeakFieldAuto, 100.0},
        {"vr", "foveated", &r.vr.foveated},
        {"vr", "foveaInnerDeg", &r.vr.foveaInnerDeg, 0.0, 60.0},
        {"vr", "foveaWidthDeg", &r.vr.foveaWidthDeg, 1.0, 60.0},
        {"vr", "foveaEdge", &r.vr.foveaEdge, 0.05, 1.0},
        {"vr", "turnRate", &r.vr.turnRate, 10.0, 360.0},
        {"vr", "hudFov", &r.vr.hudFovDeg, 40.0, 160.0},
        {"vr", "panel", &r.vr.panelEnabled}, {"vr", "hudInHeadset", &r.vr.hudInHeadset},
        {"vr", "mirrorBoth", &r.vr.mirrorBoth},
        {"far", "on", &r.mode.farCull}, {"far", "pixels", &r.mode.farPixels, 0.25, 8.0},
        {"preview", "steps", &r.preview.previewSteps, kPreviewSteps.lo, kPreviewSteps.hi},
        {"preview", "hold", &r.preview.previewHold}, {"preview", "idleRefine", &r.mode.idleRefine},
        {"preview", "idleRefineDelay", &r.mode.idleRefineDelay, 0.2, 60.0},
        {"preview", "quickQuality", &px.quickQuality, 0, 1},
        {"preview", "quality", &px.previewQuality, 0, 3},
        {"display", "dither", &r.preview.ditherStrength, 0.0, 2.0},
        {"display", "ditherMode", &px.ditherMode},
        {"display", "hdrMode", &px.displayMode},
        {"display", "paperWhite", &r.preview.display.paperWhiteNits, 0.0, kPaperWhiteMax},
        {"display", "peakNits", &r.preview.display.peakNits, 0.0, kPeakNitsMax},
        {"display", "uiWhite", &r.preview.display.uiWhite, 0.25, 4.0},
        {"render", "fullQuality", &px.fullQuality, 0, 1},
        {"render", "width", &r.jobs.renderW, 0, 16384}, {"render", "height", &r.jobs.renderH, 0, 16384},
        {"gpu", "share", &r.jobs.dutyCycle, kGpuShare.lo, kGpuShare.hi},
        {"gpu", "jobBudgetMs", &r.jobs.jobBudgetMs, kJobBudgetMs.lo, kJobBudgetMs.hi},
        {"gpu", "liveBudgetMs", &r.jobs.liveBudgetMs, kLiveBudgetMs.lo, kLiveBudgetMs.hi},
        {"input", "rollRate", &r.input.rollRate, 5.0, 360.0},
        {"input", "lookSensitivity", &px.lookSensitivity, 1e-5, 0.05},
        {"timeline", "loop", &r.player.loop},
        {"timeline", "keySpacing", &r.player.keySpacing, 0.05, 600.0},
        {"timeline", "recordInterval", &r.player.recordInterval, 0.02, 10.0},
        {"window", "fullscreen", &px.fullscreen},
        {"window", "width", &px.windowW, 0, 16384}, {"window", "height", &px.windowH, 0, 16384},
        {"pacing", "fpsCap", &r.pacing.fpsCap, 0, 1000},
    };
    AppendPictureExportRows(rows, r.preview.picture, px.picture);   // "export"
    return rows;
}

// Values that are not plain variables go through the proxies: copied out before a save ...
void SettingsGather(const SettingsRefs& r, SettingProxies& px)
{
    px.quickQuality    = static_cast<int>(r.mode.quickQuality);
    px.fullQuality     = static_cast<int>(r.mode.fullQuality);
    px.previewQuality  = static_cast<int>(r.previewTracer.GetQuality());
    px.lookSensitivity = r.camera.GetLookSensitivity();
    px.displayMode     = std::string(ToString(r.preview.display.mode));
    px.ditherMode      = std::string(ToString(r.preview.display.dither));
    GatherPictureExport(r.preview.picture, px.picture);
    // The window is set up from the file before the renderer exists (ReadSavedWindow), so
    // only this direction: full screen keeps the windowed size it will return to.
    px.fullscreen = r.pacing.fullscreen;
    const WindowSize w = r.pacing.fullscreen ? WindowSize{r.pacing.windowed.w, r.pacing.windowed.h} : r.window;
    if (w.width > 0 && w.height > 0)   // minimised: keep the last size
    {
        px.windowW = w.width;
        px.windowH = w.height;
    }
}

// ... and back after a load.
void SettingsScatter(const SettingsRefs& r, const SettingProxies& px)
{
    r.mode.quickQuality = static_cast<FullQuality>(std::clamp(px.quickQuality, 0, 1));
    r.mode.fullQuality  = static_cast<FullQuality>(std::clamp(px.fullQuality, 0, 1));
    if (px.previewQuality != static_cast<int>(r.previewTracer.GetQuality()))
    {
        r.previewTracer.SetQuality(static_cast<SparseRenderer::QualityPreset>(std::clamp(px.previewQuality, 0, 3)));
        r.previewTracer.Invalidate();
    }
    r.camera.SetLookSensitivity(px.lookSensitivity);
    // An unknown name (a hand edit, a newer version) keeps the current value.
    r.preview.display.mode   = ParseOutputModeSetting(px.displayMode).value_or(r.preview.display.mode);
    r.preview.display.dither = ParseDitherMode(px.ditherMode).value_or(r.preview.display.dither);
    ScatterPictureExport(px.picture, r.preview.picture);   // also clamps the nits
}

nlohmann::json SettingsJson(SettingsStore& store, const SettingsRefs& r)
{
    SettingsGather(r, store.proxies);
    nlohmann::json j = nlohmann::json::object();
    j["version"] = kSettingsVersion;
    settings::Write(j, SettingsTable(r, store.proxies));
    j["post"] = PostToJson(r.post.livePostEnabled, r.post.settings);
    settings::ApplyPins(j, store.pins);
    return j;
}

} // namespace

void SaveSettings(SettingsStore& store, const SettingsRefs& r)
{
    if (!store.file.Loaded())
        return;   // a start-up that failed before LoadSettings: keep the user's file
    const nlohmann::json j = SettingsJson(store, r);
    if (store.file.Save(j))
        store.autosave.MarkWritten(j.dump());
    else
        LOG_WARN("Could not write {}", store.file.Path());
}

void AutosaveSettings(SettingsStore& store, const SettingsRefs& r, double now)
{
    if (!store.file.Loaded() || now < store.autosaveNext)
        return;
    store.autosaveNext = now + 0.25;
    if (store.autosave.Poll(now, SettingsJson(store, r).dump()))
        SaveSettings(store, r);
}

void LoadSettings(SettingsStore& store, const SettingsRefs& r)
{
    std::string warning;
    const nlohmann::json j = store.file.Load(&warning);
    if (!warning.empty())
        LOG_WARN("{}", warning);
    SettingsGather(r, store.proxies);   // missing values keep the current ones
    if (j.is_object())
    {
        settings::Read(j, SettingsTable(r, store.proxies));
        if (const auto p = j.find("post"); p != j.end())
            PostFromJson(*p, r.post.livePostEnabled, r.post.settings);
    }
    SettingsScatter(r, store.proxies);
    if (const auto v = j.is_object() ? j.find("version") : j.end(); v != j.end() && v->is_number() && *v > kSettingsVersion)
        LOG_WARN("{} is from a newer version ({}); unknown keys are kept", store.file.Path(), v->dump());
    // The table as the file gave it, before anything re-reads the live state (the window's
    // mode and size were applied from it before the renderer existed).
    nlohmann::json fileView = nlohmann::json::object();
    fileView["version"] = kSettingsVersion;
    settings::Write(fileView, SettingsTable(r, store.proxies));
    fileView["post"] = PostToJson(r.post.livePostEnabled, r.post.settings);
    store.loadedText = fileView.dump();
    store.pins.clear();
    store.autosave.MarkWritten(SettingsJson(store, r).dump());   // what is in effect now; no write at start
}

void PinLaunchOverrides(SettingsStore& store, const SettingsRefs& r)
{
    if (!store.file.Loaded() || store.loadedText.empty())
        return;
    store.pins.clear();
    store.pins = settings::DiffLeaves(nlohmann::json::parse(store.loadedText), SettingsJson(store, r));
    for (const settings::Pin& p : store.pins)
        LOG_INFO("Settings: {} = {} for this run only (saved value {})", fmt::format("{}", fmt::join(p.path, ".")),
                 p.applied, p.stored);
    store.autosave.MarkWritten(SettingsJson(store, r).dump());
}

void ApplyEnvOverrides(Camera& camera, BlackHoleParams& body)
{
    // Headless stress/A-B overrides: BHR_DIST=<camera distance in M>, BHR_SSAA=<max samples>.
    {
        auto& bp = body;
        double dist = 0.0;
        if (EnvNumber("BHR_DIST", dist, 0.01, 1e12)) camera.SetDistance(dist);
        EnvNumber("BHR_SSAA", bp.ssaaSamples, 1, 256);
        EnvNumber("BHR_DISKVIEW", bp.diskDebug, 0, 2);
        EnvNumber("BHR_MAXSTEPS", bp.maxSteps, 1, 1 << 20);
    }
    {
        auto& bp = body;
        if (const char* di = EnvString("BHR_DISKIN"))     // "<radius in M>" or "isco"
        {
            double r = 0.0;   // "isco" (or anything that is not a number) puts the edge at the ISCO
            if (std::strcmp(di, "isco") != 0) EnvNumber("BHR_DISKIN", r);
            bp.diskInnerRadius = std::max(r, bp.IscoRadius());
        }
        // Comma lists, read like sscanf: the values given (from the left) are set, the
        // rest keep their defaults; the object is switched on whenever the variable is set.
        double v[5];
        auto assign = [&v](int n, std::initializer_list<float*> dst, int first = 0) {
            int i = first;
            for (float* d : dst) { if (i < n) *d = static_cast<float>(v[i]); ++i; }
        };
        if (EnvString("BHR_SUN"))      // "az,el,diameterDeg" e.g. BHR_SUN=178,-12,3
        {
            bp.sunEnabled = true;
            assign(EnvNumbers("BHR_SUN", v, 3), {&bp.sunAzimuthDeg, &bp.sunElevationDeg, &bp.sunDiameterDeg});
        }
        if (EnvString("BHR_STAR"))     // "distanceM,azDeg,elDeg,radiusRsun" e.g. BHR_STAR=28,172,-9,8
        {
            bp.starEnabled = true;
            assign(EnvNumbers("BHR_STAR", v, 4),
                   {&bp.starDistanceM, &bp.starAzimuthDeg, &bp.starElevationDeg, &bp.starRadiusSolar});
        }
        if (EnvString("BHR_OBJECT"))   // "shape,halfSizeM,distanceM,azDeg,elDeg" e.g. BHR_OBJECT=2,2,20,30,8
        {
            bp.objEnabled = true;
            const int n = EnvNumbers("BHR_OBJECT", v, 5);
            if (n >= 1) bp.objShape = static_cast<int>(v[0]);
            assign(n, {&bp.objHalfSizeM, &bp.objDistanceM, &bp.objAzimuthDeg, &bp.objElevationDeg}, 1);
        }
    }
    {
        auto& bp = body;
        EnvNumber("BHR_SKYEV", bp.skyExposureEV, -40.0, 10.0);
        EnvNumber("BHR_DISKTEMP", bp.diskPeakTempK, 100.0, 1e9);
        EnvNumber("BHR_DISKSCAT", bp.diskScattering, 0.0, 1.0);
        EnvNumber("BHR_DISKH", bp.diskThickness, 0.0, 0.3);
        EnvNumber("BHR_RINGGAIN", bp.photonRingGain, 1.0, 12.0);
    }
}

} // namespace bhr
