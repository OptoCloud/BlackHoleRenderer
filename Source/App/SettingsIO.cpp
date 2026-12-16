// Settings that belong to the user, not to a scenario (user/settings.json): the table of
// rows, load, save and the debounced autosave; and the start-up environment overrides.

#include "Application.h"
#include "ScenarioIO.h"
#include "UserSettings.h"
#include "Utils/Env.h"
#include "Utils/Log.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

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
        {"hud", "corner", &m_hud.showCorner}, {"hud", "cockpit", &m_hud.showCockpit}, {"hud", "graphs", &m_hud.showStats},
        {"hud", "page", &m_panel.page},
        {"units", "distance", &m_hud.distUnit, 0, static_cast<int>(units::Dist::Count) - 1},
        {"units", "speed", &m_hud.speedUnit, 0, static_cast<int>(units::Speed::Count) - 1},
        {"vr", "minScale", &m_vrGov.minScale, 0.25, 1.0},
        {"vr", "minDensity", &m_vrGov.minDensity, 1.0 / 12.0, 1.0},
        // InitVR has already chosen a target from the headset's refresh rate; a saved one wins.
        {"vr", "targetFps", &m_vrGov.targetFps, kVRMinFps, 240.0},
        {"vr", "maxSteps", &m_vrs.set.maxSteps, 16, 192},
        {"vr", "weakFieldM", &m_vrs.set.weakFieldM, 0.0, 100.0},
        {"vr", "turnRate", &m_vrs.set.turnRate, 10.0, 360.0},
        {"vr", "hudFov", &m_vrs.set.hudFovDeg, 40.0, 160.0},
        {"vr", "panel", &m_vrs.set.panelEnabled}, {"vr", "hudInHeadset", &m_vrs.set.hudInHeadset},
        {"vr", "mirrorBoth", &m_vrs.set.mirrorBoth},
        {"far", "on", &m_mode.farCull}, {"far", "pixels", &m_mode.farPixels, 0.25, 8.0},
        {"preview", "steps", &m_live.set.previewSteps, kPreviewSteps.lo, kPreviewSteps.hi},
        {"preview", "hold", &m_live.set.previewHold}, {"preview", "idleRefine", &m_mode.idleRefine},
        {"preview", "idleRefineDelay", &m_mode.idleRefineDelay, 0.2, 60.0},
        {"preview", "quickQuality", &m_set.quickQuality, 0, 1},
        {"preview", "quality", &m_set.previewQuality, 0, 3},
        {"display", "dither", &m_live.set.ditherStrength, 0.0, 2.0},
        {"render", "fullQuality", &m_set.fullQuality, 0, 1},
        {"render", "width", &m_jobs.renderW, 0, 16384}, {"render", "height", &m_jobs.renderH, 0, 16384},
        {"gpu", "share", &m_jobs.dutyCycle, kGpuShare.lo, kGpuShare.hi},
        {"gpu", "jobBudgetMs", &m_jobs.jobBudgetMs, kJobBudgetMs.lo, kJobBudgetMs.hi},
        {"gpu", "liveBudgetMs", &m_jobs.liveBudgetMs, kLiveBudgetMs.lo, kLiveBudgetMs.hi},
        {"input", "rollRate", &m_input.rollRate, 5.0, 360.0},
        {"input", "lookSensitivity", &m_set.lookSensitivity, 1e-5, 0.05},
        {"timeline", "loop", &m_player.loop},
        {"timeline", "keySpacing", &m_player.keySpacing, 0.05, 600.0},
        {"timeline", "recordInterval", &m_player.recordInterval, 0.02, 10.0},
        {"window", "display", &m_startup.display, 0, 64},
    };
}

// Values that are not plain variables go through m_set: copied out before a save ...
void Application::SettingsGather()
{
    m_set.quickQuality    = static_cast<int>(m_mode.quickQuality);
    m_set.fullQuality     = static_cast<int>(m_mode.fullQuality);
    m_set.previewQuality  = static_cast<int>(m_live.sparse.GetQuality());
    m_set.lookSensitivity = m_scene.camera.GetLookSensitivity();
}

// ... and back after a load.
void Application::SettingsScatter()
{
    m_mode.quickQuality = static_cast<FullQuality>(std::clamp(m_set.quickQuality, 0, 1));
    m_mode.fullQuality  = static_cast<FullQuality>(std::clamp(m_set.fullQuality, 0, 1));
    if (m_set.previewQuality != static_cast<int>(m_live.sparse.GetQuality()))
    {
        m_live.sparse.SetQuality(static_cast<SparseRenderer::QualityPreset>(std::clamp(m_set.previewQuality, 0, 3)));
        m_live.sparse.Invalidate();
    }
    m_scene.camera.SetLookSensitivity(m_set.lookSensitivity);
}

nlohmann::json Application::SettingsJson()
{
    SettingsGather();
    nlohmann::json j = nlohmann::json::object();
    settings::Write(j, SettingsTable());
    j["post"] = PostToJson(m_post.livePostEnabled, m_post.settings);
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
            PostFromJson(*p, m_post.livePostEnabled, m_post.settings);
    }
    SettingsScatter();
    m_autosave.MarkWritten(SettingsJson().dump());   // what is in effect now; no write at start
}

// Headless stress and A/B overrides of the camera distance and the traced body
// (docs/Environment-Variables.md).
void Application::ApplyEnvOverrides()
{
    // Headless stress/A-B overrides: BHR_DIST=<camera distance in M>, BHR_SSAA=<max samples>.
    {
        auto& bp = TracedBody();
        double dist = 0.0;
        if (EnvNumber("BHR_DIST", dist, 0.01, 1e12)) m_scene.camera.SetDistance(dist);
        EnvNumber("BHR_SSAA", bp.ssaaSamples, 1, 256);
        EnvNumber("BHR_DISKVIEW", bp.diskDebug, 0, 2);
        EnvNumber("BHR_MAXSTEPS", bp.maxSteps, 1, 1 << 20);
    }
    {
        auto& bp = TracedBody();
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
        auto& bp = TracedBody();
        EnvNumber("BHR_SKYEV", bp.skyExposureEV, -40.0, 10.0);
        EnvNumber("BHR_DISKTEMP", bp.diskPeakTempK, 100.0, 1e9);
        EnvNumber("BHR_DISKSCAT", bp.diskScattering, 0.0, 1.0);
        EnvNumber("BHR_DISKH", bp.diskThickness, 0.0, 0.3);
        EnvNumber("BHR_RINGGAIN", bp.photonRingGain, 1.0, 12.0);
    }
}

} // namespace bhr
