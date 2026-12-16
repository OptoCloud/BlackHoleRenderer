// Scenario files (camera, scene, render and sky settings in one JSON file), the built-in
// presets, the recent-files list and the last session.

#include "Application.h"
#include "UI/ImGuiBackend.h"
#include "VR/VRSystem.h"
#include "AppUtil.h"
#include "Presets.h"
#include "ScenarioIO.h"
#include "Timeline.h"
#include "App/Ui/UiHelpers.h"
#include "Utils/Log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>

namespace bhr {

namespace {

using json = nlohmann::json;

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

} // namespace

// ============================================================================
// Scenarios
// ============================================================================
int         PresetCount() { return static_cast<int>(std::size(kPresets)); }
const char* PresetName(int i) { return kPresets[std::clamp(i, 0, PresetCount() - 1)].name; }
const char* PresetNote(int i) { return kPresets[std::clamp(i, 0, PresetCount() - 1)].note; }

// A preset or a scenario puts the camera somewhere new: the ship stops there (flight mode stays
// as it was) and the tiered position starts over from the camera. Without this a ship state gone
// bad survived the load and pulled the camera straight back.
void Application::RestartShipAt(const DVec3& rel)
{
    m_flight.Stop();
    m_scene.nav.Place(rel);
}

void Application::ApplyPreset(int i)
{
    const Preset& pr = kPresets[std::clamp(i, 0, PresetCount() - 1)];
    BlackHoleParams p;                          // start from the defaults
    p.skyProcedural = TracedBody().skyProcedural;   // the sky source is not part of a preset
    p.spin = pr.spin * p.mass;
    if (pr.spin == 0.0) p.diskInnerRadius = 6.0;
    if (pr.tweak) pr.tweak(p);
    Timeline::ApplyInvariants(p);
    TracedBody() = p;

    m_scene.camera.SwitchToOrbit();
    m_scene.camera.SetTarget(DVec3(0.0));
    m_scene.camera.SetDistance(pr.distance);
    m_scene.camera.SetElevation(pr.elevation);
    m_scene.camera.SetAzimuth(0.0);
    RestartShipAt(m_scene.camera.GetWorldPosition() - p.center);
    m_player.sampleHasTelemetry = false;
    m_live.sparse.Invalidate();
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

        const DVec3 pos = m_scene.camera.GetWorldPosition();
        json cam = json::object();
        cam["pos"]   = json::array({pos.x, pos.y, pos.z});
        cam["yaw"]   = m_scene.camera.GetYaw();
        cam["pitch"] = m_scene.camera.GetPitch();
        cam["roll"]  = m_scene.camera.GetRoll();
        cam["fovY"]  = m_scene.camera.GetFovY();
        cam["mode"]  = m_scene.camera.GetMode() == CameraMode::FreeFly ? "freefly" : "orbit";
        cam["moveSpeed"] = m_scene.camera.GetMoveSpeed();
        root["camera"] = cam;

        {
            BlackHoleParams sp = TracedBody();
            if (m_flight.blendHeld)                  // flight mode holds the blend at 1: store the scene's own value
                sp.cameraVelocityBlend = m_flight.prevBlend;
            root["params"] = json::parse(Timeline::ParamsToJsonText(sp));
        }

        json r = json::object();
        // A running job forces Full; store the mode it will restore.
        r["mode"]               = static_cast<int>(RenderMode::Progressive);   // kept for old readers; not used on load
        r["fullQuality"]        = static_cast<int>(m_mode.fullQuality);
        r["progressiveQuality"] = static_cast<int>(m_live.sparse.GetQuality());
        r["exposureEV"]         = m_tile.GetExposureEV();
        r["bloom"]              = m_tile.GetBloomIntensity();
        r["analyticShadow"]     = m_tile.GetAnalyticMode();
        root["render"] = r;

        // Realtime post FX: part of how the scenario looks.
        root["livePost"] = PostToJson(m_post.livePostEnabled, m_post.settings);

        json sky = json::object();
        sky["layout"]   = static_cast<int>(m_skyUI.layout);
        sky["equirect"] = m_skyUI.equirectPath;
        sky["merged"]   = m_skyUI.mergedCubePath;
        json faces = json::array();
        for (const auto& f : m_skyUI.facePaths) faces.push_back(std::string(f));
        sky["faces"] = faces;
        root["sky"] = sky;

        root["timeline"] = m_timelineUi.path.data();
        root["mesh"]     = m_files.meshPath.data();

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
    const BlackHoleParams paramsBefore = TracedBody();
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

        BlackHoleParams p = TracedBody();
        if (!Timeline::ParamsFromJsonText(root["params"].dump(), p))
        {
            err = "bad params";
            return false;
        }
        p.cameraVel = DVec4(0.0);
        Timeline::ApplyInvariants(p);
        TracedBody() = p;
        m_player.sampleHasTelemetry = false;

        if (auto it = root.find("camera"); it != root.end() && it->is_object())
        {
            const json& c = *it;
            DVec3 pos = m_scene.camera.GetWorldPosition();
            if (c.contains("pos") && c["pos"].is_array() && c["pos"].size() == 3)
                pos = DVec3(c["pos"][0].get<double>(), c["pos"][1].get<double>(), c["pos"][2].get<double>());
            m_scene.camera.SetLook(pos, c.value("yaw", m_scene.camera.GetYaw()), c.value("pitch", m_scene.camera.GetPitch()),
                             c.value("roll", 0.0));
            m_scene.camera.SetFovY(c.value("fovY", m_scene.camera.GetFovY()));
            m_scene.camera.SetMoveSpeed(c.value("moveSpeed", m_scene.camera.GetMoveSpeed()));
            if (c.value("mode", std::string("orbit")) != "freefly")
                m_scene.camera.SwitchToOrbit();
        }
        RestartShipAt(m_scene.camera.GetWorldPosition() - p.center);

        if (auto it = root.find("livePost"); it != root.end() && it->is_object())
        {
            PostFromJson(*it, m_post.livePostEnabled, m_post.settings);
            m_live.livePostValid   = false;
            m_post.dirty       = true;
        }
        if (auto it = root.find("render"); it != root.end() && it->is_object())
        {
            const json& r = *it;
            m_mode.fullQuality    = static_cast<FullQuality>(std::clamp(r.value("fullQuality", static_cast<int>(m_mode.fullQuality)), 0, 1));
            m_live.sparse.SetQuality(static_cast<SparseRenderer::QualityPreset>(
                std::clamp(r.value("progressiveQuality", static_cast<int>(m_live.sparse.GetQuality())), 0, 3)));
            m_tile.SetExposureEV(r.value("exposureEV", m_tile.GetExposureEV()));
            m_tile.SetBloomIntensity(r.value("bloom", m_tile.GetBloomIntensity()));
            m_tile.SetAnalyticMode(r.value("analyticShadow", m_tile.GetAnalyticMode()));
        }

        if (auto it = root.find("timeline"); it != root.end() && it->is_string())
            CopyTo(m_timelineUi.path, it->get<std::string>());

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
                CopyTo(m_skyUI.equirectPath, eq);
                m_skyUI.layout = layout;
                ReloadSkyEquirect(eq);
            }
            else if (layout == SkyLayout::MergedCube && !mg.empty()
                     && (m_skyUI.layout != layout || mg != m_skyUI.mergedCubePath))
            {
                CopyTo(m_skyUI.mergedCubePath, mg);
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
                        CopyTo(m_skyUI.facePaths[i], faces[i]);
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
            if (!mesh.empty() && mesh != m_files.meshPath.data())
            {
                CopyTo(m_files.meshPath, mesh);
                LoadSceneMesh(mesh);
            }
        }

        m_live.sparse.Invalidate();
        m_tile.Restart();
        m_camMotion.havePrev = false;
        return true;
    }
    catch (const std::exception& e)
    {
        TracedBody() = paramsBefore;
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
    if (m_jobs.headless.kind == HeadlessRequest::Kind::None)
        m_menuBg = m_imgui->LoadTexture(kMenuImage);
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
    if (m_shell.ui == UiState::Startup || Scripted() || m_vr->IsActive())
        return;
    std::string err;
    if (!SaveScenario(kLastSession, err))
        LOG_WARN("Could not save the session: {}", err);
}

} // namespace bhr
