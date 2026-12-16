#include "Application.h"
#include "Assets/ExrWriter.h"
#include "BlackHole/UnitCosts.h"
#include "Renderer/BootProgress.h"
#include "Renderer/BootScreen.h"
#include "Assets/MeshBvh.h"
#include "Utils/Log.h"
#include "Utils/Env.h"
#include "Renderer/VkHelpers.h"
#include "AppUtil.h"

#include <nlohmann/json.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <thread>
#include <system_error>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#include <imgui.h>
#include "UI/BloomControls.h"
#include "UI/PostEffectControls.h"
#include "PostProcessCore/PostSettingsJson.h"
#include "UI/UiKit.h"
#include <nfd.h>

namespace bhr {

Application::Application(bool hiddenWindow)
    : m_window([hiddenWindow] {
        WindowCreateInfo info{1920, 1080, "BlackHole Renderer", true};
        info.visible = !hiddenWindow;
        double wh[2];
        if (EnvNumbers("BHR_SIZE", wh, 2) == 2)
        {
            info.width  = static_cast<uint32_t>(std::clamp(wh[0], 64.0, 7680.0));
            info.height = static_cast<uint32_t>(std::clamp(wh[1], 64.0, 4320.0));
        }
        return info;
    }())
{
}

Application::~Application()
{
    Shutdown();
}

void Application::Run()
{
    Init();
    EnvNumber("BHR_BG_DUTY", m_jobs.dutyCycle, 0.05, 1.0);
    if (m_jobs.headless.kind != HeadlessRequest::Kind::None)
        StartHeadlessJob();
    MainLoop();
}

void Application::Init()
{
    // Start-up pipeline builds are reported to the progress frame (a cold start only: shader
    // files newer than the saved pipeline cache). Begin before the renderer builds its own.
    boot::Begin("pipeline_cache.bin", "Shaders");
    // VR has to come up BEFORE Vulkan: the SteamVR compositor dictates instance
    // and device extensions. BHR_VR=1 (SteamVR) / BHR_VR=sim (simulated headset)
    // do the same as the --vr / --vr-sim switches.
    if (m_vrRequest == VRRequest::Off)
        if (const char* vrEnv = EnvString("BHR_VR"))
        {
            if (std::strcmp(vrEnv, "sim") == 0)      m_vrRequest = VRRequest::Simulated;
            else if (EnvFlag("BHR_VR"))              m_vrRequest = VRRequest::SteamVR;
        }

    Renderer::InitOptions rendererOptions;
    if (m_vrRequest != VRRequest::Off && m_vr.Init(m_vrRequest == VRRequest::Simulated))
    {
        rendererOptions.instanceExtensions = m_vr.GetInstanceExtensions();
        rendererOptions.deviceExtensions   = [this](VkPhysicalDevice pd) { return m_vr.GetDeviceExtensions(pd); };
        // The headset compositor paces the frame; also waiting on the desktop
        // monitor's refresh would throttle the headset to it.
        rendererOptions.vsync = false;
    }

    // Offscreen render size: a headless job's --size, or BHR_RENDER_SIZE=W,H. The
    // window then only shows a scaled preview and the progress overlay.
    {
        unsigned rw = m_jobs.headless.width, rh = m_jobs.headless.height;
        double wh[2];
        if (EnvString("BHR_RENDER_SIZE"))
        {
            const bool ok = EnvNumbers("BHR_RENDER_SIZE", wh, 2) == 2 && wh[0] >= 1.0 && wh[1] >= 1.0;
            rw = ok ? static_cast<unsigned>(std::min(wh[0], 1e6)) : 0u;
            rh = ok ? static_cast<unsigned>(std::min(wh[1], 1e6)) : 0u;
        }
        if (rw != 0 && rh != 0 && m_vrRequest == VRRequest::Off)
        {
            rendererOptions.renderExtent = {std::clamp(rw, 16u, 16384u), std::clamp(rh, 16u, 16384u)};
            LOG_INFO("Offscreen render at {}x{}", rendererOptions.renderExtent.width, rendererOptions.renderExtent.height);
        }
    }

    // Interactive sessions start in borderless full screen, BEFORE the renderer is built, so the
    // start-up screen is already full screen (F11 leaves it; BHR_WINDOWED=1 skips it).
    if (!Scripted() && !m_vr.IsActive() && !EnvFlag("BHR_WINDOWED"))
        ToggleFullscreen();
    // A window started by another program (a terminal, a script) is denied the foreground and
    // opens behind it. Stay on top while starting up, and take focus; cleared when Init is done.
    if (!Scripted() && !m_vr.IsActive())
    {
        glfwSetWindowAttrib(m_window.GetHandle(), GLFW_FLOATING, GLFW_TRUE);
        glfwFocusWindow(m_window.GetHandle());
        m_pacing.startOnTop = true;
    }

    // The start-up screen can draw as soon as the swapchain exists, before the first pipeline.
    if (!Scripted() && !m_vr.IsActive())
        rendererOptions.onReadyToPresent = [this] {
            boot::SetCallback([this](const boot::Step& step) { DrawBootFrame(step); });
        };
    m_renderer.Init(m_window, m_sky, rendererOptions);
    m_imgui.Init(m_window.GetHandle(), m_renderer);

    // Install our scroll callback, chaining to ImGui's (installed above) so the
    // UI still receives wheel events.
    // The GLFW user pointer belongs to Window (its resize callback casts it to Window*).
    // Pointing it at the Application made every resize write the new size into this
    // object instead, so the scroll callback finds the application through s_scrollApp.
    s_scrollApp = this;
    m_input.prevScrollCb = glfwSetScrollCallback(m_window.GetHandle(), &Application::ScrollCallback);

    m_blackHole.Init(m_renderer.GetAllocator());
    m_nearStars.Init(m_renderer.GetAllocator(), m_renderer.GetDevice());
    m_nearStarsOn = !EnvFlag("BHR_NO_NEAR_STARS");
    {
        double cap = 0.0;
        if (EnvNumber("BHR_FPS_CAP", cap, 0.0, 1000.0))
            m_pacing.fpsCap = static_cast<int>(cap);
    }
    m_renderer.SetSkyBlackHoleBuffer(m_blackHole.GetUBO(), BlackHoleRenderer::GetUBOSize());

    // The live view is blitted to an sRGB swapchain, which applies the display encode
    // itself (Tonemap.hlsl relies on the same thing). PostProcessSettings defaults to
    // gamma 2.2 because its other consumer, the PostProcessor CLI, writes files; in
    // the app that default double-encoded every graded frame (washed out until the
    // slider was dragged to 1 by hand).
    m_post.settings.gamma = 1.0f;
    InitSparseRenderer();
    InitTileRenderer();
    boot::End();
    if (m_pacing.startOnTop)
    {
        glfwSetWindowAttrib(m_window.GetHandle(), GLFW_FLOATING, GLFW_FALSE);   // keep the focus, drop the top-most
        m_pacing.startOnTop = false;
    }
    if (m_vr.IsActive())
        InitVR();
    InitLivePost();

    // BHR_SKY=texture|procedural picks the sky source at startup (headless A/B; the
    // "Procedural sky" checkbox does the same interactively).
    if (const char* skyEnv = EnvString("BHR_SKY"))
        m_blackHole.Params().skyProcedural = (std::strcmp(skyEnv, "texture") != 0);

    m_camera.SetDistance(50.0);
    m_camera.SetElevation(0.3);
    // Headless stress/A-B overrides: BHR_DIST=<camera distance in M>, BHR_SSAA=<max samples>.
    {
        auto& bp = m_blackHole.Params();
        double dist = 0.0;
        if (EnvNumber("BHR_DIST", dist, 0.01, 1e12)) m_camera.SetDistance(dist);
        EnvNumber("BHR_SSAA", bp.ssaaSamples, 1, 256);
        EnvNumber("BHR_DISKVIEW", bp.diskDebug, 0, 2);
        EnvNumber("BHR_MAXSTEPS", bp.maxSteps, 1, 1 << 20);
    }
    {
        auto& bp = m_blackHole.Params();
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
        auto& bp = m_blackHole.Params();
        EnvNumber("BHR_SKYEV", bp.skyExposureEV, -40.0, 10.0);
        EnvNumber("BHR_DISKTEMP", bp.diskPeakTempK, 100.0, 1e9);
        EnvNumber("BHR_DISKSCAT", bp.diskScattering, 0.0, 1.0);
        EnvNumber("BHR_DISKH", bp.diskThickness, 0.0, 0.3);
        EnvNumber("BHR_RINGGAIN", bp.photonRingGain, 1.0, 12.0);
    }

    {
        auto ext = m_renderer.GetRenderExtent();
        m_post.cpu.Init(ext.width, ext.height);
    }

    // Headless: BHR_MESH=<path> imports a model as the scene object (placement via BHR_OBJECT).
    if (const char* meshEnv = EnvString("BHR_MESH")) LoadSceneMesh(meshEnv);

    // The start-up screen shows unless something asked for an immediate render:
    // headless jobs, VR, the BHR_SHOT auto-capture, or BHR_NOSTARTUP=1 / --no-startup.
    if (Scripted() || m_vr.IsActive() || m_skipStartup || EnvFlag("BHR_NOSTARTUP"))
        m_shell.ui = UiState::Fly;
    InitScenarios();
    m_binds.Load();
    LoadSettings();
    if (m_vr.IsActive())
        ApplyVREnvOverrides();   // a launch-time BHR_VR_* value beats the saved one
    else
        EnvFlag("BHR_VR_POST", m_post.livePostEnabled);   // the same switch for the desktop GPU post FX
    // Interactive desktop sessions start in flight mode (keys and mouse are thrusters). Scripted
    // runs and VR keep the plain camera.
    if (!Scripted() && !m_vr.IsActive())
    {
        SetFlightMode(true);
        m_hud.toast.clear();          // no "flight mode on" over the start-up screen
    }
    // Look-dev / test hook: BHR_UI=startup|fly|menu forces the GUI state at launch.
    if (const char* ui = EnvString("BHR_UI"))
    {
        if (std::strcmp(ui, "menu") == 0)         { m_shell.ui = UiState::Menu; m_panel.anim = 1.0f; }
        else if (std::strcmp(ui, "fly") == 0)     m_shell.ui = UiState::Fly;
        else if (std::strcmp(ui, "startup") == 0) m_shell.ui = UiState::Startup;
    }

    LOG_INFO("Application initialized");
}

// One frame of the start-up progress screen, drawn between pipeline builds on a cold start.
// It is a console-style panel drawn on the CPU (BootScreen), not ImGui: nothing here needs a
// pipeline, so it works while the driver is still compiling them.
void Application::DrawBootFrame(const boot::Step& step)
{
    static boot::ScreenState state;
    glfwPollEvents();                          // keep the window answering while the driver compiles
    state.lines.push_back(std::filesystem::path(step.what).stem().string());
    state.done     = step.done;
    state.expected = std::max(step.expected, 1);
    state.before   = step.before;
    state.share    = step.share;
    const bool shown = m_renderer.PresentCpuFrame([](std::vector<uint32_t>& px, uint32_t w, uint32_t h) {
        boot::DrawScreen(px, w, h, state);
    });
    static int calls = 0;
    if (calls++ < 2)
        LOG_INFO("Boot frame {}: {} ({} / {}, {})", calls, shown ? "presented" : "no frame", step.done, step.expected, step.what);
}

void Application::InitSparseRenderer()
{
    // The progressive preview traces in float32 (like VR); only the final tile
    // render is float64. BHR_PREVIEW_FP64=1 puts the preview back on float64.
    bool fp64 = !m_live.previewSinglePrecision;
    if (EnvFlag("BHR_PREVIEW_FP64", fp64))
        m_live.previewSinglePrecision = !fp64;
    m_live.sparse.Init(MakeSparseInfo(m_renderer.GetRenderExtent(), m_renderer.GetStorageImage(),
                                 m_renderer.GetStorageImageView()));
}

void Application::InitTileRenderer()
{
    m_tile.Init(MakeTileInfo(m_renderer.GetRenderExtent()));
}

void Application::HandleResize(bool sceneChanged)
{
    m_live.skyOnlyDrawn = false;             // the shared target was recreated
    const VkExtent2D ext     = m_renderer.GetRenderExtent();
    const VkExtent2D tileExt = m_tile.GetExtent();
    const bool sameSize = ext.width == tileExt.width && ext.height == tileExt.height;

    // A resize reloads the preview tracer at full size (the unloaded tier re-applies).
    const SparseRenderer::InitInfo sinfo =
        MakeSparseInfo(ext, m_renderer.GetStorageImage(), m_renderer.GetStorageImageView());
    m_tracerUnloaded = false;

    const TileRenderer::InitInfo tinfo = MakeTileInfo(ext);

    if (!sceneChanged && sameSize)
    {
        // The swapchain was recreated at the SAME size (minimize/restore,
        // display change). Keep the traced frame: only re-point the composite at
        // the new output image. Camera history is kept, so nothing restarts.
        m_tile.RebindOutput(tinfo);
        m_live.sparse.Resize(sinfo);
        m_post.dirty = true;
        InitLivePost();
        if (m_vr.IsActive())
            RefreshVRRenderers();
        LOG_INFO("Swapchain recreated at the same size ({}x{}): kept the traced frame", ext.width, ext.height);
        return;
    }

    m_live.sparse.Resize(sinfo);
    m_tile.Resize(tinfo);
    m_post.cpu.Resize(ext.width, ext.height);
    m_post.dirty = true;
    InitLivePost();
    // Every caller of HandleResize has the device idle and may have replaced the
    // sky / mesh buffers, so the per-eye VR renderers need the same rewrite.
    if (m_vr.IsActive())
        RefreshVRRenderers();
    m_camMotion.havePrev = false;
}

namespace {
std::string OpenImageFileDialog() { return FileDialog("Images", "png,jpg,jpeg,hdr,exr"); }
std::string OpenMeshFileDialog()  { return FileDialog("3D models", "obj,gltf,glb"); }
} // namespace

std::string Application::LoadSceneMesh(const std::string& pathIn)
{
    const std::string path = TrimPath(pathIn);
    try
    {
        const std::vector<Vec3> tris = mesh::LoadMeshTriangles(path);
        const mesh::MeshBvh bvh = mesh::BuildBvh(tris);

        vkDeviceWaitIdle(m_renderer.GetDevice());        // the old buffers may still be in flight
        m_blackHole.SetMesh(m_renderer.GetAllocator(), bvh);
        auto& p = m_blackHole.Params();
        p.objEnabled = true;
        p.objShape   = 4;
        HandleResize();                                   // rewrites the descriptors onto the new buffers
        m_live.sparse.Invalidate();
        m_tile.Restart();

        LOG_INFO("Scene mesh loaded: {} ({} triangles, {} BVH nodes, depth {})",
                 path, bvh.tris.size(), bvh.nodes.size(), bvh.maxDepth);
        m_files.meshStatus = std::to_string(bvh.tris.size()) + " triangles, " + std::to_string(bvh.nodes.size()) + " BVH nodes";
        return "";
    }
    catch (const std::exception& e)
    {
        LOG_INFO("Scene mesh load FAILED ({}): {}", path, e.what());
        m_files.meshStatus = std::string("FAILED: ") + e.what();
        return e.what();
    }
}

// Every sky change goes through here: wait for the GPU to finish with the old cubemap,
// build the new one with `load` (the procedural sky when it is empty), fall back to the
// procedural sky if loading throws, and re-point every renderer at the result. A loaded
// texture switches the per-ray procedural sky off: it is what the user asked to see.
bool Application::ReloadSky(const std::function<void()>& load, const std::string& what)
{
    VkDevice device = m_renderer.GetDevice();
    vkDeviceWaitIdle(device); // GPU must be done with the old cubemap before Shutdown frees it
    m_sky.Shutdown(device, m_renderer.GetAllocator());
    auto initProcedural = [&] {
        // The generated sky is the physical starfield, drawn per ray: the cubemap is a stub.
        m_sky.Init(device, m_renderer.GetAllocator(), m_renderer.GetGraphicsQueue(), m_renderer.GetQueueFamily(),
                   SkyRenderer::kStubFaceSize);
    };

    bool ok = true;
    try
    {
        if (load) load(); else initProcedural();
        m_skyUI.lastError.clear();
        m_blackHole.Params().skyProcedural = !load;
    }
    catch (const std::exception& e)
    {
        ok = false;
        m_skyUI.lastError = e.what();
        LOG_INFO("Sky load FAILED ({}): {}", what, e.what());
        initProcedural();   // leave the renderer with a working sky, not a torn-down one
    }

    m_renderer.RefreshSkyDescriptor(m_sky);
    HandleResize(); // refreshes SparseRenderer/TileRenderer's sky descriptors too
    return ok;
}

void Application::ReloadSkyProcedural()
{
    ReloadSky(nullptr, "procedural");
}

void Application::ReloadSkyEquirect(const std::string& pathIn)
{
    const std::string path = TrimPath(pathIn);
    if (ReloadSky([&] { m_sky.InitFromFile(m_renderer.GetDevice(), m_renderer.GetAllocator(),
                                           m_renderer.GetGraphicsQueue(), m_renderer.GetQueueFamily(), path); },
                  path))
        PushRecent(m_skyUI.recentEquirect, path);
}

void Application::ReloadSkyCubeFaces(const std::array<std::string, 6>& facePathsIn)
{
    std::array<std::string, 6> facePaths;
    for (size_t i = 0; i < facePaths.size(); ++i)
        facePaths[i] = TrimPath(facePathsIn[i]);
    if (ReloadSky([&] { m_sky.InitFromCubeFaces(m_renderer.GetDevice(), m_renderer.GetAllocator(),
                                                m_renderer.GetGraphicsQueue(), m_renderer.GetQueueFamily(), facePaths); },
                  "6-face"))
        PushRecent(m_skyUI.recentCubeFaces, facePaths);
}

void Application::ReloadSkyMergedCube(const std::string& pathIn)
{
    const std::string path = TrimPath(pathIn);
    if (ReloadSky([&] { m_sky.InitFromMergedCube(m_renderer.GetDevice(), m_renderer.GetAllocator(),
                                                 m_renderer.GetGraphicsQueue(), m_renderer.GetQueueFamily(), path); },
                  path))
        PushRecent(m_skyUI.recentMerged, path);
}

// A single-file sky source: path field, Browse (loads at once), Load, and the recent list.
void Application::DrawSkyFileRow(char* buf, size_t bufSize, const std::vector<std::string>& recent, const char* hint,
                                 void (Application::*reload)(const std::string&))
{
    std::string pick;   // loaded after the widgets: a load reorders `recent`
    ImGui::InputText("Path", buf, bufSize);
    ImGui::SameLine();
    if (ImGui::Button("Browse..."))
        pick = OpenImageFileDialog();
    ImGui::TextDisabled("%s", hint);

    if (ImGui::Button("Load") && buf[0] != '\0')
        pick = buf;

    if (!recent.empty())
    {
        ImGui::SameLine();
        if (ImGui::BeginCombo("##Recent", "Recent..."))
        {
            for (const auto& p : recent)
                if (ImGui::Selectable(p.c_str()))
                    pick = p;
            ImGui::EndCombo();
        }
    }
    if (!pick.empty())
    {
        std::snprintf(buf, bufSize, "%s", pick.c_str());
        (this->*reload)(pick);
    }
}

void Application::DrawSkyPanel()
{
    const char* layouts[] = {"Generated (physical stars)", "Equirectangular", "6-Face Cubemap", "Merged Cubemap"};
    int layoutIdx = static_cast<int>(m_skyUI.layout);
    if (ImGui::Combo("Layout", &layoutIdx, layouts, IM_ARRAYSIZE(layouts)))
        m_skyUI.layout = static_cast<SkyLayout>(layoutIdx);

    if (m_skyUI.layout == SkyLayout::Procedural)
    {
        ImGui::TextWrapped("The physical starfield, generated as you go: no file needed.");
    }
    else if (m_skyUI.layout == SkyLayout::Equirectangular)
    {
        DrawSkyFileRow(m_skyUI.equirectPath, sizeof(m_skyUI.equirectPath), m_skyUI.recentEquirect,
                       "hdr / jpg / png / exr", &Application::ReloadSkyEquirect);
    }
    else if (m_skyUI.layout == SkyLayout::CubeFaces)
    {
        static const char* kFaceLabels[6] = {
            "+X (right)", "-X (left)", "+Y (up)", "-Y (down)", "+Z (front)", "-Z (back)"
        };
        for (int i = 0; i < 6; i++)
        {
            ImGui::InputText(kFaceLabels[i], m_skyUI.facePaths[i], sizeof(m_skyUI.facePaths[i]));
            ImGui::SameLine();
            ImGui::PushID(i);
            if (ImGui::Button("..."))
            {
                std::string f = OpenImageFileDialog();
                if (!f.empty())
                    std::strncpy(m_skyUI.facePaths[i], f.c_str(), sizeof(m_skyUI.facePaths[i]) - 1);
            }
            ImGui::PopID();
        }

        if (ImGui::Button("Load"))
        {
            std::array<std::string, 6> paths;
            bool allFilled = true;
            for (int i = 0; i < 6; i++)
            {
                paths[i] = m_skyUI.facePaths[i];
                if (paths[i].empty())
                    allFilled = false;
            }
            if (allFilled)
                ReloadSkyCubeFaces(paths);
            else
                m_skyUI.lastError = "All 6 face paths must be filled in.";
        }

        if (!m_skyUI.recentCubeFaces.empty())
        {
            ImGui::SameLine();
            if (ImGui::BeginCombo("##RecentCubeFaces", "Recent..."))
            {
                for (size_t s = 0; s < m_skyUI.recentCubeFaces.size(); s++)
                {
                    const std::string label = "Set " + std::to_string(s + 1) + ": " + m_skyUI.recentCubeFaces[s][0];
                    if (ImGui::Selectable(label.c_str()))
                    {
                        for (int i = 0; i < 6; i++)
                            std::strncpy(m_skyUI.facePaths[i], m_skyUI.recentCubeFaces[s][i].c_str(),
                                        sizeof(m_skyUI.facePaths[i]) - 1);
                        ReloadSkyCubeFaces(m_skyUI.recentCubeFaces[s]);
                    }
                }
                ImGui::EndCombo();
            }
        }
    }
    else // SkyLayout::MergedCube
    {
        DrawSkyFileRow(m_skyUI.mergedCubePath, sizeof(m_skyUI.mergedCubePath), m_skyUI.recentMerged,
                       "single image; layout auto-detected: cross 4:3 / 3:4, strip 6:1 / 1:6, grid 3:2 / 2:3",
                       &Application::ReloadSkyMergedCube);
    }

    if (!m_skyUI.lastError.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.35f, 0.35f, 1.0f));
        ImGui::TextWrapped("Load failed: %s", m_skyUI.lastError.c_str());
        ImGui::PopStyleColor();
    }
}

void Application::DrawPostProcessPanel()
{
    ImGui::TextWrapped("Grades the converged frame with the shared PostProcessCore "
        "(same code as the offline PostProcessor / EXR). CPU path: re-grades once "
        "per convergence in the Normal view; while moving, the live GPU tonemap shows.");
    ImGui::Separator();

    bool ch = false;
    ch |= ImGui::Checkbox("Enable CPU post-process", &m_post.cpuEnabled);
    ImGui::BeginDisabled(!m_post.cpuEnabled);
    ch |= DrawPostSettingsControls();
    ImGui::EndDisabled();
    if (ch) m_post.dirty = true;
}

bool Application::DrawPostSettingsControls()
{
    bool ch = false;
    auto& s = m_post.settings;

    const char* tonemaps[] = {"None", "Reinhard", "ACES", "AgX"};
    int tm = static_cast<int>(s.tonemap);
    if (ImGui::Combo("Tonemap", &tm, tonemaps, IM_ARRAYSIZE(tonemaps)))
    { s.tonemap = static_cast<post::TonemapOperator>(tm); ch = true; }
    ch |= ImGui::SliderFloat("Exposure EV", &s.exposureEV, -4.0f, 4.0f);
    ch |= ImGui::SliderFloat("Extra gamma", &s.gamma,      1.0f, 3.0f);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("1.0 is correct: the sRGB swapchain already applies the display curve. Anything above 1 is a deliberate lift on top of it.");

    ImGui::SeparatorText("Bloom");
    ch |= ui::BloomControls(s);
    ImGui::SeparatorText("Lens");
    ch |= ui::LensDirtControls(s);

    ImGui::SeparatorText("Lens flare (physically-based)");
    ch |= ImGui::Checkbox   ("Flare",           &s.flareEnable);
    ch |= ImGui::SliderFloat("Flare intensity", &s.flareIntensity, 0.0f, 1.0f);

    ImGui::TextDisabled("Aperture (iris)");
    ch |= ImGui::SliderInt  ("Blades",          &s.apertureBlades,    0,   16);
    ch |= ImGui::SliderFloat("Rotation",        &s.apertureRotation, -3.1416f, 3.1416f);
    ch |= ImGui::SliderFloat("Roundness",       &s.apertureRoundness, 0.0f, 1.0f);
    ch |= ImGui::SliderFloat("Blade curvature", &s.apertureCurvature, 0.0f, 1.0f);

    ImGui::TextDisabled("Diffraction starburst");
    ch |= ImGui::Checkbox   ("Diffraction",     &s.diffractionEnable);
    ch |= ImGui::SliderFloat("Streak size",     &s.diffractionScale,    0.05f, 1.5f);
    ch |= ImGui::SliderFloat("Streak strength", &s.diffractionStrength, 0.0f, 4.0f);

    ImGui::TextDisabled("Ghosts");
    ch |= ImGui::Checkbox   ("Ghosts",          &s.ghostsEnable);
    ch |= ui::GhostSourceControl(s);
    ch |= ImGui::SliderFloat("Ghost strength",  &s.ghostStrength,   0.0f, 2.0f);
    ch |= ImGui::SliderFloat("Coating tint",    &s.ghostDispersion, 0.0f, 2.0f);
    ch |= ImGui::SliderFloat("Anamorphic streak", &s.anamorphicStreak, 0.0f, 4.0f);
    ch |= ImGui::SliderFloat("Streak length",   &s.streakLength,    0.05f, 2.0f);

    ImGui::TextDisabled("Light sources");
    ch |= ImGui::Checkbox   ("Auto point sources", &s.autoSourcesEnable);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off: flares come only from the explicit point lights. On: also detect unresolved (<=2 px) point sources; extended light never flares.");
    ch |= ImGui::SliderFloat("Source threshold",&s.sourceThreshold, 0.0f, 20.0f);
    ch |= ImGui::SliderInt  ("Auto sources",    &s.maxAutoSources,  0, post::kMaxFlareEmitters);
    // Explicit point lights: add the current brightest cluster, or position by hand.
    ui::Readout("Point lights: %d", s.flareLightCount);
    ImGui::SameLine();
    if (ImGui::SmallButton("Add at center") && s.flareLightCount < post::kMaxFlareLights)
    {
        int i = s.flareLightCount++;
        s.flareLightUV[i]    = Vec2(0.5f, 0.5f);
        s.flareLightColor[i] = Vec3(10.0f);
        ch = true;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear") && s.flareLightCount > 0) { s.flareLightCount = 0; ch = true; }
    for (int i = 0; i < s.flareLightCount; ++i)
    {
        ImGui::PushID(i);
        ch |= ImGui::SliderFloat2("uv",  &s.flareLightUV[i].x, 0.0f, 1.0f);
        ch |= ImGui::ColorEdit3  ("col", &s.flareLightColor[i].x,
                                  ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float);
        ImGui::PopID();
    }

    ImGui::SeparatorText("Film grain");
    ch |= ImGui::Checkbox   ("Grain",          &s.grainEnable);
    ch |= ImGui::SliderFloat("Strength",       &s.grainStrength, 0.0f, 0.3f);
    ch |= ImGui::SliderFloat("Clump",          &s.grainClump,    1.0f, 4.0f);
    ch |= ImGui::SliderFloat("Grain chroma",   &s.grainChroma,   0.0f, 1.0f);

    ImGui::SeparatorText("Camera");
    ch |= ui::CameraRealismControls(s);

    // Effect system: every effect as enable + max + response to the drivers, the
    // one-time events, and the drivers themselves.
    if (ImGui::CollapsingHeader("Effects and drivers", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ch |= ui::PostEffectsControls(s, &m_post.frameIn);
        ch |= ui::PostEventsControls(s, &m_post.frameIn);
        ch |= ui::PostDriversControls(m_post.manualDrivers, m_post.manualOverride, CurrentTelemetry() != nullptr,
                                      &m_post.frameIn, s.driverMapping);
    }
    // The cos^4 falloff follows this camera's lens.
    const float fovDeg = static_cast<float>(m_camera.GetFovY() * 180.0 / PI);
    if (s.vignette > 0.0f && std::fabs(s.vignetteFovYDeg - fovDeg) > 1e-3f)
    {
        s.vignetteFovYDeg = fovDeg;
        ch = true;
    }
    if (ch)
    {
        m_post.dirty = true;
        m_live.livePostValid = false;
    }
    return ch;
}

double Application::FarFeatureRadius() const
{
    const BlackHoleParams& bp = m_blackHole.Params();
    double r = 0.0;
    if (bp.diskEnabled) r = std::max(r, static_cast<double>(bp.diskOuterRadius));
    if (bp.starEnabled) r = std::max(r, (bp.starDistanceM + 4.0) * bp.mass);
    if (bp.objEnabled)  r = std::max(r, (bp.objDistanceM + 4.0 * bp.objHalfSizeM) * bp.mass);
    return r;
}

void Application::UpdateFarTier(double fovY, uint32_t heightPx, double aspect)
{
    const BlackHoleParams& bp = m_blackHole.Params();
    FarTierInput in;
    in.mass        = bp.mass;
    in.rel         = m_camera.GetWorldPosition() - bp.center;
    in.forward     = m_camera.GetForward();
    in.fovY        = fovY;
    in.heightPx    = heightPx;
    in.aspect      = aspect;
    in.tolerancePx = m_mode.farPixels;
    in.featureRadius = std::max(in.featureRadius, FarFeatureRadius());
    m_far = EvalFarTier(in, m_far);
}

SparseRenderer::InitInfo Application::MakeSparseInfo(VkExtent2D extent, VkImage out, VkImageView outView)
{
    SparseRenderer::InitInfo info{};
    info.device               = m_renderer.GetDevice();
    info.physicalDevice       = m_renderer.GetPhysicalDevice();
    info.allocator            = m_renderer.GetAllocator();
    info.descriptorAllocator  = &m_renderer.GetDescriptorAllocator();
    info.pipelineCache        = &m_renderer.GetPipelineCache();
    info.extent               = extent;
    info.outputImage          = out;
    info.outputImageView      = outView;
    info.blackHoleRenderer    = &m_blackHole;
    info.skyRenderer          = &m_sky;
    info.singlePrecision      = m_live.previewSinglePrecision;
    return info;
}

TileRenderer::InitInfo Application::MakeTileInfo(VkExtent2D extent)
{
    TileRenderer::InitInfo info{};
    info.device               = m_renderer.GetDevice();
    info.physicalDevice       = m_renderer.GetPhysicalDevice();
    info.allocator            = m_renderer.GetAllocator();
    info.descriptorAllocator  = &m_renderer.GetDescriptorAllocator();
    info.pipelineCache        = &m_renderer.GetPipelineCache();
    info.extent               = extent;
    info.outputImage          = m_renderer.GetStorageImage();
    info.outputImageView      = m_renderer.GetStorageImageView();
    info.blackHoleRenderer    = &m_blackHole;
    info.skyRenderer          = &m_sky;
    return info;
}

void Application::SetTracerUnloaded(bool unloaded)
{
    if (unloaded == m_tracerUnloaded)
        return;
    vkDeviceWaitIdle(m_renderer.GetDevice());
    const VkExtent2D ext = unloaded ? VkExtent2D{1u, 1u} : m_renderer.GetRenderExtent();
    m_live.sparse.Resize(MakeSparseInfo(ext, m_renderer.GetStorageImage(), m_renderer.GetStorageImageView()));
    if (m_farProbeReady)
    {
        // The probe goes too; it is rebuilt on the next probe.
        m_farProbe.Shutdown(m_renderer.GetDevice(), m_renderer.GetAllocator());
        m_farProbeHdr.Destroy(m_renderer.GetAllocator(), m_renderer.GetDevice());
        m_farProbeReady = false;
    }
    m_tracerUnloaded = unloaded;
    LOG_INFO("Far tier: preview tracer {}", unloaded ? "unloaded (targets freed)" : "reloaded");
}

void Application::UpdateFarPoint(double fovY, uint32_t heightPx)
{
    const BlackHoleParams& bp = m_blackHole.Params();
    const DVec3  rel    = m_camera.GetWorldPosition() - bp.center;      // hole -> camera
    const double d      = glm::length(rel);
    const double reach  = FarFeatureRadius() + 4.0 * bp.mass;
    const double sigma  = 0.5 * fovY / std::max(heightPx, 1u);         // half a pixel
    if (reach <= 4.0 * bp.mass || d <= 2.0 * reach)
    {
        m_renderer.SetSkyPoint(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    // Re-measure when the parameters or the viewing angle changed (at most 4 times a
    // second); in between only the distance changes, and the flux of an unresolved
    // source simply falls as 1/d^2.
    GpuBlackHole bh = ToGpu(bp);
    bh.camVel = Vec4(0.0f);
    const DVec3 dir     = rel / d;
    const bool  changed = m_farFluxDist <= 0.0 || std::memcmp(&bh, &m_farFluxBh, sizeof(bh)) != 0 ||
                          glm::dot(dir, m_farFluxDir) < std::cos(glm::radians(1.0));
    const double now = glfwGetTime();
    if (changed && now - m_farFluxTime >= 0.25)
    {
        constexpr uint32_t kProbe = 32;
        VkDevice     device    = m_renderer.GetDevice();
        VmaAllocator allocator = m_renderer.GetAllocator();
        if (!m_farProbeReady)
        {
            m_farProbeHdr.Create(allocator, device, kProbe, kProbe, VK_FORMAT_R16G16B16A16_SFLOAT,
                                 VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            m_farProbe.Init(MakeSparseInfo({kProbe, kProbe}, m_farProbeHdr.GetImage(), m_farProbeHdr.GetView()));
            m_farProbe.SetFixedDensity(1.0f);
            m_farProbeReady = true;
        }
        m_farProbe.SetWeakFieldImpact(-1.0f);
        m_farProbe.SetPreviewSteps(static_cast<uint32_t>(std::clamp(m_live.previewSteps, 16, 4096)));

        // Frame the hole region with a margin; the border pixels are sky. The probe
        // looks from at most 10^4 M along the same line of sight: an unresolved source
        // dims exactly as 1/d^2 beyond that, and the single-precision tracer cannot
        // start a ray 10^7 M out (positions there resolve to a few M).
        const double     dProbe = std::min(d, 1.0e4 * bp.mass);
        const DVec3      eye    = bp.center + dir * dProbe;
        const double     fov    = 2.0 * std::atan(1.4 * reach / dProbe);
        const CameraData cam    = LookAtCameraData(eye, bp.center, fov, 1.0,
                                                   m_camera.GetNearPlane(), std::max(2.0 * dProbe, 1.0),
                                                   Vec2(static_cast<float>(kProbe), static_cast<float>(kProbe)));
        const std::vector<uint16_t> px = m_renderer.RenderAndReadbackRGBA16F(
            m_farProbeHdr.GetImage(), kProbe, kProbe, [&](VkCommandBuffer cmd) {
                // The probe sits 10^4 M out: the ship's 4-velocity (aberration, Doppler) belongs
                // to the ship, not to this camera, and is cleared like in the change test above.
                BlackHoleParams probeBp = bp;
                probeBp.cameraVel = DVec4(0.0);
                m_blackHole.Record(cmd, probeBp);
                m_farProbe.Render(cmd, cam, /*cameraMoved=*/true);
            });
        if (px.size() == static_cast<size_t>(kProbe) * kProbe * 4)
        {
            auto at = [&](uint32_t x, uint32_t y, int c) {
                return static_cast<double>(glm::unpackHalf1x16(px[(y * kProbe + x) * 4 + c]));
            };
            // Sky level: the median of the border ring, per channel.
            DVec3 sky(0.0);
            for (int c = 0; c < 3; ++c)
            {
                std::vector<double> ring;
                for (uint32_t i = 0; i < kProbe; ++i)
                {
                    ring.push_back(at(i, 0, c));          ring.push_back(at(i, kProbe - 1, c));
                    ring.push_back(at(0, i, c));          ring.push_back(at(kProbe - 1, i, c));
                }
                std::nth_element(ring.begin(), ring.begin() + ring.size() / 2, ring.end());
                sky[c] = ring[ring.size() / 2];
            }
            // Flux = sum of the excess radiance times each pixel's solid angle.
            const double pixAngle = 2.0 * std::tan(0.5 * fov) / kProbe;
            DVec3 flux(0.0);
            for (uint32_t y = 0; y < kProbe; ++y)
                for (uint32_t x = 0; x < kProbe; ++x)
                {
                    // Off-axis pixels of a flat image plane subtend less: cos^3.
                    const double tx = ((x + 0.5) / kProbe * 2.0 - 1.0) * std::tan(0.5 * fov);
                    const double ty = ((y + 0.5) / kProbe * 2.0 - 1.0) * std::tan(0.5 * fov);
                    const double c3 = std::pow(1.0 + tx * tx + ty * ty, -1.5);
                    for (int c = 0; c < 3; ++c)
                    {
                        const double v = at(x, y, c);
                        if (std::isfinite(v))
                            flux[c] += std::max(v - sky[c], 0.0) * pixAngle * pixAngle * c3;
                    }
                }
            static const bool farLog = EnvFlag("BHR_FAR_LOG");
            if (farLog)
                LOG_INFO("Far point: probe at {:.4g} M, flux ({:.4g}, {:.4g}, {:.4g}) rad*sr, sky ({:.3g}, {:.3g}, {:.3g})",
                         dProbe / bp.mass, flux.x, flux.y, flux.z, sky.x, sky.y, sky.z);
            m_farFlux     = flux;
            m_farFluxDist = dProbe;
            m_farFluxDir  = dir;
            m_farFluxBh   = bh;
        }
        m_farFluxTime = now;
    }

    if (m_farFluxDist <= 0.0)
    {
        m_renderer.SetSkyPoint(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    const double  k = (m_farFluxDist / d) * (m_farFluxDist / d);
    m_renderer.SetSkyPoint(static_cast<float>(m_farFlux.x * k), static_cast<float>(m_farFlux.y * k),
                           static_cast<float>(m_farFlux.z * k), static_cast<float>(sigma));
}

RenderMode Application::EffectiveMode() const
{
    if (m_mode.renderMode != RenderMode::Progressive)
        return m_mode.renderMode;
    // The realtime preview, unless a quick render of the resting view was asked
    // for (key) or is due (opt-in idle refine). Not in VR.
    if (m_vr.IsActive() || m_shell.ui == UiState::Render)
        return RenderMode::Progressive;
    // Too far for the hole to change the picture: the sky-only pass (it computes the physical
    // starfield per ray itself, and reads the baked cubemap otherwise).
    if (m_mode.farCull && m_far.tier > 0 && !JobActive())
        return RenderMode::SkyOnly;
    if (m_mode.quickFull)
        return RenderMode::Full;
    if (m_mode.idleRefine && glfwGetTime() - m_mode.lastChangeTime >= static_cast<double>(m_mode.idleRefineDelay))
        return RenderMode::Full;
    return RenderMode::Progressive;
}

// The parameter block embedded in every saved EXR.
std::string Application::BuildScreenshotMetadata() const
{
    return MetadataJson().dump(2);
}

nlohmann::json Application::MetadataJson() const
{
    const auto& p   = m_blackHole.Params();
    const DVec3 pos = m_camera.GetWorldPosition();
    const DVec3 fwd = m_camera.GetForward();
    const DQuat q   = m_camera.GetOrientation();

    nlohmann::json j = {
        {"renderer",   "BlackHole Renderer"},
        {"exposureEV", m_tile.GetExposureEV()},
        {"bloom",      m_tile.GetBloomIntensity()},
        {"blackHole", {
            {"mass",            p.mass},
            {"spin",            p.spin},
            {"spinPerMass",     p.mass != 0.0 ? p.spin / p.mass : 0.0},
            {"influenceMul",    p.influenceMul},
            {"influenceRadius", p.InfluenceRadius()},
            {"stepSize",        p.stepSize},
            {"maxSteps",        p.maxSteps},
            {"ssaa",            p.ssaaSamples},
            {"diskEnabled",     p.diskEnabled},
            {"diskInner",       p.diskInnerRadius},
            {"diskOuter",       p.diskOuterRadius},
            {"photonRingGain",  p.photonRingGain},
            {"diskThickness",   p.diskThickness},
            {"diskScattering",  p.diskScattering},
            {"cameraHover",     p.cameraHover},
            {"cameraVelocityBlend", p.cameraVelocityBlend},
            // Blend actually applied (0 when there is no 4-velocity for this pose).
            {"cameraVelocityApplied", ToGpu(p).diskLook3.z},
            {"horizon",         p.OuterHorizon()},
            {"isco",            p.IscoRadius()},
        }},
        {"camera", {
            {"position", {pos.x, pos.y, pos.z}},
            {"forward",  {fwd.x, fwd.y, fwd.z}},
            {"orientation", {{"w", q.w}, {"x", q.x}, {"y", q.y}, {"z", q.z}}},
        }},
    };
    {
        // World-space camera basis (view-matrix rows) + vertical FOV: enough for a post step to
        // project a world direction d to the screen: x_ndc = (d.right / d.forward) / (tan(fovY/2) * aspect),
        // y_ndc = (d.up / d.forward) / tan(fovY/2), aspect = width / height of the image.
        const DMat4 invV = glm::inverse(m_camera.GetViewMatrix());
        const DVec3 right = DVec3(invV[0]), up = DVec3(invV[1]), viewFwd = -DVec3(invV[2]);
        auto& c = j["camera"];
        c["basisForward"] = {viewFwd.x, viewFwd.y, viewFwd.z};
        c["basisRight"]   = {right.x, right.y, right.z};
        c["basisUp"]      = {up.x, up.y, up.z};
        c["fovY"]         = m_camera.GetFovY();   // radians, vertical
        c["fovYDeg"]      = m_camera.GetFovY() * 180.0 / PI;
    }
    if (const TimelineTelemetry* tm = CurrentTelemetry())
    {
        // The timeline file's own telemetry block, plus the sample time.
        nlohmann::json t = TelemetryToJson(*tm);
        t["time"] = m_player.sampleTime;
        j["telemetry"] = std::move(t);
    }
    if (m_timeline.subject.valid)
        j["subject"] = SubjectToJson(m_timeline.subject);
    return j;
}

// A finished trace: read every channel's RAW data straight off the tile buffers and pack
// them into ONE multi-layer EXR. Used by render jobs, render mode's Save and the headless
// BHR_SHOT capture when BHR_SHOT_RAW is set.
bool Application::WriteCaptureExr(const std::string& path, const std::string& metadata)
{
    const auto     ext = m_renderer.GetRenderExtent();
    const uint32_t w = ext.width, h = ext.height;

    // Buffers must outlive WriteMultiLayerExr (layers hold raw pointers into them).
    // Every channel is copied in one submission with one wait (was one per channel).
    const size_t px = static_cast<size_t>(w) * h;
    std::vector<uint16_t> color(px * 4);
    std::vector<Renderer::ImageReadback> reads = {
        { m_tile.GetHdrColorImage(), 8, color.data() } };
#if !defined(BHR_NO_DEBUG_LAYERS)
    // Aux/debug channels in their native formats (raw, not the heatmap views).
    std::vector<uint32_t> hitMask(px), stepCount(px), closestR(px) /* float bits */, ssaaCount(px);
    std::vector<uint16_t> escapeDir(px * 4);
    reads.push_back({ m_tile.GetHitMaskImage(),   4, hitMask.data() });
    reads.push_back({ m_tile.GetStepCountImage(), 4, stepCount.data() });
    reads.push_back({ m_tile.GetClosestRImage(),  4, closestR.data() });
    reads.push_back({ m_tile.GetSsaaCountImage(), 4, ssaaCount.data() });
    reads.push_back({ m_tile.GetEscapeDirImage(), 8, escapeDir.data() });
#endif
    const auto tRead = std::chrono::steady_clock::now();
    if (!m_renderer.ReadbackImages(w, h, reads))   // the GPU readback failed (device lost)
        return false;
    const auto tSave = std::chrono::steady_clock::now();
    m_jobs.lastReadbackMs = std::chrono::duration<double, std::milli>(tSave - tRead).count();

    std::vector<ExrLayer> layers;
    layers.push_back({ "", ExrLayer::Format::RGBA16F, color.data() }); // base = linear beauty

    // Post grade, if a current CPU-post result is available.
    std::vector<uint16_t> post;
    if (m_post.cpuEnabled && !m_post.dirty && m_post.cpu.Width() == w && m_post.cpu.Height() == h)
    {
        const uint16_t* o = reinterpret_cast<const uint16_t*>(m_post.cpu.OutputBuffer());
        post.assign(o, o + static_cast<size_t>(w) * h * 4);
        layers.push_back({ "post", ExrLayer::Format::RGBA16F, post.data() });
    }

#if !defined(BHR_NO_DEBUG_LAYERS)
    layers.push_back({ "hitMask",   ExrLayer::Format::R32U,    hitMask.data() });
    layers.push_back({ "stepCount", ExrLayer::Format::R32U,    stepCount.data() });
    layers.push_back({ "closestR",  ExrLayer::Format::R32F,    closestR.data() });
    layers.push_back({ "ssaaCount", ExrLayer::Format::R32U,    ssaaCount.data() });
    layers.push_back({ "escapeDir", ExrLayer::Format::RGBA16F, escapeDir.data() });
#endif

    const bool ok = WriteMultiLayerExr(path, w, h, layers, metadata);
    m_jobs.lastSaveMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tSave).count();
    return ok;
}

bool Application::CameraChanged(const CameraData& camData)
{
    if (!m_camMotion.havePrev)
    {
        m_camMotion.havePrev = true;
        m_camMotion.prevViewProj = camData.viewProj;
        return true;
    }
    // Compare matrices component-wise with a small tolerance.
    const float* a = glm::value_ptr(m_camMotion.prevViewProj);
    const float* b = glm::value_ptr(camData.viewProj);
    float diff = 0.f;
    for (int i = 0; i < 16; ++i)
        diff += std::abs(a[i] - b[i]);
    bool moved = diff > 1e-5f;
    m_camMotion.prevViewProj = camData.viewProj;
    return moved;
}

void Application::MainLoop()
{
    // Optional headless auto-capture: BHR_SHOT=<frame> captures an EXR at that
    // frame then exits. Used to verify the GPU render without interactive input.
    long shotFrame = -1;
    EnvNumber("BHR_SHOT", shotFrame, 0.0, 2e9);
    // BHR_SHOT_PREVIEW=1 captures the progressive preview instead (at the camera of
    // --timeline / --time when given), to check the preview path without a person.
    const bool shotPreview = shotFrame >= 0 && EnvFlag("BHR_SHOT_PREVIEW");
    if (shotFrame >= 0 && !shotPreview) m_mode.renderMode = RenderMode::Full; // capture the converged final path
    if (shotPreview && m_jobs.headless.kind == HeadlessRequest::Kind::None && !m_jobs.headless.timeline.empty())
    {
        std::string err;
        if (m_timeline.Load(m_jobs.headless.timeline, m_blackHole.Params(), err))
            ApplyTimelineSample(m_jobs.headless.time);
        else
            LOG_ERROR("BHR_SHOT_PREVIEW: could not load timeline {}: {}", m_jobs.headless.timeline, err);
    }
    const bool headless = m_jobs.headless.kind != HeadlessRequest::Kind::None;
    long frameNo = 0;

    // One frame. poll = false when called from inside the OS's modal move/size loop,
    // which is already dispatching the events.
    auto frame = [&](bool poll) -> bool
    {
        if (poll)
            m_window.PollEvents();
        m_timer.Tick();

        // Headless captures must be reproducible: with input live, the mouse merely passing
        // over the capture window orbits the camera and every run frames something else.
        if (shotFrame < 0 && !headless)
            ProcessInput();
        AutosaveSettings();                 // no-op for scripted runs
        UpdatePostResolved(frameNo);        // this frame's drivers -> the grade every chain uses

        // VR owns the whole frame (its own pacing, per-eye renderers, submission).
        if (m_vr.IsActive())
        {
            if (!RenderVRFrame(frameNo))
                return false;
            ++frameNo;
            return true;
        }

        // The final trace takes many frames, so wait for it to finish rather than
        // capturing a half-drawn frame; give up after a long while.
        if (shotFrame >= 0 && frameNo >= shotFrame && (shotPreview || m_tile.IsComplete() || frameNo > shotFrame + 20000))
        {
            SaveShownView("auto_shot.exr", "");
            if (EnvFlag("BHR_SHOT_RAW"))
                WriteCaptureExr("auto_shot_raw.exr", BuildScreenshotMetadata());
            return false;
        }
        ++frameNo;

        // Minimize: a minimized window has a 0x0 framebuffer. Do not build a
        // swapchain for it; pause (the trace resumes where it was on restore).
        {
            int fbw = 0, fbh = 0;
            glfwGetFramebufferSize(m_window.GetHandle(), &fbw, &fbh);
            // A hidden window (headless job without --show-window) is treated like a minimised
            // one while a job runs: trace and write without presenting anything.
            if (fbw == 0 || fbh == 0 || (m_window.IsHidden() && JobActive()))
            {
                // A background job keeps tracing without presenting.
                if (JobActive())
                    RenderJobFrameMinimized();
                else
                    glfwWaitEventsTimeout(0.05);
                return true;
            }
        }

        // Render lock: the window cannot be resized while the render is locked.
        {
            const bool locked = RenderLocked();
            if (locked != m_pacing.lockApplied)
            {
                glfwSetWindowAttrib(m_window.GetHandle(), GLFW_RESIZABLE, locked ? GLFW_FALSE : GLFW_TRUE);
                m_pacing.lockApplied = locked;
            }
        }

        if (!m_renderer.BeginFrame())
        {
            if (m_renderer.WasResized())
                HandleResize(/*sceneChanged=*/false);
            return true;
        }

        // Start-up screen: nothing is traced or composited. The swapchain image is
        // only made drawable and the GUI covers all of it.
        if (m_shell.ui == UiState::Startup)
        {
            m_renderer.BlitImagesToSwapchain({});
            m_imgui.NewFrame();
            DrawUI();
            m_imgui.Render(m_renderer.GetCurrentCmd(), m_renderer.GetCurrentImageView(), m_renderer.GetSwapchainExtent());
            m_renderer.EndFrame();
            return true;
        }

        // Timeline playback/recording and the render job pose the camera and the
        // params BEFORE the camera data is read, so this frame already uses them.
        if (shell::TimeAdvances(ShellState()))
            UpdateTimelinePlayback();
        JobPreFrame();

        auto extent = m_renderer.GetRenderExtent();
        double aspect = static_cast<double>(extent.width) / static_cast<double>(extent.height);

        m_camera.SetTime(m_timer.ElapsedTime());
        m_camera.SetResolution(Vec2(static_cast<float>(extent.width), static_cast<float>(extent.height)));
        CameraData camData = m_camera.GetCameraData(aspect);

        bool cameraMoved = CameraChanged(camData);
        if (cameraMoved)
        {
            m_mode.quickFull = false;            // the view changed: back to the preview
            m_mode.lastChangeTime = glfwGetTime();
        }

        UpdateUniverseNav();
        UpdateFarTier(m_camera.GetFovY(), extent.height, aspect);
        RenderMode effective = EffectiveMode();

        // When auto-mode flips from Progressive -> Full (or vice versa),
        // invalidate the sparse accumulator so the next progressive pass
        // doesn't show stale temporal history from a different path.
        if (effective != m_mode.lastEffectiveMode)
        {
            m_live.previewFullFrames = 0;
            m_live.skyOnlyDrawn = false;
            m_live.sparse.Invalidate();
            if (effective == RenderMode::Full)
            {
                m_tile.Restart();   // begin the trace under the picture that was on screen
                const VkExtent2D pe = m_live.sparse.GetActiveExtent();
                const VkExtent2D se = m_renderer.GetRenderExtent();
                if (m_mode.lastEffectiveMode == RenderMode::Progressive && !cameraMoved)
                    m_tile.SeedFromImage(m_renderer.GetStorageImage(), pe.width == se.width ? se.width : 0u,
                                         pe.height == se.height ? se.height : 0u);
            }
            m_mode.lastEffectiveMode = effective;
        }
        // Any camera movement restarts the full render.
        if (effective == RenderMode::Full && cameraMoved)
            m_tile.Restart();

        // Unloaded tier: the hole cannot change a pixel, so the preview tracer's
        // per-pixel targets are freed until the camera comes back.
        SetTracerUnloaded(effective == RenderMode::SkyOnly && m_mode.renderMode == RenderMode::Progressive &&
                          m_far.tier >= 2);

        // Detect black-hole parameter edits (from the UI last frame) and restart
        // the render so the change isn't half-applied across the swept frame.
        const bool bhChanged = PrepareTrace(effective);
        if (bhChanged)
        {
            m_mode.quickFull = false;            // a parameter changed: back to the preview
            m_mode.lastChangeTime = glfwGetTime();
        }

        // CPU post-process: mark the grade stale on any change.
        // TileRenderer keeps its Normal composite (live preview) until a fresh
        // grade has actually been uploaded; only then does it yield the view.
        if (cameraMoved || bhChanged)
            m_post.dirty = true;
        const bool postOwnsNormal =
            m_post.cpuEnabled && !m_post.dirty &&
            effective == RenderMode::Full &&
            m_tile.GetDebugView() == TileRenderer::DebugView::Normal &&
            m_tile.IsComplete();
        // The GPU grade of the full render while it traces (and after, until a CPU grade
        // owns the view): the same chain as the preview, reading the tile HDR.
        const bool fullLive =
            m_post.livePostEnabled && m_live.livePostReady && !headless && !postOwnsNormal &&
            effective == RenderMode::Full &&
            m_tile.GetDebugView() == TileRenderer::DebugView::Normal;
        m_tile.SetSkipNormalComposite(postOwnsNormal || fullLive);
        GpuPostChain* shownPost = nullptr;

        switch (effective)
        {
            case RenderMode::SkyOnly:
            {
                // Far tier: the hole is unresolved but still lenses the stars beside it.
                // The explicit "sky only" render mode stays a plain flat-space sky.
                const BlackHoleParams& bp = m_blackHole.Params();
                const DVec3 rel = bp.center - m_camera.GetWorldPosition();
                const bool  lens = m_mode.renderMode == RenderMode::Progressive;
                m_renderer.SetSkyLens(static_cast<float>(rel.x), static_cast<float>(rel.y), static_cast<float>(rel.z),
                                      lens ? static_cast<float>(bp.mass) : 0.0f);
                if (lens)
                    UpdateFarPoint(m_camera.GetFovY(), m_renderer.GetRenderExtent().height);
                else
                    m_renderer.SetSkyPoint(0.0f, 0.0f, 0.0f, 0.0f);
                // UpdateFarPoint (above) re-measures the lensed point only when its inputs moved,
                // so it is the one thing that can change the picture with the camera still.
                if (cameraMoved || bhChanged || !m_live.skyOnlyDrawn)
                {
                    m_renderer.DispatchSky(camData);
                    m_live.skyOnlyDrawn = true;
                }
                break;
            }
            case RenderMode::Progressive:
            {
                m_live.sparse.SetPreviewSteps(static_cast<uint32_t>(std::clamp(m_live.previewSteps, 16, 4096)));
                m_live.sparse.SetWeakFieldImpact(-1.0f);   // closed-form far field, quarter-pixel accurate
                m_live.sparse.SetFarCamera(glm::length(m_camera.GetWorldPosition() - m_blackHole.Params().center)
                                      > static_cast<double>(SparseRenderer::kFloat32MaxRadius));
                // The preview refines to one ray per pixel and then repeats itself: nothing
                // accumulates over time. Once two full-density frames are on screen and
                // nothing has changed, stop tracing and keep showing the picture.
                const bool changed = cameraMoved || bhChanged || m_live.sparse.NeedsReset() || !(m_live.previewHold || Paused());
                const bool settled = !changed && m_live.previewFullFrames >= 2;
                if (!settled)
                {
                    m_live.sparse.Render(m_renderer.GetCurrentCmd(), camData, cameraMoved);
                    m_live.previewFullFrames = (!cameraMoved && m_live.sparse.GetDensity() >= 1.0f) ? m_live.previewFullFrames + 1 : 0;
                }
                m_live.previewSettled = settled;
                if (m_post.livePostEnabled && m_live.livePostReady)
                {
                    shownPost = &m_live.livePost;
                    // The post chain only has to run again when its input or its settings
                    // changed (film grain changes every frame by design, except while paused:
                    // Esc leaves the GPU idle).
                    const bool postChanged = !settled || (post::PostIsTemporal(m_post.resolved) && !Paused()) || !m_live.livePostValid
                                          || !(m_post.resolved == m_live.livePostLast);
                    if (postChanged)
                    {
                        m_live.livePost.Record(m_renderer.GetCurrentCmd(), extent, m_post.resolved, static_cast<uint32_t>(frameNo));
                        m_live.livePostLast = m_post.resolved;
                        m_live.livePostValid = true;
                    }
                }
                else
                    m_live.livePostValid = false;
                break;
            }
            case RenderMode::Full:
            {
                // Esc pauses a quick render too (it carries on when the menu closes); a job
                // runs on regardless.
                const bool traceNow = !Paused() || JobActive();
                if (traceNow)
                    m_tile.Render(m_renderer.GetCurrentCmd(), camData);
                if (fullLive)
                {
                    shownPost = &m_live.fullPost;
                    // Re-grade while the trace still adds to the image, or when the grade changed.
                    const bool postChanged = (!m_tile.IsComplete() && traceNow) || (post::PostIsTemporal(m_post.resolved) && traceNow)
                                          || !m_live.fullPostValid
                                          || !(m_post.resolved == m_live.fullPostLast);
                    if (postChanged)
                    {
                        m_live.fullPost.Record(m_renderer.GetCurrentCmd(), extent, m_post.resolved, static_cast<uint32_t>(frameNo));
                        m_live.fullPostLast  = m_post.resolved;
                        m_live.fullPostValid = true;
                    }
                }
                else
                    m_live.fullPostValid = false;
                break;
            }
        }
        m_live.shownPost = shownPost;

        if (shownPost)
        {
            // The graded view lives in the post chain's own image.
            VkCommandBuffer pc = m_renderer.GetCurrentCmd();
            auto barrier = [&](VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst,
                               VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage) {
                CmdImageBarrier(pc, shownPost->GetOutputImage(), from, to, srcStage, src, dstStage, dst);
            };
            barrier(VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            m_renderer.BlitImagesToSwapchain({{shownPost->GetOutputImage(), {0, 0},
                                               {static_cast<int32_t>(extent.width), static_cast<int32_t>(extent.height)}, 0.0f, 1.0f}});
            barrier(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        }
        else if (effective == RenderMode::Full)
            m_renderer.BlitToSwapchain();   // the composite (or a CPU grade) is already tone mapped
        else
            // Preview and sky-only frames are linear HDR: the full render's exposure and
            // Reinhard curve (no bloom), out of place, so the held image stays linear.
            m_renderer.BlitPreviewToSwapchain(m_tile.GetExposureEV());

        m_imgui.NewFrame();
        if (headless)
            DrawJobOverlay();
        else
            DrawUI();
        m_imgui.Render(
            m_renderer.GetCurrentCmd(),
            m_renderer.GetCurrentImageView(),
            m_renderer.GetSwapchainExtent()      // the GUI is window sized; 'extent' is the render size
        );

        m_renderer.EndFrame();
        LimitFrameRate();

        if (m_quickShotPending)             // after submit, like every readback
        {
            m_quickShotPending = false;
            QuickScreenshot();
        }
        // Render job: frame finished -> write it, advance / finish (reads back
        // with the device idle, like the capture).
        JobPostFrame();

        // CPU post-process refresh. Once the full render has
        // converged in the Normal view, grade the linear hdrColor with the shared
        // PostProcessCore and upload it to the display image. Done after submit
        // (device idle) so hdrColor holds the converged result; presented next
        // frame and kept because TileRenderer then skips its Normal composite.
        // Runs once per convergence (m_post.dirty), not per frame.
        if (m_post.cpuEnabled && m_post.dirty
            && effective == RenderMode::Full
            && m_tile.GetDebugView() == TileRenderer::DebugView::Normal
            && m_tile.IsComplete()
            && m_post.cpu.Width() == extent.width && m_post.cpu.Height() == extent.height)
        {
            const uint32_t w = extent.width, h = extent.height;
            auto linear = m_renderer.ReadbackImageRGBA16F(m_tile.GetHdrColorImage(), w, h);
            if (linear.empty())     // readback failed: keep the buffer's previous content
                linear.assign(static_cast<size_t>(w) * h * 4, 0);
            std::memcpy(m_post.cpu.InputBuffer(), linear.data(),
                        static_cast<size_t>(w) * h * 4 * sizeof(uint16_t));
            m_post.resolved.frameIndex = static_cast<uint32_t>(frameNo);
            m_post.cpu.ApplyWithCameraStress(m_post.resolved);
            m_renderer.UploadStorageImageRGBA16F(
                reinterpret_cast<const uint16_t*>(m_post.cpu.OutputBuffer()), w, h);
            m_post.dirty = false;
        }

        // GPU duty cycle: leave the GPU idle for part of every frame during a job.
        ThrottleGpu();
        return true;
    };

    // Windows runs its own modal loop while the window is dragged or resized; the
    // window calls back into one frame from there so the view keeps rendering.
    m_window.SetModalFrame([&] { frame(false); });
    while (!m_window.ShouldClose())
        if (!frame(true))
            break;
    m_window.SetModalFrame(nullptr);
}

Application* Application::s_scrollApp = nullptr;

void Application::ScrollCallback(GLFWwindow* window, double xoffset, double yoffset)
{
    Application* app = s_scrollApp;
    if (app)
    {
        app->m_input.scrollDelta += yoffset;
        if (app->m_input.prevScrollCb)              // chain to ImGui's callback
            app->m_input.prevScrollCb(window, xoffset, yoffset);
    }
}

void Application::ProcessInput()
{
    auto* win = m_window.GetHandle();
    ImGuiIO& io = ImGui::GetIO();
    const bool guiKeys  = io.WantTextInput;        // typing into a field
    const bool guiMouse = io.WantCaptureMouse;
    // Key taps come from ImGui's key events, not from polling the key state: a tap
    // shorter than a frame is not lost while a heavy trace makes frames long. The
    // events belong to the last GUI frame, so they are read once per GUI frame.
    const bool freshFrame = ImGui::GetFrameCount() != m_input.inputFrame;
    m_input.inputFrame = ImGui::GetFrameCount();
    auto tapped = [&](ImGuiKey key) { return freshFrame && !m_binds.Rebinding() && ImGui::IsKeyPressed(key, false); };

    // Escape: leave control mode and open the side panel, or close it and return.
    // A focused text field or an open drop-down takes the key first.
    const bool popupOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    // Esc: the pause bar (left), Tab: the adjustment pages (right). The transitions are
    // App/UiShell's OnEsc / OnTab.
    if (tapped(Key(Action::Menu)) && !guiKeys && !popupOpen)
        ApplyShell(shell::OnEsc(ShellState()));
    if (tapped(Key(Action::Adjust)) && !guiKeys && !popupOpen)
        ApplyShell(shell::OnTab(ShellState()));
    if (tapped(Key(Action::Fullscreen)) && !guiKeys)      // also on the main menu
        ToggleFullscreen();
    // R: render mode (set up, trace and grade a full-quality render).
    if (tapped(Key(Action::RenderMode)) && !guiKeys && !JobActive() && !m_vr.IsActive()
        && (m_shell.ui == UiState::Fly || m_shell.ui == UiState::Menu))
        EnterRenderStudio();
    if (m_shell.ui != UiState::Startup && !guiKeys)
    {
        if (tapped(Key(Action::Graphs))) m_hud.showStats = !m_hud.showStats;
        if (tapped(Key(Action::QuickRender)) && m_shell.ui != UiState::Render) StartQuickRender();
        if (tapped(Key(Action::Screenshot)) && !JobActive() && !m_vr.IsActive())
            m_quickShotPending = true;
        if (tapped(Key(Action::Cockpit))) m_hud.showCockpit = !m_hud.showCockpit;
        if (tapped(Key(Action::Flight)) && m_shell.ui == UiState::Fly && !RenderLocked())
            SetFlightMode(!m_flight.on);
        if (tapped(Key(Action::Level)) && m_shell.ui == UiState::Fly && !RenderLocked()
            && m_camera.GetMode() == CameraMode::FreeFly)
            LevelShip();
        if (tapped(Key(Action::Stabilize)) && m_flight.on)
        {
            m_flight.stabilize = !m_flight.stabilize;
            ShowToast(m_flight.stabilize ? "Stabilised RCS on" : "Stabilised RCS off: the ship keeps its spin", 3.0);
        }
        if (tapped(Key(Action::HudFrame)))
        {
            m_flight.hudFrame = 1 - m_flight.hudFrame;
            ShowToast(m_flight.hudFrame ? "HUD reference: the hole (down is toward it)" : "HUD reference: disk plane", 3.0);
        }
    }
    if (m_shell.ui == UiState::Startup)
    {
        if (m_input.cursorMode != GLFW_CURSOR_NORMAL)
        {
            glfwSetInputMode(win, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
            m_input.cursorMode = GLFW_CURSOR_NORMAL;
        }
        m_input.scrollDelta = 0.0;
        return;
    }

    // L: toggle the render lock (edge-triggered; handled before the freeze so it
    // can always unlock). Ignored while typing into a text field.
    if (!guiKeys && tapped(Key(Action::Lock)))
    {
        m_mode.renderLock = !m_mode.renderLock;
        LOG_INFO("Render lock {}", m_mode.renderLock ? "ON" : "OFF");
    }

    // Freeze all camera input while the render is locked (user lock, render
    // job, render mode). Letting the camera move would restart the full
    // render. Deltas accumulated meanwhile are dropped so there is no jump on
    // resume. (The window can still be closed: that is the main loop's job.)
    if (RenderLocked())
    {
        if (m_input.cursorMode != GLFW_CURSOR_NORMAL)
        {
            // Free-fly hides the cursor; give it back so the UI (unlock, cancel) is usable.
            glfwSetInputMode(win, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
            m_input.cursorMode = GLFW_CURSOR_NORMAL;
        }
        m_input.firstMouse  = true;   // re-seed mouse origin so resume has no jump
        m_input.scrollDelta = 0.0;    // drop wheel ticks queued while frozen
        return;
    }

    const bool freefly = (m_camera.GetMode() == CameraMode::FreeFly);
    const bool menu    = (m_shell.ui == UiState::Menu);
    const shell::CameraInput allow = shell::CameraInputFor(ShellState(), freefly, RenderLocked());

    // Cursor capture: disabled (relative, unbounded) while flying in free-fly so
    // look isn't limited by the screen edges; normal in orbit and whenever the
    // side panel is open. Never with the simulated headset: it is a development run beside
    // other work, and nobody flies it with the mouse.
    const bool simVR = m_vr.IsActive() && m_vr.GetBackend() == VRSystem::Backend::Simulated;
    const int desiredCursor = (freefly && !menu && !simVR) ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL;
    if (m_input.cursorMode != desiredCursor)
    {
        glfwSetInputMode(win, GLFW_CURSOR, desiredCursor);
        m_input.cursorMode = desiredCursor;
        m_input.firstMouse = true;     // avoid a jump on the first delta after switching
    }

    // The GUI owns the pointer over its panels. While flying in free-fly the cursor
    // is captured, so the GUI never sees it.
    const bool uiMouse = guiMouse;
    const bool uiKeys  = guiKeys;

    double mx, my;
    glfwGetCursorPos(win, &mx, &my);
    if (m_input.firstMouse)
    {
        m_input.lastMouseX = mx;
        m_input.lastMouseY = my;
        m_input.firstMouse = false;
    }
    double dx = mx - m_input.lastMouseX;
    double dy = my - m_input.lastMouseY;
    m_input.lastMouseX = mx;
    m_input.lastMouseY = my;

    // The simulated headset ignores the mouse for the camera (look, drag, wheel): moving the
    // pointer across its window on the way to other work must not steer it. Keys still fly.
    const double scroll = (uiMouse || simVR) ? 0.0 : m_input.scrollDelta;   // consume accumulated wheel ticks
    m_input.scrollDelta = 0.0;
    if (simVR)
    {
        dx = 0.0;
        dy = 0.0;
    }

    // Esc (paused): no camera input at all, the ship stands still. Tab in free-fly: the
    // pointer belongs to the panel, the keys still fly. (In orbit the view can still be
    // dragged in the part of the window the panel leaves free.)
    if (!allow.keys && !allow.orbitDrag)
    {
        m_input.firstMouse = true;
        return;
    }
    if (!allow.mouseLook && freefly)
    {
        m_input.firstMouse = true;
        dx = 0.0;
        dy = 0.0;
    }

    if (!freefly)
    {
        // ---- Orbit: LMB rotate, RMB pan, wheel zoom ----
        if (!uiMouse)
        {
            bool lmb = glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_LEFT)  == GLFW_PRESS;
            bool rmb = glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;
            if (lmb)
                m_camera.Rotate(-dx * 0.005, -dy * 0.005);
            if (rmb)
            {
                double panScale = m_camera.GetDistance() * 0.002;
                m_camera.Pan(-dx * panScale, dy * panScale);
            }
            if (scroll != 0.0)
                m_camera.Zoom(-scroll * m_camera.GetDistance() * 0.1);  // exp-ish
        }
        if (!uiKeys && tapped(Key(Action::FreeFly)))
            m_camera.SwitchToFreeFly();
    }
    else
    {
        // ---- Free-fly: captured-cursor mouselook, WASD/QE move ----
        bool keys[CameraKey_Count] = {};
        if (!uiKeys)
        {
            keys[CameraKey_Forward] = !m_binds.Rebinding() && ImGui::IsKeyDown(Key(Action::Forward));
            keys[CameraKey_Back]    = !m_binds.Rebinding() && ImGui::IsKeyDown(Key(Action::Back));
            keys[CameraKey_Left]    = !m_binds.Rebinding() && ImGui::IsKeyDown(Key(Action::Left));
            keys[CameraKey_Right]   = !m_binds.Rebinding() && ImGui::IsKeyDown(Key(Action::Right));
            keys[CameraKey_Up]      = !m_binds.Rebinding() && ImGui::IsKeyDown(Key(Action::Up));
            keys[CameraKey_Down]    = !m_binds.Rebinding() && ImGui::IsKeyDown(Key(Action::Down));
            keys[CameraKey_Sprint]  = !m_binds.Rebinding() && ImGui::IsKeyDown(Key(Action::Sprint));
        }

        const bool held = !uiKeys && !m_binds.Rebinding();
        const double rollDir = !held ? 0.0
            : (ImGui::IsKeyDown(Key(Action::RollRight)) ? 1.0 : 0.0) - (ImGui::IsKeyDown(Key(Action::RollLeft)) ? 1.0 : 0.0);
        const double dt = std::min(static_cast<double>(m_timer.DeltaTime()), 0.1);
        if (m_flight.on)
        {
            // Thrusters: keys and mouse push the ship; nothing moves it directly.
            UpdateFlight(dt, keys, dx, dy, rollDir, held && ImGui::IsKeyDown(Key(Action::Brake)));
            if (scroll != 0.0)
                m_flight.thrust = std::clamp(m_flight.thrust * static_cast<float>(std::pow(1.1, scroll)), 0.0005f, 2.0f);
        }
        else
        {
            Vec2 mouseDelta(static_cast<float>(dx), static_cast<float>(dy));
            m_camera.Update(m_timer.DeltaTime(), keys, mouseDelta);
            // Roll about the view axis (kept by mouse look).
            if (rollDir != 0.0)
                m_camera.RotateLocal(0.0, 0.0, rollDir * glm::radians(static_cast<double>(m_input.rollRate)) * dt);
        }

        // Wheel adjusts fly speed.
        if (scroll != 0.0 && !m_flight.on)
        {
            double s = m_camera.GetMoveSpeed() * std::pow(1.1, scroll);
            m_camera.SetMoveSpeed(std::clamp(s, 0.05, 1000.0));
        }
        if (!uiKeys && tapped(Key(Action::Orbit)))
            m_camera.SwitchToOrbit();
    }
}

// ---------------------------------------------------------------------------
// Flight mode
// ---------------------------------------------------------------------------
void Application::StopShip() { m_flight.Stop(); }

void Application::SetFlightMode(bool on)
{
    if (on == m_flight.on)
        return;
    m_flight.SetEnabled(on);
    if (on && m_camera.GetMode() != CameraMode::FreeFly)
        m_camera.SwitchToFreeFly();
    if (on)
        m_hud.showCorner = m_hud.showCockpit = true;   // the flight instruments come with flight mode
    ShowToast(on ? "Flight mode on: keys and mouse are thrusters" : "Flight mode off", 3.0);
}

double Application::FlightSpeed() const { return m_flight.Speed(m_camera, m_blackHole.Params()); }

void Application::HudAttitude(double& pitchDeg, double& rollRad, double& headingDeg) const
{
    DVec3 hf, hr, hu;
    if (VrHeadBasis(hf, hr, hu))       // the headset: the horizon and heading are where the head looks
    {
        m_flight.Attitude(hf, hu, m_camera.GetWorldPosition() - m_blackHole.Params().center, pitchDeg, rollRad, headingDeg);
        return;
    }
    m_flight.Attitude(m_camera, m_blackHole.Params(), pitchDeg, rollRad, headingDeg);
}

void Application::LevelShip() { m_flight.Level(m_camera, m_blackHole.Params()); }

// The live view's frame limit. Vsync paces a 60 Hz monitor, but a 144 Hz one would run the far
// sky pass (about 15 ms of GPU a frame at 1080p) flat out, pegging the GPU. Not for jobs (they
// have their own duty cycle) or VR (the compositor paces it).
void Application::LimitFrameRate()
{
    if (m_pacing.fpsCap <= 0 || JobActive() || m_vr.IsActive())
    {
        m_pacing.lastFrameEnd = std::chrono::steady_clock::now();
        return;
    }
    using clock = std::chrono::steady_clock;
    const auto period = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(1.0 / m_pacing.fpsCap));
    const auto target = m_pacing.lastFrameEnd + period;
    auto now = clock::now();
    if (now < target)
    {
        // Sleep most of the wait, then yield for the last millisecond (sleep granularity).
        if (target - now > std::chrono::milliseconds(2))
            std::this_thread::sleep_for(target - now - std::chrono::milliseconds(1));
        while (clock::now() < target)
            std::this_thread::yield();
        now = target;
    }
    m_pacing.lastFrameEnd = now;     // not target + period: after a stall, do not run a burst to catch up
}

void Application::SyncNav()
{
    const BlackHoleParams& bp = m_blackHole.Params();
    const double mpu = units::MetresPerM(bp.bhLog10SolarMass) / std::max(bp.mass, 1e-30);
    if (m_navScale != mpu)
    {
        m_nav.Configure(mpu);
        m_navScale = mpu;
    }
    // The tiered position is the truth while the app moves the camera through it (flight).
    // Anything else (mouse look-around, the timeline, a teleport) just sets the camera: follow it.
    m_nav.Follow(m_camera.GetWorldPosition() - bp.center);
}

void Application::FlyToStar(const universe::NearStarInfo& star)
{
    // Stop a safe way off: 200 stellar radii, at least 5 AU, along the line to the star.
    const double standoffPc = std::max(200.0 * star.radiusPc, 5.0 / universe::kAuPerPc);
    const DVec3 dir = star.rel / std::max(star.distPc, 1e-30);
    const double travelPc = std::max(star.distPc - standoffPc, 0.0);
    const BlackHoleParams& bp = m_blackHole.Params();
    const DVec3 pos = bp.center + m_nav.HoleRelative() + dir * (travelPc * m_nav.UnitsPerPc());
    m_flight.Stop();
    m_camera.SetLook(pos, std::atan2(dir.y, dir.x), std::asin(std::clamp(dir.z, -1.0, 1.0)), 0.0);
    ShowToast(("Flying to " + universe::StarDesignation(star.id)).c_str(), 3.0);
}

void Application::DrawNearestStars()
{
    if (!ImGui::TreeNode("Nearest stars"))
        return;
    const auto stars = m_nearStars.Nearest(m_nav.GalaxyModelPositionPc(), m_nav.GalaxyToTierMatrix(), 8);
    if (stars.empty())
        ImGui::TextDisabled("No generated stars here (outside the galaxy, or the starfield is off).");
    for (size_t i = 0; i < stars.size(); ++i)
    {
        const universe::NearStarInfo& s = stars[i];
        char dist[48];
        if (s.distPc < 0.01)
            std::snprintf(dist, sizeof(dist), "%.1f AU", s.distPc * universe::kAuPerPc);
        else
            std::snprintf(dist, sizeof(dist), "%.2f pc (%.2f ly)", s.distPc, s.distPc * 3.26156);
        ImGui::PushID(static_cast<int>(i));
        ImGui::Text("%s  %c  %.3g Lsun  %.0f K", universe::StarDesignation(s.id).c_str(), s.cls, s.lum, s.temp);
        ImGui::SameLine();
        ImGui::TextDisabled("%s", dist);
        ImGui::SameLine();
        if (ImGui::SmallButton("Fly to"))
            FlyToStar(s);
        ImGui::PopID();
    }
    ImGui::TreePop();
}

void Application::UpdateUniverseNav()
{
    SyncNav();
    BlackHoleParams& bp = m_blackHole.Params();
    bp.starfieldObserverPc = m_nav.HoleRelative() / m_nav.UnitsPerPc();

    // The generated stars around the camera replace the starfield's own inside their radius.
    bp.starfieldNearAddress = 0;
    bp.starfieldNearRadiusPc = 0.0f;
    bp.starfieldNearBins = 0;
    if (bp.skyProcedural && m_nearStars.Ready() && m_nearStarsOn)
    {
        double radius = 0.0;
        static const universe::Galaxy mw = universe::MilkyWay();   // constant: built once
        const uint64_t addr = m_nearStars.Update(mw, m_nav.GalaxyModelPositionPc(),
                                                 m_nav.GalaxyToTierMatrix(), radius);
        static const bool nearDebug = EnvFlag("BHR_NEAR_DEBUG");
        if (nearDebug)
        {
            static bool once = false;       // one line per run, not one per frame
            if (!once && m_nearStars.LastCount() > 0)
            {
                once = true;
                const DVec3 cm = m_nav.GalaxyModelPositionPc();
                LOG_INFO("near stars: camera model pc ({:.9g} {:.9g} {:.9g}), {} stars within {} pc, nearest {:.4g} pc",
                         cm.x, cm.y, cm.z, m_nearStars.LastCount(), radius, m_nearStars.NearestPc());
            }
        }
        if (addr != 0 && radius > 0.0)
        {
            bp.starfieldNearAddress  = addr;
            bp.starfieldNearRadiusPc = static_cast<float>(radius);
            bp.starfieldNearBins     = universe::kNearStarBins;
        }
    }
}

void Application::UpdateFlight(double dt, const bool* keys, double mouseDx, double mouseDy, double rollDir, bool brake,
                               const DVec3* analogDir)
{
    SyncNav();
    if (m_flight.Update(m_camera, m_blackHole.Params(), dt, keys, mouseDx, mouseDy, rollDir, brake, analogDir))
        ShowToast("The ship reached the horizon. Gravity on the ship is now off.", 6.0);
    if (m_flight.lastReset)                     // FlightModel logs it
        ShowToast("The ship's state became non-finite and was reset", 6.0);
    // Apply the displacement to the exact tiered position, and let the camera follow it.
    m_nav.Move(m_flight.lastMove);
    m_camera.SetPosition(m_blackHole.Params().center + m_nav.HoleRelative());
}

void Application::DrawUI()
{
    if (m_shell.ui == UiState::Startup)
    {
        DrawMainMenu();
        return;
    }
    DrawHud();
    if (m_shell.ui == UiState::Render)
    {
        DrawRenderStudio();
        DrawJobOverlay();
        return;
    }
    if (!BeginSidePanel())
    {
        DrawJobOverlay();
        return;
    }

    // One scrolling column of collapsible groups (the search box filters them).
    {
        // ── Renderer tab ──────────────────────────────────────────────────
        if (BeginPanelGroup("Renderer"))
        {
            ImGui::TextWrapped("The view is the realtime preview. A full-quality render is made in render mode: "
                               "pick the size and quality there, render, then grade and save.");
            if (ui::AccentButton("Render...  (R)", ImVec2(160.0f * ui::Scale(), 0)))
                EnterRenderStudio();
            ImGui::SetItemTooltip("Opens render mode. Camera and scene controls are locked until you leave it.");
            ImGui::SameLine();
            if (ImGui::Button(m_binds.Label("Screenshot", Action::Screenshot).c_str()))
                m_quickShotPending = true;
            ImGui::SetItemTooltip("Saves what is on screen right now to screenshots/ as a linear EXR. No full render.");

            ImGui::SeparatorText("Quick render");
            {
                char label[64];
                std::snprintf(label, sizeof(label), "Quick render (%s)", ImGui::GetKeyName(Key(Action::QuickRender)));
                ImGui::BeginDisabled(m_vr.IsActive());
                if (ImGui::Button(label))
                    StartQuickRender();
                ImGui::SetItemTooltip("Traces the view as it is now, in place. Nothing is locked: move the camera or\n"
                                      "change a setting and the realtime preview is back.");
                QualityCombo("Quick quality", m_mode.quickQuality);
                ImGui::Checkbox("Quick render by itself when the view rests", &m_mode.idleRefine);
                ImGui::BeginDisabled(!m_mode.idleRefine);
                ImGui::SliderFloat("Rest time", &m_mode.idleRefineDelay, 0.5f, 30.0f, "%.1f s", ImGuiSliderFlags_Logarithmic);
                ImGui::EndDisabled();
                ImGui::EndDisabled();
            }

            ImGui::SeparatorText("Preview");
            const char* presets[] = {"Ultra-fast", "Fast", "Balanced", "Quality"};
            int qIdx = static_cast<int>(m_live.sparse.GetQuality());
            if (ImGui::Combo("Quality", &qIdx, presets, IM_ARRAYSIZE(presets)))
            {
                m_live.sparse.SetQuality(static_cast<SparseRenderer::QualityPreset>(qIdx));
                m_live.sparse.Invalidate();
            }
            ui::Readout("Tracer       : %s", m_live.previewSinglePrecision ? "float32" : "float64 (BHR_PREVIEW_FP64)");
            ui::Readout("Density      : %5.1f %%", m_live.sparse.GetDensity() * 100.0f);
            ui::Readout("Frames since move: %u", m_live.sparse.GetFramesSinceInvalidation());
            if (ImGui::Button("Reset accumulation"))
                m_live.sparse.Invalidate();
            ImGui::SliderInt("Preview max steps", &m_live.previewSteps, static_cast<int>(kPreviewSteps.lo),
                             static_cast<int>(kPreviewSteps.hi), "%d", ImGuiSliderFlags_Logarithmic);
            ImGui::SetItemTooltip("Integrator steps per ray in the realtime preview. More reaches further through the disk\n"
                                  "and closer to the photon ring, and costs frame rate. The full render has its own limit.");
            ImGui::Checkbox("Stop tracing once the preview has settled", &m_live.previewHold);
            ImGui::SetItemTooltip("The preview reaches one ray per pixel and would then trace the same picture again "
                                  "every frame. With this on the GPU rests until the camera or a setting changes.");
            if (m_live.previewSettled) { ImGui::SameLine(); ImGui::TextDisabled("idle"); }

            ImGui::SeparatorText("Distance");
            ImGui::Checkbox("Drop the hole when it no longer changes the picture", &m_mode.farCull);
            ImGui::SetItemTooltip("Far enough away the hole and everything around it is smaller than a pixel: the sky is drawn\n"
                                  "alone. Further still, or with the hole out of view, not even a star would move: unloaded.");
            ImGui::SliderFloat("Tolerance", &m_mode.farPixels, 0.25f, 8.0f, "%.2f px", ImGuiSliderFlags_Logarithmic);
            {
                const char* names[] = {"traced", "sky only (point lens ignored)", "unloaded"};
                ui::Readout("Distance      : %.4g M   [%s%s]", m_far.dist, names[std::clamp(m_far.tier, 0, 2)],
                            m_far.culled ? ", out of view" : "");
                ui::Readout("Sky only from : %.4g M", m_far.skyDist);
                ui::Readout("Unloaded from : %.4g M", m_far.unloadDist);
            }

            ImGui::SeparatorText("Controls");
            ImGui::Checkbox(m_binds.Label("Lock camera and scene", Action::Lock).c_str(), &m_mode.renderLock);
            ImGui::SameLine();
            if (RenderLocked())
                ImGui::TextColored(ui::Warn(), "LOCKED: %s", LockReason());
            else
                ImGui::TextDisabled("unlocked");

            ImGui::SeparatorText("GPU budget for jobs");
            GpuShareSlider("GPU share");
            BudgetSlider("Job chunk budget", m_jobs.jobBudgetMs, kJobBudgetMs);
            ImGui::SetItemTooltip("GPU time per submission during a background job. Hard cap 1000 ms (the Windows GPU watchdog is 2 s).");
            BudgetSlider("Render chunk budget", m_jobs.liveBudgetMs, kLiveBudgetMs);
            ImGui::SetItemTooltip("GPU time per frame while render mode traces. Smaller keeps the window responsive.");
            if (!m_jobs.status.empty())
                ImGui::TextWrapped("%s", m_jobs.status.c_str());
            EndPanelGroup();
        }

        // ── Black Hole tab (hidden in Sky-only mode) ───────────────────────
        if (BeginPanelGroup("Black Hole", "Black Hole|Disk|Objects|Sky|Camera"))
        {
            ImGui::BeginDisabled(RenderLocked());
            auto& p = m_blackHole.Params();
            auto mass = static_cast<float>(p.mass);
            auto spin = static_cast<float>(p.spin / p.mass); // display as a/M

            // No change flag here: PrepareTrace compares the uploaded parameter block every
            // frame and restarts the preview and the full render on any edit.
            if (PageIs("Black Hole")) {
            if (ImGui::SliderFloat("Mass M",         &mass,  0.1f,   10.0f))   { p.mass = mass; }
            ImGui::SetItemTooltip("%s", "Scale only: vacuum Kerr is scale-free, every length and time is in units of M.");
            // |a/M| <= 0.998: the Thorne (1974) limit. A hole spun up by its own accretion
            // disk saturates there, because photons from the disk carry counter-torque.
            // a/M = 1 exactly is the extremal hole nothing astrophysical can reach.
            if (ImGui::SliderFloat("Spin a/M",        &spin, -0.998f, 0.998f)) { p.spin = spin * p.mass; }
            ImGui::SetItemTooltip("%s", "Limit 0.998 = Thorne limit: the most an accretion disk can spin a hole up.");
            }
            if (PageIs("Sky")) {
            ImGui::Checkbox("Generated sky (physical starfield)", &p.skyProcedural);
            ImGui::SetItemTooltip("On: the sky is the physical starfield, computed per ray (unlimited resolution, stars\n"
                                  "stay points under lensing). Off: sample the cubemap (a loaded sky file).\n"
                                  "The old procedural sky is deprecated and no longer drawn.");
            }
            if (PageIs("Disk")) {
            ImGui::SeparatorText("Accretion disk");
            bool diskOn = p.diskEnabled;
            if (ImGui::Checkbox("Disk enabled", &diskOn)) { p.diskEnabled = diskOn; }
            auto din = static_cast<float>(p.diskInnerRadius);
            auto dout = static_cast<float>(p.diskOuterRadius);
            // A thin disk cannot extend inside the innermost stable circular orbit: there
            // are no stable orbits there, gas plunges in a fraction of an orbit and barely
            // radiates. The shading assumes Keplerian circular motion, which is only true
            // outside the ISCO - so the ISCO (which depends on spin) is the floor.
            const float isco = static_cast<float>(p.IscoRadius());
            if (din < isco) { din = isco; p.diskInnerRadius = din; }   // spin moved the ISCO
            if (ImGui::SliderFloat("Disk inner", &din, isco, 20.0f))  { p.diskInnerRadius = std::max(din, isco); }
            ImGui::SetItemTooltip("%s", "Floor = ISCO for the current spin. Inside it gas plunges instead of orbiting.");
            const float outMin = static_cast<float>(p.diskInnerRadius) + 2.0f;
            if (dout < outMin) { dout = outMin; p.diskOuterRadius = dout; }
            if (ImGui::SliderFloat("Disk outer", &dout, outMin, 60.0f)) { p.diskOuterRadius = std::max(dout, outMin); }
            ImGui::SetItemTooltip("%s", "Real disks reach 1e3..1e5 M; 60 M is a render-cost cap, not a physical one.");

            ImGui::SeparatorText("Disk look");
            ImGui::SliderFloat("Peak temperature (K)", &p.diskPeakTempK, 1500.0f, 40000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
            ImGui::SetItemTooltip("%s", "Gas temperature at the emission peak. Real disks: ~1e4..1e5 K (quasars) up to ~1e7 K (X-ray binaries).\n"
                "Capped at 40000 K: beyond that the visible colour is the same saturated blue-white. Below ~1500 K it would not glow visibly.");
            ImGui::SliderFloat("Emission scale", &p.diskEmission, 0.1f, 20.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
            ImGui::SetItemTooltip("%s", "Radiance of the hottest gas before Doppler boosting. An exposure choice, not a physical limit.");
            ImGui::SliderFloat("Disk thickness (H/r)", &p.diskThickness, 0.0f, 0.3f, "%.3f");
            ImGui::SetItemTooltip("%s", "0 = infinitely thin sheet. Above 0 the disk is a 3D plasma volume with scale height H = (H/r) r:\n"
                "rays integrate emission and absorption through it, so thin gas is translucent and the edge-on disk has depth.\n"
                "Thin accretion disks: ~0.01..0.1. Slower to render than the sheet.");
            ImGui::BeginDisabled(p.diskThickness <= 0.0f);
            ImGui::SliderFloat("Plasma scattering", &p.diskScattering, 0.0f, 1.0f, "%.2f");
            ImGui::SetItemTooltip("%s", "Volume only. Electron scattering versus absorption in the gas (Thomson vs Kramers opacity).\n"
                "0 = absorbing blackbody gas. Higher = hot inner gas scatters: same brightness, but its light comes out\n"
                "at a higher colour temperature (bluer, milkier), while the cool outer gas stays an amber blackbody.");
            ImGui::EndDisabled();
            ImGui::SliderFloat("Higher-order ring gain", &p.photonRingGain, 1.0f, 12.0f, "%.2fx", ImGuiSliderFlags_Logarithmic);
            ImGui::SetItemTooltip("%s", "Brightens disk light that has travelled around the hole. 1x keeps the physical emission model; higher values are an artistic exposure adjustment.");
            ImGui::SliderFloat("Structure contrast", &p.diskContrast, 0.0f, 1.0f);
            ImGui::SetItemTooltip("%s", "0 = featureless gas, 1 = full turbulent streaks and filaments.");
            ImGui::SliderFloat("Opacity", &p.diskOpacity, 0.0f, 2.0f);
            ImGui::SetItemTooltip("%s", "Optical thickness of the gas. 0 = fully transparent, 1 = default, 2 = nearly solid. It cannot be negative.");
            ImGui::SliderFloat("Shear winding", &p.diskWinding, 0.0f, 80.0f, "%.0f");
            ImGui::SetItemTooltip("%s", "How long differential rotation has been winding the gas, in radians of lag at the inner edge (26 = about 4 orbits).");
            ImGui::SliderFloat("Ring gap depth", &p.diskGapDepth, 0.0f, 1.0f);

            }
            if (PageIs("Objects")) {
            // No on/off checkboxes for the sun and the companion star; the brightness
            // slider is the switch (0 = none). The data model keeps the enable flag, so
            // timelines and scenarios that carry it still load the same.
            auto brightness = [&](const char* label, bool& on, float& radiance) {
                float v = on ? radiance : 0.0f;
                if (ImGui::SliderFloat(label, &v, 0.0f, 20000.0f, v > 0.0f ? "%.0f" : "off", ImGuiSliderFlags_Logarithmic))
                {
                    on = v >= 1.0f;
                    if (on) radiance = v;
                }
            };
            ImGui::SeparatorText("Nearby sun");
            ImGui::BeginDisabled(!p.skyProcedural);
            brightness("Sun brightness", p.sunEnabled, p.sunRadiance);
            ImGui::SetItemTooltip("%s", "Disc brightness relative to scene white; drag to the left end to remove the sun. An exposure choice:\n"
                "the real Sun outshines the night sky by ~1e9.\n"
                "A star close enough to show a disc. It is lensed as an extended source: arcs and rings of the same surface brightness.");
            ImGui::SliderFloat("Sun azimuth",   &p.sunAzimuthDeg,  -180.0f, 180.0f, "%.1f deg");
            ImGui::SliderFloat("Sun elevation", &p.sunElevationDeg, -89.0f,  89.0f, "%.1f deg");
            ImGui::SliderFloat("Sun diameter",  &p.sunDiameterDeg,  0.02f,  20.0f, "%.2f deg", ImGuiSliderFlags_Logarithmic);
            ImGui::SetItemTooltip("%s", "Angular diameter. 0.53 deg = the Sun from Earth; 0.02 deg = the Sun from the Kuiper belt.\n"
                "20 deg = a Sun-like star seen from ~3 stellar radii: closer than that a planet would be inside the corona.");
            ImGui::SliderFloat("Sun temperature (K)", &p.sunTempK, 2300.0f, 40000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
            ImGui::SetItemTooltip("%s", "Photosphere temperature. 2300 K = the coolest red dwarfs, 5772 K = the Sun, ~40000 K = the hottest O stars.");
            ImGui::EndDisabled();

            ImGui::SeparatorText("Scene object (solid, lit)");
            ImGui::Checkbox("Object enabled", &p.objEnabled);
            ImGui::SetItemTooltip("%s", "A solid shape placed in the curved scene: lensed, occluded by the disk, lit by the sun and the disk's glow.");
            const char* shapes[] = {"Sphere", "Box", "Torus", "Capsule", "Imported mesh"};
            ImGui::Combo("Shape", &p.objShape, shapes, 5);
            ImGui::InputText("Mesh file", m_files.meshPath, sizeof(m_files.meshPath));
            if (ImGui::SmallButton("Browse mesh..."))
            {
                const std::string picked = OpenMeshFileDialog();
                if (!picked.empty()) { std::snprintf(m_files.meshPath, sizeof(m_files.meshPath), "%s", picked.c_str()); LoadSceneMesh(picked); }
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Load mesh") && m_files.meshPath[0]) LoadSceneMesh(m_files.meshPath);
            ImGui::SetItemTooltip("%s", ".obj, .gltf or .glb. Geometry only (no textures yet). The model is centred and scaled to the object size.");
            if (!m_files.meshStatus.empty()) ImGui::TextWrapped("%s", m_files.meshStatus.c_str());
            if (p.objShape == 4) ImGui::TextDisabled("While the camera moves the preview shows a sphere; the mesh appears in the final render.");
            ImGui::SliderFloat("Object size (M)", &p.objHalfSizeM, 0.1f, 8.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
            ImGui::SetItemTooltip("%s", "Half-size in M. This is a PROP scale: 1 M at Sgr A* is ~6 million km. Real solid bodies are far below a pixel here.");
            {
                const float dMin = static_cast<float>(1.5 * p.OuterHorizon() / p.mass + 1.8 * p.objHalfSizeM);
                if (p.objDistanceM < dMin) { p.objDistanceM = dMin; }
                ImGui::SliderFloat("Object distance (M)", &p.objDistanceM, dMin, 200.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
                ImGui::SetItemTooltip("%s", "Floor keeps the whole object outside 1.5 horizon radii: nothing solid survives closer.");
            }
            ImGui::SliderFloat("Object azimuth",   &p.objAzimuthDeg,  -180.0f, 180.0f, "%.1f deg");
            ImGui::SliderFloat("Object elevation", &p.objElevationDeg, -89.0f,  89.0f, "%.1f deg");
            ImGui::SliderFloat("Object spin",      &p.objSpinDeg,     -180.0f, 180.0f, "%.1f deg");
            ImGui::SliderFloat("Object tilt",      &p.objTiltDeg,      -90.0f,  90.0f, "%.1f deg");
            ImGui::ColorEdit3("Object colour", p.objColor);

            ImGui::SeparatorText("Companion star (a body near the hole)");
            brightness("Star brightness", p.starEnabled, p.starRadiance);
            ImGui::SetItemTooltip("%s", "A star at a real position: rays hit it as a sphere, so it can pass in front of or behind the hole.\n"
                "Disc brightness relative to scene white; drag to the left end to remove the star.");
            ImGui::SliderFloat("Hole mass log10(M/Msun)", &p.bhLog10SolarMass, 5.0f, 10.0f, "%.2f");
            ImGui::SetItemTooltip("%s", "Sets the physical scale only. 6.6 = Sgr A*, 9.8 = M87*. Below ~1e5 Msun a star is thousands of M across;\n"
                "above ~1e8 Msun a Sun-like star is swallowed whole without being torn apart.");
            ImGui::SliderFloat("Star radius (Rsun)", &p.starRadiusSolar, 0.1f, 1000.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
            ImGui::SetItemTooltip("%s", "0.1 = red dwarf, 1 = the Sun, ~10 = B star, 100..1000 = red giants / supergiants.");
            ImGui::SliderFloat("Star temperature (K)", &p.starTempK, 2300.0f, 40000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
            {
                const float dMin = static_cast<float>(p.StarMinDistanceM());
                if (p.starDistanceM < dMin) { p.starDistanceM = dMin; }
                ImGui::SliderFloat("Star distance (M)", &p.starDistanceM, dMin, std::max(dMin * 1.5f, 200.0f), "%.1f", ImGuiSliderFlags_Logarithmic);
                ImGui::SetItemTooltip("%s", "Floor = the tidal disruption radius (or the ISCO if larger). Any closer and the hole tears the star apart.");
            }
            ImGui::SliderFloat("Star azimuth",   &p.starAzimuthDeg,  -180.0f, 180.0f, "%.1f deg");
            ImGui::SliderFloat("Star elevation", &p.starElevationDeg, -89.0f,  89.0f, "%.1f deg");
            ui::Readout("Star radius %.4g M | tidal radius %.3g M", p.StarRadiusM(), p.StarTidalRadiusM());

            }
            if (PageIs("Sky")) {
            ImGui::SeparatorText("Generated sky");
            ImGui::BeginDisabled(!p.skyProcedural);
            ImGui::SliderFloat("Night-sky exposure (EV)", &p.skyExposureEV, -30.0f, 4.0f, "%.1f stops");
            ImGui::SetItemTooltip("%s", "Brightness of the stars RELATIVE to the sun and the disk, in stops (each stop = 2x).\n"
                "-22 = realistic: the Sun outshines a bright star ~5e10 times, so with the disk or sun correctly\n"
                "exposed the stars vanish, as in real photos from space. 0 = cinematic: everything visible at once.");
            if (ImGui::SmallButton("Realistic (-22)")) { p.skyExposureEV = BlackHoleParams::kRealisticSkyEV; }
            ImGui::SameLine();
            if (ImGui::SmallButton("Cinematic (0)"))   { p.skyExposureEV = 0.0f; }
            ImGui::EndDisabled();
            if (!p.skyProcedural) ImGui::TextDisabled("(texture sky: these apply to the generated sky only)");

            ImGui::SeparatorText("Physical starfield");
            ImGui::BeginDisabled(!p.skyProcedural);
            ImGui::TextWrapped("Every point of light is a real star at a real distance: the local stellar population, "
                               "from red dwarfs to O supergiants, in a model galaxy with 3D dust. Stars too far to draw "
                               "one by one add up to the Milky Way glow.");
            ImGui::InputInt("Seed", &p.starfieldSeed);
            ImGui::SliderFloat("Starfield glow", &p.starfieldGlowGain, 0.0f, 4.0f);
            ImGui::SliderFloat("Starfield dust", &p.starfieldDustGain, 0.0f, 4.0f);
            ImGui::SliderFloat("Draw reach", &p.starfieldReach, 1.0f, 8.0f, "%.1f cells");
            ImGui::SetItemTooltip("%s", "How far stars are drawn one by one before they merge into the glow (in grid cells of each\n"
                "luminosity band). Higher = more individual stars, slower.");
            {
                float pos[3] = {p.starfieldPcX, p.starfieldPcY, p.starfieldPcZ};
                if (ImGui::DragFloat3("Position (pc)", pos, 0.05f, -20000.0f, 20000.0f, "%.2f"))
                {
                    p.starfieldPcX = pos[0]; p.starfieldPcY = pos[1]; p.starfieldPcZ = pos[2];
                }
            }
            ImGui::SetItemTooltip("%s", "Where the hole sits among the stars, in parsecs. Move it to travel between them.");
            ImGui::EndDisabled();
            }
            if (PageIs("Disk")) {
            ImGui::SeparatorText("Disk debug");
            const char* diskViews[] = {"Normal", "Redshift factor g (blue = blueshift)", "Relativistic shading OFF"};
            ImGui::Combo("Disk view", &p.diskDebug, diskViews, 3);
            {
                int od = p.diskDirection < 0 ? 1 : 0;
                const char* dirs[] = {"Counterclockwise (+Z)", "Clockwise"};
                if (ImGui::Combo("Orbit direction", &od, dirs, 2)) p.diskDirection = od == 1 ? -1 : 1;
                ImGui::SetItemTooltip("%s", "Which way the disk orbits, seen from above the spin axis (+Z). With the spin it decides\n"
                    "prograde (turning with the hole: smaller ISCO) or retrograde (against it: larger ISCO).\n"
                    "Moving the spin slider through 0 turns a prograde disk smoothly into a retrograde one.");
            }
            if (ImGui::SmallButton("Inner = ISCO")) { p.diskInnerRadius = p.IscoRadius(); }

            }
            if (PageIs("Camera")) {
            ImGui::SeparatorText("Camera observer");
            ImGui::SliderFloat("Hover", &p.cameraHover, 0.0f, 1.0f, "%.2f");
            ImGui::SetItemTooltip("%s", "Whose eyes the camera sees with. 0 = an observer falling freely inward (the default).\n"
                "1 = an observer hovering at fixed radius (ZAMO). Far from the hole they look the same; near the\n"
                "horizon the hovering camera sees the outside sky blueshifted and crushed into a small window.");
            ImGui::SliderFloat("Use flight velocity", &p.cameraVelocityBlend, 0.0f, 1.0f, "%.2f");
            ImGui::SetItemTooltip("%s", "Blend the observer above toward the camera's real 4-velocity from the timeline telemetry\n"
                "(trajectory sim). 1 = see exactly what the moving camera sees (aberration, Doppler).\n"
                "No effect without telemetry, or once the camera is moved off the timeline pose.");
            if (p.cameraVelocityBlend > 0.0f && p.cameraVel.x <= 0.0)
                ImGui::TextDisabled("(no 4-velocity at this pose: not applied)");
            ImGui::SliderFloat("Sky Doppler", &p.skyDoppler, 0.0f, 1.0f, "%.2f");
            ImGui::SetItemTooltip("%s", "Frequency shift of the starlight the camera receives, from its motion and from gravity.\n"
                "1 = physical: moving fast, the sky ahead turns bright and blue-white and the sky behind\n"
                "fades to black (each colour is shifted as a blackbody, T -> g T). 0 = the sky as authored.");

            }
            if (PageIs("Black Hole")) {
            ImGui::SeparatorText("Derived");
            ui::Readout("Horizon r+    : %.3f", p.OuterHorizon());
            ui::Readout("Influence r   : %.1f", p.InfluenceRadius());
            ui::Readout("ISCO r        : %.3f", p.IscoRadius());
            }

            ImGui::EndDisabled();
            EndPanelGroup();
        }

        // ── VR tab (only with a headset, real or simulated) ───────────────
        if (BeginPanelGroup("Flight"))
        {
            {
                bool fm = m_flight.on;
                ImGui::BeginDisabled(RenderLocked());
                if (ImGui::Checkbox(m_binds.Label("Thrusters", Action::Flight).c_str(), &fm)) SetFlightMode(fm);
                ImGui::SetItemTooltip("Opt-in. Keys push the ship instead of moving it, so speed persists; the mouse and the\n"
                                      "roll keys add spin. %s brakes, %s levels the horizon, the wheel changes the thrust.\n"
                                      "The flight HUD and the cockpit are shown in this mode only.",
                                      ImGui::GetKeyName(Key(Action::Brake)), ImGui::GetKeyName(Key(Action::Level)));
                ImGui::BeginDisabled(!m_flight.on);
                if (ImGui::Checkbox("Gravity acts on the ship", &m_flight.gravity)) m_flight.seeded = false;
                ImGui::SetItemTooltip("Opt-in. The ship follows a timelike geodesic of the hole: it falls, orbits and is dragged\n"
                                      "around a spinning hole. Thrust changes its momentum. Time is the ship's own (proper) time.\n"
                                      "The ship's attitude is not affected. The flight stops at the horizon.");
                ImGui::SliderFloat("Thrust", &m_flight.thrust, 0.0005f, 2.0f, "%.4f c^2/M", ImGuiSliderFlags_Logarithmic);
                ImGui::SliderFloat("Time rate", &m_flight.timeRate, 0.1f, 100.0f, "%.1f M per second", ImGuiSliderFlags_Logarithmic);
                ImGui::SetItemTooltip("Ship time that passes per real second. An orbit at r = 10 M takes about 200 M.");
                ImGui::SliderFloat("Spin damping", &m_flight.spinDamping, 0.0f, 8.0f, "%.1f /s");
                ImGui::SetItemTooltip("How hard stabilised RCS damps the ship's spin.");
                ImGui::Checkbox(m_binds.Label("Stabilised RCS", Action::Stabilize).c_str(), &m_flight.stabilize);
                ImGui::SetItemTooltip("On: the ship cancels its own spin. Off: it keeps turning until you counter it.");
                ImGui::Checkbox("See from the ship's frame", &m_flight.shipView);
                ImGui::SetItemTooltip("Renders with the ship's 4-velocity: aberration and Doppler shift from its motion.");
                ImGui::SliderFloat("Mouse authority", &m_flight.mouse, 0.5f, 12.0f, "%.1f");
                if (ImGui::Button("Stop ship")) StopShip();
                ImGui::SameLine();
                {
                    char sp[96];   // a 48-char number plus " c (gamma ...)" or a unit
                    const units::Value vs = HudSpeed(FlightSpeed());
                    const double eps = m_flight.SpeedDeficit(m_camera, m_blackHole.Params());
                    if (std::strcmp(vs.unit, "c") == 0 && eps < 0.1)
                    {
                        char num[48];
                        units::FormatFractionOfC(num, sizeof(num), 1.0 - eps, eps);
                        std::snprintf(sp, sizeof(sp), "%s c (gamma %.4g)", num, m_flight.Gamma(m_camera, m_blackHole.Params()));
                    }
                    else
                        units::FormatWithUnit(sp, sizeof(sp), vs);
                    ui::Readout("speed %s   ship time %.1f M", sp, m_flight.tau);
                    {
                        static const char* const tiers[] = {"universe", "galaxy", "star system", "body"};
                        const DVec3 gp = m_nav.GalaxyPositionPc();
                        ui::Readout("%s tier   %.1f pc from the galactic centre", tiers[static_cast<int>(m_nav.CurrentTier())],
                                    glm::length(gp));
                    }
                    DrawNearestStars();
                }
                ImGui::EndDisabled();
                ImGui::EndDisabled();
                ImGui::Checkbox("Corner HUD", &m_hud.showCorner);
                ImGui::SetItemTooltip("Speed, position and ship time in the corners. Switched on with flight mode.");
                ImGui::Checkbox(m_binds.Label("Cockpit overlay", Action::Cockpit).c_str(), &m_hud.showCockpit);
                ImGui::SetItemTooltip("Pitch ladder, heading and the other cockpit instruments. Switched on with flight mode.");
                const char* frames[] = {"Disk plane", "The hole (like a planet)"};
                ImGui::Combo(m_binds.Label("HUD reference", Action::HudFrame).c_str(), &m_flight.hudFrame, frames, 2);
                ImGui::SetItemTooltip("What the pitch ladder, heading and Level (V) refer to. 'The hole': down is toward the\n"
                                      "hole, the zero line is the local horizon, heading is from north (the spin axis).");
                ImGui::Combo("Distance units", &m_hud.distUnit, units::DistNames(), static_cast<int>(units::Dist::Count));
                ImGui::SetItemTooltip("HUD and status bar distances. M = GM/c^2 of the hole (the scene's own unit);\n"
                                      "physical units follow from the hole's mass (Companion star page). Auto keeps M\n"
                                      "within 1000 M of the hole, then km, AU, light-years, then pc, kpc, Mpc, Gpc.");
                ImGui::Combo("Speed units", &m_hud.speedUnit, units::SpeedNames(), static_cast<int>(units::Speed::Count));
                ImGui::SetItemTooltip("HUD speeds. Auto: c from 1 %% of light speed, else km/s, else m/s.");
            }
            EndPanelGroup();
        }
        if (m_vr.IsActive() && BeginPanelGroup("VR"))
        {
            DrawVRPanel();
            EndPanelGroup();
        }

        // ── Camera tab ────────────────────────────────────────────────────
        if (BeginPanelGroup("Camera"))
        {
            bool isOrbit = m_camera.GetMode() == CameraMode::Orbit;
            ui::Readout("Mode: %s", isOrbit ? "Orbit" : "Free-fly");
            ui::Readout("[%s] Free-fly  [%s] Orbit", ImGui::GetKeyName(Key(Action::FreeFly)), ImGui::GetKeyName(Key(Action::Orbit)));
            if (isOrbit)
                ui::Readout("Left drag: rotate  Right drag: pan  Wheel: zoom");
            else
                ui::Readout("Mouse: look  %s%s%s%s: move  %s / %s: up / down  %s: faster",
                            ImGui::GetKeyName(Key(Action::Forward)), ImGui::GetKeyName(Key(Action::Left)),
                            ImGui::GetKeyName(Key(Action::Back)), ImGui::GetKeyName(Key(Action::Right)),
                            ImGui::GetKeyName(Key(Action::Up)), ImGui::GetKeyName(Key(Action::Down)),
                            ImGui::GetKeyName(Key(Action::Sprint)));

            // ---- Detailed pose readout ----
            const BlackHoleParams& bp = m_blackHole.Params();
            const DVec3  pos   = m_camera.GetWorldPosition();
            const DVec3  rel   = pos - bp.center;                 // hole-relative (KS Cartesian, spin along +Z)
            const double M     = bp.mass, a = bp.spin;
            const double A     = glm::dot(rel, rel) - a * a;
            const double r     = std::sqrt(std::max(0.5 * (A + std::sqrt(A * A + 4.0 * a * a * rel.z * rel.z)), 0.0));
            const double rH    = bp.OuterHorizon();
            const double cosT  = r > 0.0 ? std::clamp(rel.z / r, -1.0, 1.0) : 0.0;
            const double rErgo = M + std::sqrt(std::max(M * M - a * a * cosT * cosT, 0.0));
            const DMat4  invV  = glm::inverse(m_camera.GetViewMatrix());
            const DVec3  right = DVec3(invV[0]), up = DVec3(invV[1]), fwd = -DVec3(invV[2]);
            const DQuat  q     = glm::quat_cast(glm::dmat3(invV));
            const double yaw = m_camera.GetYaw(), pitch = m_camera.GetPitch(), roll = m_camera.GetRoll();
            const double deg = 180.0 / PI;

            ImGui::SeparatorText("Position");
            ui::Readout("World      (%.6f, %.6f, %.6f)", pos.x, pos.y, pos.z);
            ui::Readout("Hole-rel.  (%.6f, %.6f, %.6f)", rel.x, rel.y, rel.z);
            ui::Readout("|xyz|      %.6f M", glm::length(rel));
            ui::Readout("Kerr r     %.6f M   (r/r+ = %.5f)", r, r / std::max(rH, 1e-12));
            ui::Readout("r - r+     %.6f M   (horizon r+ = %.5f)", r - rH, rH);
            ui::Readout("Ergosphere r_E = %.5f here: %s", rErgo, r < rErgo ? "INSIDE" : "outside");
            ui::Readout("Above disk plane z = %+.6f M", rel.z);
            ui::Readout("Latitude   %+.4f deg   azimuth %+.4f deg",
                        90.0 - std::acos(cosT) * deg, std::atan2(rel.y, rel.x) * deg);

            ImGui::SeparatorText("Rotation");
            ui::Readout("Yaw %+.4f  Pitch %+.4f  Roll %+.4f deg", yaw * deg, pitch * deg, roll * deg);
            ui::Readout("Forward  (%+.6f, %+.6f, %+.6f)", fwd.x, fwd.y, fwd.z);
            ui::Readout("Right    (%+.6f, %+.6f, %+.6f)", right.x, right.y, right.z);
            ui::Readout("Up       (%+.6f, %+.6f, %+.6f)", up.x, up.y, up.z);
            ui::Readout("Quat wxyz (%+.6f, %+.6f, %+.6f, %+.6f)", q.w, q.x, q.y, q.z);
            {
                const double rl = glm::length(rel);
                const double toHole = rl > 0.0 ? glm::dot(fwd, -rel / rl) : 0.0;
                ui::Readout("Angle to hole centre %.3f deg", std::acos(std::clamp(toHole, -1.0, 1.0)) * deg);
            }
            ui::Readout("FOV (vertical) %.3f deg", m_camera.GetFovY() * deg);
            if (isOrbit)
            {
                const DVec3 t = m_camera.GetTarget();
                ui::Readout("Orbit target (%.6f, %.6f, %.6f)", t.x, t.y, t.z);
                ui::Readout("Orbit distance %.6f  az %+.4f  el %+.4f deg", m_camera.GetDistance(),
                            m_camera.GetAzimuth() * deg, m_camera.GetElevation() * deg);
            }
            ui::Readout("Observer hover %.2f", bp.cameraHover);

            // ---- Trajectory-sim telemetry of the current timeline sample ----
            if (const TimelineTelemetry* tm = CurrentTelemetry())
            {
                // Plain decimals in the readable range, scientific notation outside it.
                auto num = [](double v) -> std::string {
                    if (!std::isfinite(v))
                        return "n/a";
                    char b[48];
                    const double av = std::abs(v);
                    std::snprintf(b, sizeof(b), (av != 0.0 && (av >= 1e5 || av < 1e-2)) ? "%.3e" : "%.3f", v);
                    return b;
                };
                ImGui::SeparatorText("Telemetry");
                ui::Readout("Sample t = %.4f s", m_player.sampleTime);
                if (std::isfinite(tm->speedLocal) || std::isfinite(tm->gamma))
                {
                    // 1 - v/c keeps its digits when v -> c.
                    const double gm = tm->gamma;
                    const std::string oneMinus = (std::isfinite(gm) && gm > 1.0)
                                               ? num(1.0 / (gm * gm * (1.0 + std::sqrt(1.0 - 1.0 / (gm * gm)))))
                                               : num(1.0 - tm->speedLocal);
                    ui::Readout("Speed (vs ZAMO)  v/c %s   gamma %s   (1 - v/c %s)",
                                num(tm->speedLocal).c_str(), num(gm).c_str(), oneMinus.c_str());
                }
                if (std::isfinite(tm->properAccel_g))
                    ui::Readout("Proper accel.    %s g", num(tm->properAccel_g).c_str());
                if (std::isfinite(tm->tidal_g))
                {
                    std::string across = "subject";
                    if (m_timeline.subject.valid && std::isfinite(m_timeline.subject.sizeM))
                        across = num(m_timeline.subject.sizeM) + " m"
                               + (m_timeline.subject.name.empty() ? "" : " (" + m_timeline.subject.name + ")");
                    ui::Readout("Tidal            %s g across %s", num(tm->tidal_g).c_str(), across.c_str());
                    if (glm::length(tm->tidalAxis) > 0.0)
                    {
                        const DVec3 ax = tm->tidalAxis;
                        ui::Readout("  stretch axis   (%+.4f, %+.4f, %+.4f)  screen (R %+.3f, U %+.3f, F %+.3f)",
                                    ax.x, ax.y, ax.z, glm::dot(ax, right), glm::dot(ax, up), glm::dot(ax, fwd));
                    }
                }
                if (std::isfinite(tm->radiationFlux_Wm2))
                    ui::Readout("Radiation        %s W/m2", num(tm->radiationFlux_Wm2).c_str());
                if (std::isfinite(tm->temperatureK))
                    ui::Readout("Temperature      %s K", num(tm->temperatureK).c_str());
                if (std::isfinite(tm->thrust))
                    ui::Readout("Thrust           %.0f %%", std::clamp(tm->thrust, 0.0, 1.0) * 100.0);
                if (tm->hasU)
                    ui::Readout("u^mu (%+.6g, %+.6g, %+.6g, %+.6g)%s", tm->u.x, tm->u.y, tm->u.z, tm->u.w,
                                bp.cameraVelocityBlend > 0.0f ? "  [rendering from it]" : "");
            }
            else if (m_player.sampleHasTelemetry)
            {
                ImGui::SeparatorText("Telemetry");
                ImGui::TextDisabled("(camera moved off the timeline pose)");
            }

            // Full-precision pose as a timeline key, ready to paste into a timeline JSON / a chat.
            if (ImGui::Button("Copy pose (timeline key JSON)"))
            {
                char buf[512];
                std::snprintf(buf, sizeof(buf),
                              "{\"pos\": [%.17g, %.17g, %.17g], \"yaw\": %.17g, \"pitch\": %.17g, "
                              "\"roll\": %.17g, \"fovY\": %.17g}",
                              pos.x, pos.y, pos.z, yaw, pitch, roll, m_camera.GetFovY());
                ImGui::SetClipboardText(buf);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Copies the exact camera pose (world position, yaw/pitch/roll in radians, FOV)\n"
                                  "in the timeline key format.");
            EndPanelGroup();
        }

        // Timeline tab
        if (BeginPanelGroup("Timeline"))
        {
            DrawTimelinePanel();
            EndPanelGroup();
        }

        // ── Sky tab ───────────────────────────────────────────────────────
        if (BeginPanelGroup("Sky"))
        {
            ImGui::BeginDisabled(RenderLocked());
            DrawSkyPanel();
            ImGui::EndDisabled();
            EndPanelGroup();
        }

        // ── Post FX tab ───────────────────────────────────────────────────
        if (BeginPanelGroup("Post FX"))
        {
            // Realtime GPU post FX. The CPU grade of a finished frame lives in render mode.
            DrawVRPostPanel();
            EndPanelGroup();
        }

        // ── Stats tab ─────────────────────────────────────────────────────
        if (BeginPanelGroup("Stats"))
        {
            float dt = m_timer.DeltaTime();
            ui::Readout("FPS   : %.1f", dt > 0.f ? 1.f / dt : 0.f);
            ui::Readout("Frame : %.2f ms", dt * 1000.f);

            ImGui::SeparatorText("GPU");
            for (auto& [name, ms] : m_renderer.GetTimestamps().GetAllTimesMs())
                ui::Readout("%-20s %.2f ms", name.c_str(), ms);

            EndPanelGroup();
        }


    }

    EndSidePanel();

    DrawJobOverlay();
}

void Application::StartQuickRender()
{
    if (m_vr.IsActive() || JobActive() || m_shell.ui == UiState::Render || m_shell.ui == UiState::Startup)
        return;
    if (m_mode.quickFull)                    // pressed again: back to the preview
    {
        m_mode.quickFull = false;
        m_mode.lastChangeTime = glfwGetTime();
        return;
    }
    m_mode.quickFull = true;
}

GpuPostContext Application::PostContext()
{
    GpuPostContext c;
    c.device      = m_renderer.GetDevice();
    c.allocator   = m_renderer.GetAllocator();
    c.descriptors = &m_renderer.GetDescriptorAllocator();
    c.cache       = &m_renderer.GetPipelineCache();
    c.queue       = m_renderer.GetGraphicsQueue();
    c.queueFamily = m_renderer.GetQueueFamily();
    return c;
}

// GPU post FX for the realtime preview: the same chain the VR eyes use, reading the
// shared storage image. Re-created whenever that image is (resize, render size).
void Application::InitLivePost()
{
    if (m_vr.IsActive())
        return;                         // VR has its own per-eye chain
    VkDevice device = m_renderer.GetDevice();
    if (m_live.livePostReady)
    {
        vkDeviceWaitIdle(device);
        m_live.livePost.Shutdown();
        m_live.fullPost.Shutdown();
        m_live.shownPost = nullptr;
        m_live.livePostReady = false;
    }
    m_live.livePost.Init(PostContext(), m_renderer.GetRenderExtent(), m_renderer.GetStorageImageView());
    m_live.fullPost.Init(PostContext(), m_tile.GetExtent(), m_tile.GetHdrColorView());
    m_live.fullPostValid = false;
    m_live.livePostReady = true;
    m_live.livePostValid = false;
    m_live.previewFullFrames = 0;
}

// ==========================================================================
// Offscreen render size for jobs
// ==========================================================================
// A job started from the GUI may render at a size other than the window's (a 4K
// still from a 1080p window). The override is applied when the job starts and
// removed when it ends; both re-create the render targets.
void Application::BeginJobRenderSize()
{
    m_jobs.sizeApplied = false;
    if (m_jobs.renderW == 0 || m_jobs.renderH == 0 || m_vr.IsActive() || m_renderer.HasRenderExtentOverride())
        return;
    const VkExtent2D want{static_cast<uint32_t>(std::clamp(m_jobs.renderW, 16, 16384)),
                          static_cast<uint32_t>(std::clamp(m_jobs.renderH, 16, 16384))};
    if (m_renderer.SetRenderExtent(want))
        HandleResize();
    m_jobs.sizeApplied = true;
    LOG_INFO("Render job: offscreen at {}x{}", want.width, want.height);
}

void Application::EndJobRenderSize()
{
    if (!m_jobs.sizeApplied)
        return;
    m_jobs.sizeApplied = false;
    if (m_renderer.SetRenderExtent({0, 0}))
        HandleResize();
}

// ==========================================================================
// Render lock
// ==========================================================================
bool Application::Scripted() const
{
    return m_jobs.headless.kind != HeadlessRequest::Kind::None || EnvString("BHR_SHOT") != nullptr;
}

bool Application::RenderLocked() const
{
    return m_mode.renderLock || JobActive() || m_shell.ui == UiState::Render;
}

const char* Application::LockReason() const
{
    if (JobActive())       return m_jobs.job.kind == RenderJob::Kind::Sequence ? "sequence render" : "background render";
    if (m_shell.ui == UiState::Render) return "render mode";
    if (m_mode.renderLock)      return "user lock (L)";
    return "";
}

// ==========================================================================
// Full-render quality
// ==========================================================================
FullQuality Application::EffectiveQuality() const
{
    if (!JobActive() && m_mode.renderMode == RenderMode::Progressive)
        return m_mode.quickQuality;          // quick render / idle refine
    return m_mode.fullQuality;
}

int Application::CurrentTraceSsaa() const
{
    if (EffectiveQuality() == FullQuality::Draft)
        return 1;
    return std::clamp(m_blackHole.Params().ssaaSamples, 1, 16);
}

// ==========================================================================
// Calibration cache: learned ms per trace unit per cost class, per
// GPU / resolution / quality, so a job's first frames are already full size.
// ==========================================================================
namespace {
constexpr const char* kCalibrationFile = "calibration.json";

std::string CalibrationKey(const std::string& gpu, VkExtent2D ext, int ssaa, const BlackHoleParams& p)
{
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s|%ux%u|ssaa%d|steps%d|h%.4g",
                  gpu.c_str(), ext.width, ext.height, ssaa, p.maxSteps, static_cast<double>(p.stepSize));
    return buf;
}

nlohmann::json ReadCalibration()
{
    std::ifstream f(kCalibrationFile);
    if (!f) return nlohmann::json::object();
    try
    {
        nlohmann::json j = nlohmann::json::parse(f);
        return j.is_object() ? j : nlohmann::json::object();
    }
    catch (...) { return nlohmann::json::object(); }
}
} // namespace

void Application::SeedCalibration()
{
    const int ssaa = CurrentTraceSsaa();
    const std::string key = CalibrationKey(m_tile.GetGpuName(), m_tile.GetExtent(), ssaa, m_blackHole.Params());
    const nlohmann::json j = ReadCalibration();
    auto it = j.find(key);
    if (it == j.end() || !it->is_object())
    {
        LOG_INFO("Calibration: no entry for '{}', the first frames measure the GPU", key);
        return;
    }
    double ms[TileRenderer::kCostClasses] = {};
    const char* names[TileRenderer::kCostClasses] = {"far", "near", "ring"};
    for (int c = 0; c < TileRenderer::kCostClasses; ++c)
        ms[c] = it->value(names[c], 0.0);
    MonotoneUnitCosts(ms, TileRenderer::kCostClasses);
    m_tile.SeedUnitCosts(ms, ssaa);
    LOG_INFO("Calibration: seeded '{}' (far {:.3f} near {:.3f} ring {:.3f} ms/unit)", key, ms[0], ms[1], ms[2]);
}

void Application::SaveCalibration()
{
    if (m_tile.GetCostSsaa() <= 0)
        return;
    nlohmann::json j = ReadCalibration();
    const std::string key = CalibrationKey(m_tile.GetGpuName(), m_tile.GetExtent(), m_tile.GetCostSsaa(),
                                           m_blackHole.Params());
    nlohmann::json e = j.contains(key) && j[key].is_object() ? j[key] : nlohmann::json::object();
    const char* names[TileRenderer::kCostClasses] = {"far", "near", "ring"};
    bool any = false;
    double costs[TileRenderer::kCostClasses];
    for (int c = 0; c < TileRenderer::kCostClasses; ++c)
        costs[c] = m_tile.GetUnitCostMs(c);
    MonotoneUnitCosts(costs, TileRenderer::kCostClasses);     // never store a class cheaper than a nearer-to-sky one
    for (int c = 0; c < TileRenderer::kCostClasses; ++c)
    {
        if (costs[c] > 0.0) { e[names[c]] = costs[c]; any = true; }
    }
    if (!any)
        return;
    e["unitPixels"] = m_tile.GetUnitPixels();
    if (m_tile.GetPixelsPerSecond() > 0.0)
        e["pxPerSecGpu"] = m_tile.GetPixelsPerSecond();
    j[key] = e;
    std::ofstream f(kCalibrationFile);
    if (f)
        f << j.dump(2);
}

// ==========================================================================
// Render jobs (background still and sequence)
// ==========================================================================
// What every job start shares: the render size override, a fresh job record, playback
// stopped, full mode at the chosen quality and the calibration seed. A full render of that
// quality already on screen (finished or tracing) is kept: the main loop only restarts on
// an actual mode / quality change.
void Application::BeginJob(RenderJob::Kind kind, const std::string& path, bool exitWhenDone)
{
    BeginJobRenderSize();
    m_jobs.job              = RenderJob{};
    m_jobs.job.kind         = kind;
    m_jobs.job.path         = path;
    m_jobs.job.exitWhenDone = exitWhenDone;
    m_jobs.job.restoreMode  = m_mode.renderMode;
    m_jobs.job.start        = std::chrono::steady_clock::now();
    m_jobs.job.gpuMsBase    = m_tile.GetGpuMsTotal();
    m_player.playing   = false;
    m_player.recording = false;
    m_mode.renderMode = RenderMode::Full;
    SeedCalibration();
}

void Application::RequestExit(int exitCode)
{
    m_jobs.exitCode = exitCode;
    glfwSetWindowShouldClose(m_window.GetHandle(), GLFW_TRUE);
}

void Application::StartStillJob(const std::string& path, bool exitWhenDone)
{
    if (JobActive())
        return;
    BeginJob(RenderJob::Kind::Still, path, exitWhenDone);
    m_jobs.status = "Rendering " + path;
    LOG_INFO("Render job: still -> {} ({} quality, GPU share {:.0f} %)", path,
             m_mode.fullQuality == FullQuality::Draft ? "draft" : "final", m_jobs.dutyCycle * 100.0);
}

void Application::StartSequenceJob(const std::string& dir, const std::string& name, bool exitWhenDone)
{
    if (JobActive())
        return;
    if (m_timeline.Empty())
    {
        m_jobs.status = "Sequence: the timeline has no keys";
        LOG_ERROR("Render job: {}", m_jobs.status);
        if (exitWhenDone) RequestExit(2);
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    BeginJob(RenderJob::Kind::Sequence, dir, exitWhenDone);
    m_jobs.job.name         = name.empty() ? std::string("frame") : name;
    m_jobs.job.frameCount   = m_timeline.FrameCount();
    m_jobs.job.skipExisting = m_timelineUi.seqSkipExisting;
    m_jobs.status = "Rendering sequence into " + dir;
    LOG_INFO("Render job: sequence of {} frames ({:.3f} s at {} fps) -> {}/{}_NNNNN.exr", m_jobs.job.frameCount,
             m_timeline.Duration(), m_timeline.fps, dir, m_jobs.job.name);
}

std::string Application::SequenceFramePath(int frame) const
{
    char file[64];
    std::snprintf(file, sizeof(file), "_%05d.exr", frame);
    return (std::filesystem::path(m_jobs.job.path) / (m_jobs.job.name + file)).string();
}

std::string Application::JobMetadata(double timelineTime) const
{
    nlohmann::json j = MetadataJson();
    j["job"] = {
        {"kind",         m_jobs.job.kind == RenderJob::Kind::Sequence ? "sequence" : "still"},
        {"quality",      EffectiveQuality() == FullQuality::Draft ? "draft" : "final"},
        {"tracedSsaa",   CurrentTraceSsaa()},
        {"traceSeconds", m_tile.GetTraceSeconds()},
        {"gpu",          m_tile.GetGpuName()},
    };
    if (m_jobs.job.kind == RenderJob::Kind::Sequence)
    {
        j["job"]["frame"]      = m_jobs.job.frame;
        j["job"]["frameCount"] = m_jobs.job.frameCount;
        j["job"]["time"]       = timelineTime;
        j["job"]["fps"]        = m_timeline.fps;
    }
    return j.dump(2);
}

void Application::FinishJob(bool ok, const std::string& message)
{
    SaveCalibration();
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_jobs.job.start).count();
    m_jobs.status = message + (ok ? "" : " (FAILED)");
    LOG_INFO("Render job: measured trace GPU time {:.0f} ms over {:.1f} s wall (GPU share target {:.0f} %)",
             m_tile.GetGpuMsTotal() - m_jobs.job.gpuMsBase, secs, m_jobs.dutyCycle * 100.0);
    if (ok) LOG_INFO("Render job done in {:.1f} s: {}", secs, message);
    else    LOG_ERROR("Render job failed after {:.1f} s: {}", secs, message);

    const bool exitWhenDone = m_jobs.job.exitWhenDone;
    EndJobRenderSize();
    if (!m_jobs.job.headless)
    {
        m_mode.renderMode  = m_jobs.job.restoreMode;
    }
    m_jobs.job = RenderJob{};
    if (exitWhenDone)
        RequestExit(ok ? 0 : 2);
}

void Application::JobPreFrame()
{
    if (!JobActive())
        return;
    if (m_jobs.job.kind == RenderJob::Kind::Still)
    {
        m_jobs.job.armed = true;
        return;
    }
    if (m_jobs.job.armed)
        return;

    // Sequence: pose the next frame that still needs rendering.
    while (m_jobs.job.frame < m_jobs.job.frameCount && m_jobs.job.skipExisting
           && std::filesystem::exists(SequenceFramePath(m_jobs.job.frame)))
    {
        ++m_jobs.job.frame;
        ++m_jobs.job.framesSkipped;
    }
    if (m_jobs.job.frame >= m_jobs.job.frameCount)
    {
        char msg[256];
        std::snprintf(msg, sizeof(msg), "Sequence done: %d frames written, %d existing skipped -> %s",
                      m_jobs.job.framesWritten, m_jobs.job.framesSkipped, m_jobs.job.path.c_str());
        FinishJob(true, msg);
        return;
    }
    ApplyTimelineSample(static_cast<double>(m_jobs.job.frame) / std::max(1e-6, m_timeline.fps));
    m_tile.Restart();
    m_jobs.job.armed     = true;
    m_jobs.job.rateClock = {};
}

void Application::JobPostFrame()
{
    if (!JobActive() || !m_jobs.job.armed)
        return;

    // Wall-clock trace rate (pixels/s including the duty-cycle idle) for the ETA.
    {
        const auto     now = std::chrono::steady_clock::now();
        const uint64_t px  = m_tile.GetTracedPixels();
        if (m_jobs.job.rateClock == std::chrono::steady_clock::time_point{} || px < m_jobs.job.ratePixels)
        {
            m_jobs.job.rateClock  = now;
            m_jobs.job.ratePixels = px;
        }
        else
        {
            const double dt = std::chrono::duration<double>(now - m_jobs.job.rateClock).count();
            if (dt >= 0.5)
            {
                const double inst = static_cast<double>(px - m_jobs.job.ratePixels) / dt;
                m_jobs.job.rateEma    = (m_jobs.job.rateEma <= 0.0) ? inst : 0.7 * m_jobs.job.rateEma + 0.3 * inst;
                m_jobs.job.rateClock  = now;
                m_jobs.job.ratePixels = px;
            }
        }
    }

    if (m_mode.lastEffectiveMode != RenderMode::Full || !m_tile.IsComplete())
        return;

    if (m_jobs.job.kind == RenderJob::Kind::Still)
    {
        std::error_code ec;
        const auto parent = std::filesystem::path(m_jobs.job.path).parent_path();
        if (!parent.empty())
            std::filesystem::create_directories(parent, ec);
        const bool ok = WriteCaptureExr(m_jobs.job.path, JobMetadata(0.0));
        char msg[512];
        std::snprintf(msg, sizeof(msg), "Wrote %s (traced in %.1f s)", m_jobs.job.path.c_str(), m_tile.GetTraceSeconds());
        FinishJob(ok, ok ? std::string(msg) : "Could not write " + m_jobs.job.path);
        return;
    }

    // Sequence frame finished.
    const std::string path = SequenceFramePath(m_jobs.job.frame);
    const double t = static_cast<double>(m_jobs.job.frame) / std::max(1e-6, m_timeline.fps);
    if (!WriteCaptureExr(path, JobMetadata(t)))
    {
        FinishJob(false, "Could not write " + path);
        return;
    }
    m_jobs.job.frameSecondsSum += m_tile.GetTraceSeconds();
    ++m_jobs.job.framesWritten;
    LOG_INFO("Sequence frame {}/{} -> {} ({:.1f} s; readback {:.0f} ms, save {:.0f} ms)", m_jobs.job.frame + 1,
             m_jobs.job.frameCount, path, m_tile.GetTraceSeconds(), m_jobs.lastReadbackMs, m_jobs.lastSaveMs);
    ++m_jobs.job.frame;
    m_jobs.job.armed = false;
}

void Application::ThrottleGpu()
{
    // Windows has no hard GPU share cap, so the job leaves the GPU idle
    // for part of every frame: the loop period is stretched to gpuMs / duty.
    if (!JobActive())
        return;
    const double d = std::clamp(m_jobs.dutyCycle, 0.05, 1.0);
    if (d >= 0.999)
        return;
    // Token bucket on MEASURED GPU time: the job may not have kept the GPU busy
    // for more than d of the wall time since it started. Measurements arrive a
    // few frames late, so the frame just submitted is counted at the measured
    // per-frame average (the scheduler's prediction is deliberately pessimistic,
    // right for the watchdog, wrong for pacing). The average duty is exact; the
    // lag only shifts when the idle time is taken.
    const double measured = m_tile.GetTraceMsPerFrame();
    const double inFlight = measured > 0.0 ? std::min(measured, std::max(m_tile.GetPredictedMsLastFrame(), 0.0))
                                           : m_tile.GetPredictedMsLastFrame();
    const double busyMs    = (m_tile.GetGpuMsTotal() - m_jobs.job.gpuMsBase) + std::max(inFlight, 0.0);
    const double elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - m_jobs.job.start).count();
    const double sleepMs   = std::min(busyMs / d - elapsedMs, 2000.0);
    if (sleepMs > 0.5)
        std::this_thread::sleep_for(std::chrono::microseconds(static_cast<int64_t>(sleepMs * 1000.0)));
}

// What every traced frame needs before the renderers run, whether it is presented
// (MainLoop) or not (a job in a minimised window): notice parameter and quality changes
// and restart the trace, set the sampling override and the GPU budget, upload the
// parameters. Returns true when the black-hole parameters changed since the last frame.
bool Application::PrepareTrace(RenderMode effective)
{
    // Detect black-hole parameter edits (from the UI last frame) and restart the render,
    // so the change is not half-applied across the swept frame.
    SyncCameraVelocity();   // drop the timeline 4-velocity once the camera leaves the sample pose
    const GpuBlackHole curBh = SceneChangeKey(ToGpu(m_blackHole.Params()));
    const bool bhChanged = !m_bhEdits.have || std::memcmp(&curBh, &m_bhEdits.prev, sizeof(GpuBlackHole)) != 0;
    if (bhChanged)
    {
        m_bhEdits.prev   = curBh;
        m_bhEdits.have = true;
        m_live.sparse.Invalidate();
        m_tile.Restart();
    }

    // A quality change restarts the full render.
    const FullQuality quality = EffectiveQuality();
    if (quality != m_mode.lastQuality)
    {
        m_mode.lastQuality = quality;
        if (effective == RenderMode::Full)
            m_tile.Restart();
    }
    const bool draft = (effective == RenderMode::Full) && quality == FullQuality::Draft;
    m_tile.SetSsaaOverride(draft ? 1 : 0);

    // Per-submission trace budget and composite suppression.
    m_tile.SetFrameBudgetMs(JobActive() ? (m_jobs.job.headless ? m_jobs.headlessBudgetMs : m_jobs.jobBudgetMs) : m_jobs.liveBudgetMs);
    m_tile.SetSuppressCompositeWhileTracing(JobActive());

    // Every BH-capable mode uploads the (possibly edited) parameters. The draft override
    // goes into the uploaded copy only, never into the UI params (that would trip the
    // change detection above).
    // (The sky-only pass reads them for the physical starfield.)
    const BlackHoleParams& cur = m_blackHole.Params();
    if (effective != RenderMode::SkyOnly || cur.skyProcedural)
    {
        if (draft)
        {
            BlackHoleParams dp = m_blackHole.Params();
            dp.ssaaSamples = 1;
            m_blackHole.Record(m_renderer.GetCurrentCmd(), dp);
        }
        else
            m_blackHole.Record(m_renderer.GetCurrentCmd());
    }
    return bhChanged;
}

void Application::RenderJobFrameMinimized()
{
    // Same per-frame state handling as MainLoop, but nothing is presented.
    if (!m_renderer.BeginComputeFrame())
    {
        glfwWaitEventsTimeout(0.05);
        return;
    }
    JobPreFrame();
    if (!JobActive())
    {
        // The job finished in JobPreFrame (sequence end): submit the empty frame.
        m_renderer.EndComputeFrame();
        return;
    }

    const VkExtent2D ext = m_tile.GetExtent();
    m_camera.SetTime(m_timer.ElapsedTime());
    m_camera.SetResolution(Vec2(static_cast<float>(ext.width), static_cast<float>(ext.height)));
    const CameraData camData = m_camera.GetCameraData(static_cast<double>(ext.width) / static_cast<double>(ext.height));

    if (CameraChanged(camData))
        m_tile.Restart();
    if (m_mode.lastEffectiveMode != RenderMode::Full)
    {
        m_live.sparse.Invalidate();
        m_tile.Restart();
        m_mode.lastEffectiveMode = RenderMode::Full;
    }
    UpdateUniverseNav();                // the starfield inputs, as in MainLoop
    PrepareTrace(RenderMode::Full);     // a minimised frame only exists while a job runs
    m_post.dirty = true;

    m_tile.Render(m_renderer.GetCurrentCmd(), camData);
    m_renderer.EndComputeFrame();
    JobPostFrame();
    ThrottleGpu();
}

namespace {
std::string FormatDuration(double s)
{
    if (!(s >= 0.0) || s > 1e7) return "--";
    char buf[32];
    const int t = static_cast<int>(s + 0.5);
    if (t >= 3600) std::snprintf(buf, sizeof(buf), "%dh %02dm %02ds", t / 3600, (t / 60) % 60, t % 60);
    else if (t >= 60) std::snprintf(buf, sizeof(buf), "%dm %02ds", t / 60, t % 60);
    else std::snprintf(buf, sizeof(buf), "%.1fs", s);
    return buf;
}
} // namespace

void Application::DrawJobOverlay()
{
    if (!JobActive())
    {
        if (m_jobs.headless.kind != HeadlessRequest::Kind::None)
        {
            ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f),
                                    ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::Begin("##headless", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration);
            ImGui::TextUnformatted(m_jobs.status.empty() ? "Starting..." : m_jobs.status.c_str());
            ImGui::End();
        }
        return;
    }

    const double frac    = m_tile.GetProgress();
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_jobs.job.start).count();
    const double total   = static_cast<double>(m_tile.GetTotalPixels());
    const double left    = (total - static_cast<double>(m_tile.GetTracedPixels()));
    double frameEta = (m_jobs.job.rateEma > 0.0) ? left / m_jobs.job.rateEma : -1.0;

    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.85f);
    ImGui::Begin("Rendering##job", nullptr,
                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);

    char overlay[64];
    if (m_jobs.job.kind == RenderJob::Kind::Sequence)
    {
        const int done   = m_jobs.job.framesWritten;
        const int remain = std::max(0, m_jobs.job.frameCount - m_jobs.job.frame);
        const double perFrame = done > 0 ? m_jobs.job.frameSecondsSum / done
                              : (m_jobs.job.rateEma > 0.0 ? total / m_jobs.job.rateEma : -1.0);
        const double eta = (frameEta >= 0.0 && perFrame >= 0.0)
                         ? frameEta + perFrame * std::max(0, remain - 1) : -1.0;
        ui::Readout("Sequence %s: frame %d / %d  (%d written, %d skipped)", m_jobs.job.name.c_str(),
                    std::min(m_jobs.job.frame + 1, m_jobs.job.frameCount), m_jobs.job.frameCount, done, m_jobs.job.framesSkipped);
        const double seqFrac = m_jobs.job.frameCount > 0
            ? (static_cast<double>(m_jobs.job.frame) + frac) / static_cast<double>(m_jobs.job.frameCount) : 0.0;
        std::snprintf(overlay, sizeof(overlay), "%.1f %%", seqFrac * 100.0);
        ImGui::ProgressBar(static_cast<float>(seqFrac), ImVec2(420.0f, 0.0f), overlay);
        std::snprintf(overlay, sizeof(overlay), "frame %.1f %%", frac * 100.0);
        ImGui::ProgressBar(static_cast<float>(frac), ImVec2(420.0f, 0.0f), overlay);
        ui::Readout("Elapsed %s   ETA %s", FormatDuration(elapsed).c_str(), FormatDuration(eta).c_str());
    }
    else
    {
        ui::Readout("%s", m_jobs.job.path.c_str());
        std::snprintf(overlay, sizeof(overlay), "%.1f %%", frac * 100.0);
        ImGui::ProgressBar(static_cast<float>(frac), ImVec2(420.0f, 0.0f), overlay);
        ui::Readout("Elapsed %s   ETA %s", FormatDuration(elapsed).c_str(), FormatDuration(frameEta).c_str());
    }
    ui::Readout("%s quality, %.2f Mpx/s, %u units/submit, GPU %.0f ms/submit, share %.0f %%",
                EffectiveQuality() == FullQuality::Draft ? "Draft" : "Final", m_jobs.job.rateEma * 1e-6,
                m_tile.GetUnitsLastFrame(), m_tile.GetTraceMsPerFrame(), m_jobs.dutyCycle * 100.0);
    if (!m_jobs.job.headless)
        GpuShareSlider("GPU share##job");
    if (ImGui::Button("Cancel"))
        FinishJob(false, "Cancelled");
    ImGui::End();
}

void Application::StartHeadlessJob()
{
    const HeadlessRequest r = m_jobs.headless;
    m_mode.fullQuality = r.draft ? FullQuality::Draft : FullQuality::Final;
    m_jobs.dutyCycle   = std::clamp(r.duty, 0.05, 1.0);
    if (r.budgetMs > 0.0)
        m_jobs.headlessBudgetMs = r.budgetMs;

    if (!r.timeline.empty())
    {
        std::string err;
        if (!m_timeline.Load(r.timeline, m_blackHole.Params(), err))
        {
            m_jobs.status = "Could not load timeline " + r.timeline + ": " + err;
            LOG_ERROR("Headless: {}", m_jobs.status);
            RequestExit(2);
            return;
        }
    }
    if (r.kind == HeadlessRequest::Kind::Still)
    {
        if (!m_timeline.Empty())
            ApplyTimelineSample(r.time);
        StartStillJob(r.out.empty() ? std::string("render.exr") : r.out, true);
    }
    else
    {
        m_timelineUi.seqSkipExisting = true;
        StartSequenceJob(r.out.empty() ? std::string("frames") : r.out, r.name, true);
    }
    m_jobs.job.headless = JobActive();
}

// ==========================================================================
// Timeline
// ==========================================================================
TimelineKey Application::CaptureKey(double t) const
{
    TimelineKey k;
    k.t      = t;
    k.pos    = m_camera.GetWorldPosition();
    k.yaw    = m_camera.GetYaw();
    k.pitch  = m_camera.GetPitch();
    k.roll   = m_camera.GetRoll();
    k.fovY   = m_camera.GetFovY();
    k.params = m_blackHole.Params();
    return k;
}

// The timeline's drivers, one sample per frame at the timeline's fps (the frames a sequence
// job renders), mapped exactly as PostProcessor maps the rendered EXRs' telemetry. Rebuilt
// when the keys or the mapping change.
void Application::EnsurePostTrack()
{
    uint64_t key = 1469598103934665603ull;
    auto mix = [&](double v) { uint64_t b; std::memcpy(&b, &v, 8); key = (key ^ b) * 1099511628211ull; };
    mix(m_timeline.fps);
    mix(static_cast<double>(m_timeline.keys.size()));
    const post::PostDriverMapping& m = m_post.settings.driverMapping;
    for (double v : {m.fluxLo, m.fluxHi, m.tidalLo, m.tidalHi, m.tempLo, m.tempHi, m.gloadLo, m.gloadHi}) mix(v);
    for (const TimelineKey& k : m_timeline.keys)
    {
        mix(k.t); mix(k.pos.x); mix(k.yaw); mix(k.pitch); mix(k.roll);
        mix(k.hasTelemetry ? k.telemetry.tidal_g + 3.0 * k.telemetry.radiationFlux_Wm2 + 7.0 * k.telemetry.temperatureK : -1.0);
    }
    if (key == m_post.trackKey) return;
    m_post.trackKey = key;
    m_post.track.fps = m_timeline.fps > 0.0 ? m_timeline.fps : 30.0;
    m_post.track.frames.clear();
    Camera cam;   // SetLook alone decides the view (the basis does not depend on the rest)
    const int n = m_timeline.FrameCount();
    for (int i = 0; i < n; ++i)
    {
        const TimelineSample s = m_timeline.Evaluate(static_cast<double>(i) / m_post.track.fps, m_blackHole.Params());
        post::PostTelemetry t;
        if (s.hasTelemetry)
        {
            const TimelineTelemetry& tm = s.telemetry;
            t.flux_Wm2 = tm.radiationFlux_Wm2; t.tidal_g = tm.tidal_g; t.temperatureK = tm.temperatureK;
            t.properAccel_g = tm.properAccel_g; t.speedLocal = tm.speedLocal; t.thrust = tm.thrust;
            t.hasAxis = glm::length(tm.tidalAxis) > 0.0;   // as the EXR header (TelemetryToJson)
            for (int c = 0; c < 3; ++c) t.tidalAxis[c] = tm.tidalAxis[c];
            cam.SetLook(s.pos, s.yaw, s.pitch, s.roll);
            const DMat4 invV = glm::inverse(cam.GetViewMatrix());
            for (int c = 0; c < 3; ++c) { t.right[c] = invV[0][c]; t.up[c] = invV[1][c]; }
            t.hasBasis = true;
        }
        m_post.track.frames.push_back(post::PostSampleFromTelemetry(t, m_post.settings.driverMapping));
    }
}

void Application::UpdatePostResolved(long frameNo)
{
    const TimelineTelemetry* tm = CurrentTelemetry();
    if (tm && !m_post.manualOverride)
    {
        EnsurePostTrack();
        const double f = std::max(0.0, std::round(m_player.sampleTime * m_post.track.fps));
        m_post.frameIn = post::PostFrameInSequence(m_post.track, m_post.settings, static_cast<uint32_t>(f));
    }
    else
        m_post.frameIn = post::PostFrameAlone(m_post.manualDrivers, m_post.settings, static_cast<uint32_t>(frameNo));
    const post::PostProcessSettings r = post::ResolvePostFrame(m_post.settings, m_post.frameIn);
    // frameIndex animates grain and the failures; the chains set it per frame themselves.
    post::PostProcessSettings a = r, b = m_post.resolved;
    a.frameIndex = b.frameIndex = 0;
    if (!(a == b))
        m_post.dirty = true;   // the CPU grade of a converged frame follows the drivers too
    m_post.resolved = r;
}

void Application::ApplyTimelineSample(double t)
{
    if (m_timeline.Empty())
        return;
    const TimelineSample s = m_timeline.Evaluate(t, m_blackHole.Params());
    m_camera.SetLook(s.pos, s.yaw, s.pitch, s.roll);
    m_camera.SetFovY(s.fovY);
    if (m_timeline.animateParams)
        m_blackHole.Params() = s.params;
    m_player.sampleHasTelemetry = s.hasTelemetry;
    m_player.sampleTelemetry    = s.telemetry;
    m_player.samplePos          = m_camera.GetWorldPosition();
    m_player.sampleTime         = t;
    SyncCameraVelocity();
}

const TimelineTelemetry* Application::CurrentTelemetry() const
{
    if (!m_player.sampleHasTelemetry || m_timeline.Empty())
        return nullptr;
    const DVec3  pos = m_camera.GetWorldPosition();
    const double tol = 1e-9 * std::max(1.0, glm::length(m_player.samplePos));
    return glm::length(pos - m_player.samplePos) <= tol ? &m_player.sampleTelemetry : nullptr;
}

void Application::SyncCameraVelocity()
{
    // Flight mode shows the ship's own view: hold the velocity blend at 1 while it is on.
    const bool flightView = m_flight.on && m_flight.shipView && m_camera.GetMode() == CameraMode::FreeFly;
    if (flightView && !m_flight.blendHeld)
    {
        m_flight.prevBlend = m_blackHole.Params().cameraVelocityBlend;
        m_flight.blendHeld = true;
    }
    else if (!flightView && m_flight.blendHeld)
    {
        m_blackHole.Params().cameraVelocityBlend = m_flight.prevBlend;
        m_flight.blendHeld = false;
    }
    if (flightView) m_blackHole.Params().cameraVelocityBlend = 1.0f;
    if (m_flight.on && m_camera.GetMode() == CameraMode::FreeFly)
    {
        m_blackHole.Params().cameraVel = m_flight.u;     // the ship's own 4-velocity
        return;
    }
    const TimelineTelemetry* tm = CurrentTelemetry();
    m_blackHole.Params().cameraVel = (tm && tm->hasU) ? tm->u : DVec4(0.0);
}

void Application::UpdateTimelinePlayback()
{
    if (JobActive())
        return;
    if (m_player.recording)
    {
        const double t = m_player.recordOffset + (static_cast<double>(m_timer.ElapsedTime()) - m_player.recordStart);
        if (t - m_player.recordLastKey >= m_player.recordInterval)
        {
            m_timeline.AddKey(CaptureKey(t));
            m_player.recordLastKey = t;
        }
        m_player.playhead = t;
        return;
    }
    if (!m_player.playing || m_timeline.Empty())
        return;
    m_player.playhead += static_cast<double>(m_timer.DeltaTime());
    const double dur = m_timeline.Duration();
    if (m_player.playhead > dur)
    {
        if (m_player.loop && dur > 0.0) m_player.playhead = std::fmod(m_player.playhead, dur);
        else { m_player.playhead = dur; m_player.playing = false; }
    }
    ApplyTimelineSample(m_player.playhead);
}

void Application::DrawTimelinePanel()
{
    const bool busy = JobActive();
    ImGui::BeginDisabled(busy);

    ui::Readout("Keys: %zu   duration %.2f s   %d frames @ %.0f fps",
                m_timeline.keys.size(), m_timeline.Duration(), m_timeline.FrameCount(), m_timeline.fps);

    // ---- Capture -----------------------------------------------------------
    ImGui::SeparatorText("Keys");
    ImGui::BeginDisabled(m_player.recording);
    if (ImGui::Button("Add key at playhead"))
        m_timeline.AddKey(CaptureKey(m_player.playhead));
    ImGui::SameLine();
    if (ImGui::Button("Append key"))
    {
        const double t = m_timeline.Empty() ? 0.0 : m_timeline.Duration() + m_player.keySpacing;
        m_timeline.AddKey(CaptureKey(t));
        m_player.playhead = t;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0f);
    float spacing = static_cast<float>(m_player.keySpacing);
    if (ImGui::DragFloat("spacing (s)", &spacing, 0.05f, 0.05f, 60.0f, "%.2f"))
        m_player.keySpacing = std::max(0.05, static_cast<double>(spacing));
    ImGui::EndDisabled();

    // Record: drop a key every interval while flying the camera.
    if (!m_player.recording)
    {
        ImGui::BeginDisabled(RenderLocked());
        if (ImGui::Button("Record"))
        {
            m_player.recording     = true;
            m_player.playing       = false;
            m_player.recordStart   = static_cast<double>(m_timer.ElapsedTime());
            m_player.recordOffset  = m_timeline.Empty() ? 0.0 : m_timeline.Duration() + m_player.recordInterval;
            m_player.recordLastKey = -1e9;
        }
        ImGui::EndDisabled();
    }
    else
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.15f, 0.15f, 1.0f));
        if (ImGui::Button("Stop recording"))
        {
            m_timeline.AddKey(CaptureKey(m_player.playhead));   // end exactly where the camera stopped
            m_player.recording = false;
        }
        ImGui::PopStyleColor();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0f);
    float interval = static_cast<float>(m_player.recordInterval);
    if (ImGui::DragFloat("key every (s)", &interval, 0.01f, 0.05f, 5.0f, "%.2f"))
        m_player.recordInterval = std::max(0.05, static_cast<double>(interval));

    // ---- Playback ----------------------------------------------------------
    ImGui::SeparatorText("Playback");
    ImGui::BeginDisabled(m_timeline.Empty() || m_player.recording || RenderLocked());
    float ph = static_cast<float>(m_player.playhead);
    if (ImGui::SliderFloat("Playhead (s)", &ph, 0.0f, static_cast<float>(std::max(m_timeline.Duration(), 1e-3)), "%.2f"))
        SeekTimeline(ph);
    if (ImGui::Button(m_player.playing ? "Pause" : "Play"))
        TogglePlayback();
    ImGui::SameLine();
    if (ImGui::Button("Stop"))
        StopPlayback();
    ImGui::SameLine();
    ImGui::Checkbox("Loop", &m_player.loop);
    ImGui::EndDisabled();

    float fps = static_cast<float>(m_timeline.fps);
    if (ImGui::DragFloat("FPS", &fps, 0.5f, 1.0f, 240.0f, "%.1f"))
        m_timeline.fps = std::clamp(static_cast<double>(fps), 1.0, 240.0);
    ImGui::Checkbox("Smooth (spline)", &m_timeline.smooth);
    ImGui::SameLine();
    bool cameraOnly = !m_timeline.animateParams;
    if (ImGui::Checkbox("Camera only", &cameraOnly))
        m_timeline.animateParams = !cameraOnly;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Off: the black-hole / disk / object parameters stored in the keys are animated too.\n"
                          "On: only position, look direction and field of view; the current parameters are used.");

    // ---- Key table ---------------------------------------------------------
    int removeIdx = -1, gotoIdx = -1, updateIdx = -1;
    bool resort = false;
    if (!m_timeline.keys.empty()
        && ImGui::BeginTable("##keys", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                             ImVec2(0.0f, std::min(240.0f, 26.0f * (1.0f + static_cast<float>(m_timeline.keys.size()))))))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 24.0f);
        ImGui::TableSetupColumn("t (s)", ImGuiTableColumnFlags_WidthFixed, 70.0f);
        ImGui::TableSetupColumn("event");
        ImGui::TableSetupColumn("position");
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < m_timeline.keys.size(); ++i)
        {
            TimelineKey& k = m_timeline.keys[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ui::Readout("%zu", i);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-1.0f);
            float kt = static_cast<float>(k.t);
            if (ImGui::DragFloat("##t", &kt, 0.01f, 0.0f, 1e5f, "%.2f"))
                k.t = std::max(0.0, static_cast<double>(kt));
            if (ImGui::IsItemDeactivatedAfterEdit()) resort = true;
            ImGui::TableNextColumn();
            {
                char name[64];
                std::snprintf(name, sizeof(name), "%s", k.name.c_str());
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::InputTextWithHint("##name", "name", name, sizeof(name)))
                    k.name = name;
                ImGui::SetItemTooltip("Event name, shown on the playback strip while the timeline plays.");
            }
            ImGui::TableNextColumn(); ui::Readout("%.1f %.1f %.1f", k.pos.x, k.pos.y, k.pos.z);
            ImGui::SetItemTooltip("yaw %.1f, pitch %.1f deg", glm::degrees(k.yaw), glm::degrees(k.pitch));
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(RenderLocked());
            if (ImGui::SmallButton("Go")) gotoIdx = static_cast<int>(i);
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::SmallButton("Set")) updateIdx = static_cast<int>(i);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Replace this key with the current view and parameters");
            ImGui::SameLine();
            if (ImGui::SmallButton("X")) removeIdx = static_cast<int>(i);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (gotoIdx >= 0)
        SeekTimeline(m_timeline.keys[static_cast<size_t>(gotoIdx)].t);
    if (updateIdx >= 0)
    {
        TimelineKey& k = m_timeline.keys[static_cast<size_t>(updateIdx)];
        std::string name = std::move(k.name);
        k = CaptureKey(k.t);
        k.name = std::move(name);           // "Set" replaces the view, not the event name
    }
    if (removeIdx >= 0)
        m_timeline.RemoveKey(static_cast<size_t>(removeIdx));
    if (resort)
        m_timeline.SortKeys();
    if (!m_timeline.Empty() && ImGui::Button("Clear all keys"))
    {
        m_timeline.Clear();
        m_player.playhead = 0.0;
        m_player.playing  = false;
    }

    // ---- File --------------------------------------------------------------
    ImGui::SeparatorText("File");
    ImGui::InputText("Timeline file", m_timelineUi.path, sizeof(m_timelineUi.path));
    if (ImGui::Button("Save"))
    {
        std::string err;
        m_timeline.postJson = post::PostSettingsToJson(m_post.settings).dump();   // the grade goes with it
        m_timelineUi.status = m_timeline.Save(m_timelineUi.path, err) ? std::string("Saved ") + m_timelineUi.path
                                                                : "Save failed: " + err;
    }
    ImGui::SameLine();
    if (ImGui::Button("Load"))
    {
        std::string err;
        if (m_timeline.Load(m_timelineUi.path, m_blackHole.Params(), err))
        {
            m_timelineUi.status = std::string("Loaded ") + m_timelineUi.path;
            if (!m_timeline.postJson.empty())
            {   // the timeline carries its grade (effects, responses, events)
                post::PostSettingsFromJson(nlohmann::json::parse(m_timeline.postJson, nullptr, false), m_post.settings);
                m_post.dirty = true;
                m_timelineUi.status += " (with its post grade)";
            }
            m_player.playhead = 0.0;
            m_player.playing  = false;
        }
        else
            m_timelineUi.status = "Load failed: " + err;
    }
    if (!m_timelineUi.status.empty())
        ImGui::TextWrapped("%s", m_timelineUi.status.c_str());

    // ---- Sequence render -----------------------------------------------------
    ImGui::SeparatorText("Render sequence");
    ImGui::InputText("Output folder", m_timelineUi.seqDir, sizeof(m_timelineUi.seqDir));
    ImGui::InputText("File prefix", m_timelineUi.seqName, sizeof(m_timelineUi.seqName));
    ImGui::Checkbox("Skip frames that already exist (resume)", &m_timelineUi.seqSkipExisting);
    ui::Readout("%d frames at %s quality -> %s/%s_00000.exr ...", m_timeline.FrameCount(),
                m_mode.fullQuality == FullQuality::Draft ? "draft" : "final", m_timelineUi.seqDir, m_timelineUi.seqName);
    ImGui::BeginDisabled(m_timeline.Empty() || m_player.recording || m_vr.IsActive());
    DrawJobSizeControl();
    if (ImGui::Button("Render sequence (background)"))
        StartSequenceJob(m_timelineUi.seqDir, m_timelineUi.seqName, false);
    ImGui::EndDisabled();

    ImGui::EndDisabled();
    if (busy)
        ImGui::TextDisabled("A render job is running.");
}

void Application::Shutdown()
{
    ShutdownVR();
    if (s_scrollApp == this) s_scrollApp = nullptr;
    SaveSession();
    SaveSettings();
    if (m_live.livePostReady)
    {
        vkDeviceWaitIdle(m_renderer.GetDevice());
        m_live.livePost.Shutdown();
        m_live.fullPost.Shutdown();
        m_live.shownPost = nullptr;
        m_live.livePostReady = false;
    }
    m_imgui.Shutdown();
    m_tile.Shutdown(m_renderer.GetDevice(), m_renderer.GetAllocator());
    m_live.sparse.Shutdown(m_renderer.GetDevice(), m_renderer.GetAllocator());
    if (m_farProbeReady)
    {
        m_farProbe.Shutdown(m_renderer.GetDevice(), m_renderer.GetAllocator());
        m_farProbeHdr.Destroy(m_renderer.GetAllocator(), m_renderer.GetDevice());
        m_farProbeReady = false;
    }
    m_nearStars.Shutdown();
    m_blackHole.Shutdown(m_renderer.GetAllocator());
    m_sky.Shutdown(m_renderer.GetDevice(), m_renderer.GetAllocator());
    m_renderer.Shutdown();
    LOG_INFO("Application shutdown");
}

} // namespace bhr
