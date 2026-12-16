// ApplicationVR.cpp - the head-mounted display path of the Application.
//
// Everything VR lives here: per-eye targets and renderers, the per-eye camera,
// the frame-rate governor, compositor submission, the desktop mirror and the
// "VR" UI tab. VRSystem hides the runtime (SteamVR or the simulated headset).

#include "Application.h"
#include "BlackHole/BlackHoleRenderer.h"
#include "UI/ImGuiBackend.h"
#include "VR/VRSystem.h"
#include "Utils/Env.h"
#include "Renderer/VkHelpers.h"
#include "Assets/ExrWriter.h"
#include "Utils/Log.h"
#include "VR/HiddenAreaMask.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#include <imgui.h>

namespace bhr {

namespace {

constexpr VkFormat kEyeHdrFormat    = VK_FORMAT_R16G16B16A16_SFLOAT;

double NowSeconds()
{
    using Clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

} // namespace

SparseRenderer::InitInfo Application::MakeVREyeInfo(int eye)
{
    SparseRenderer::InitInfo info = MakeSparseInfo(m_vrs.eyeExtent, m_vrs.eyeHdr[eye].GetImage(), m_vrs.eyeHdr[eye].GetView());
    info.singlePrecision = m_vrs.singlePrecision;
    return info;
}

// BHR_VR_* environment overrides. Applied in InitVR and again after LoadSettings, so a
// value saved in user/settings.json does not silently replace one asked for on launch.
void Application::ApplyVREnvOverrides()
{
    EnvFlag("BHR_VR_POST", m_post.livePostEnabled);   // BHR_VR_POST=1: start with post-FX on
    EnvNumber("BHR_VR_FPS", m_vrGov.targetFps, kVRMinFps, 240.0);
    EnvNumber("BHR_VR_STEPS", m_vrs.maxSteps, 8, 192);
    EnvNumber("BHR_VR_WEAKFIELD", m_vrs.weakFieldM, 0.0, 1e6);
    EnvNumber("BHR_VR_SCALE", m_vrs.worldScale, 0.01, 100.0);
}

void Application::InitVR()
{
    const auto [device, physicalDevice, allocator, descriptors, pipelineCache] = m_renderer.Gpu();

    // BHR_VR_FP64=1: trace the eyes in double precision (the desktop preview's
    // shader) instead of float32. Much slower; for comparing the two.
    bool fp64 = !m_vrs.singlePrecision;
    if (EnvFlag("BHR_VR_FP64", fp64))
        m_vrs.singlePrecision = !fp64;

    m_vrs.eyeExtent    = m_vr->GetEyeExtent();
    m_vrs.activeExtent = m_vrs.eyeExtent;

    for (int eye = 0; eye < 2; ++eye)
    {
        m_vrs.eyeHdr[eye].Create(allocator, device, m_vrs.eyeExtent.width, m_vrs.eyeExtent.height,
                               kEyeHdrFormat,
                               VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        m_vrs.eyeSubmit[eye].Create(allocator, device, m_vrs.eyeExtent.width, m_vrs.eyeExtent.height,
                                  kEyeSubmitFormat,
                                  VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                  VK_IMAGE_USAGE_SAMPLED_BIT);
        m_vrs.sparse[eye].Init(MakeVREyeInfo(eye));
    }

    // Hidden-area mask: the pixels the lenses never show are drawn black and never traced.
    // BHR_VR_HIDDEN_AREA=0 turns it off; =flip mirrors the mesh vertically, in case a
    // runtime's v points up (VR/HiddenAreaMask.h assumes v down, from the top).
    {
        const char* env   = EnvString("BHR_VR_HIDDEN_AREA");
        const bool  flipV = env && std::strcmp(env, "flip") == 0;
        bool        on    = true;
        if (!flipV)
            EnvFlag("BHR_VR_HIDDEN_AREA", on);
        for (int eye = 0; eye < 2 && on; ++eye)
        {
            const std::vector<Vec2> mesh = m_vr->GetHiddenAreaMesh(eye);
            if (mesh.empty())
                continue;
            const std::vector<uint8_t> mask =
                hmd::RasterizeHiddenArea(mesh, m_vrs.eyeExtent.width, m_vrs.eyeExtent.height, flipV);
            const size_t hidden = static_cast<size_t>(std::count(mask.begin(), mask.end(), uint8_t{1}));
            m_vrs.sparse[eye].SetHiddenAreaMask(mask.data(), m_vrs.eyeExtent.width, m_vrs.eyeExtent.height);
            LOG_INFO("VR: {} eye hidden-area mask, {} triangles, {:.1f}% of the pixels never traced{}",
                     eye == 0 ? "left" : "right", mesh.size() / 3,
                     100.0 * static_cast<double>(hidden) / static_cast<double>(mask.size()), flipV ? " (flipped)" : "");
        }
    }

    {
        for (int eye = 0; eye < 2; ++eye)
        {
            m_vrs.post[eye].Init(PostContext(), m_vrs.eyeExtent, m_vrs.eyeHdr[eye].GetView());
            const std::array<VkImageView, 2> sources = {m_vrs.eyeHdr[eye].GetView(), m_vrs.post[eye].GetOutputView()};
            m_vrs.display[eye].Create(device, pipelineCache);
            m_vrs.display[eye].Bind(device, allocator, *descriptors, sources, m_vrs.eyeExtent);
        }
    }
    // Aim for half the display rate (45 on a 90 Hz headset): the compositor
    // reprojects in between, and it leaves most of the frame for the tracer.
    m_vrGov.targetFps = std::max(30.0f, m_vr->GetDisplayHz() * 0.5f);
    ApplyVREnvOverrides();

    // The sky is the physical starfield in VR too (skyProcedural, the default): the cubemap is
    // only a 16 px stub now, so forcing it here gave an extremely blurry sky.

    // The headset flies with thrusters like the desktop: flight mode on, the ship's own view.
    m_flight.SetEnabled(true);
    if (m_scene.camera.GetMode() != CameraMode::FreeFly)
        m_scene.camera.SwitchToFreeFly();

    m_vrGov.statsClock = NowSeconds();
    LOG_INFO("VR initialized: '{}', {}x{} per eye, target {:.0f} fps (floor {:.0f} fps)",
             m_vr->GetHmdName(), m_vrs.eyeExtent.width, m_vrs.eyeExtent.height, m_vrGov.targetFps, kVRMinFps);
}

void Application::ShutdownVR()
{
    VkDevice device = m_renderer.GetDevice();
    if (device != VK_NULL_HANDLE && m_vrs.eyeExtent.width != 0)
    {
        vkDeviceWaitIdle(device);
        for (GpuPostChain& p : m_vrs.post) p.Shutdown();
        for (int eye = 0; eye < 2; ++eye)
        {
            m_vrs.sparse[eye].Shutdown(device, m_renderer.GetAllocator());
            m_vrs.display[eye].Destroy(device, m_renderer.GetAllocator());
            m_vrs.eyeHdr[eye].Destroy(m_renderer.GetAllocator(), device);
            if (eye == 0) m_vrs.panelImage.Destroy(m_renderer.GetAllocator(), device);
            m_vrs.eyeSubmit[eye].Destroy(m_renderer.GetAllocator(), device);
        }
        m_vrs.eyeExtent = {};
    }
    m_vr->Shutdown();
}

void Application::RefreshVRRenderers()
{
    for (int eye = 0; eye < 2; ++eye)
        m_vrs.sparse[eye].Resize(MakeVREyeInfo(eye));
}

// Zero the rig on the current head pose: where the head is now becomes the
// desktop camera's position, and the direction it faces becomes the camera's
// forward. Only yaw is taken out, so the horizon stays level.
// --------------------------------------------------------------------------
// Hand controllers
//
//   Flying (no menu):  left stick   move (forward / strafe, where the head looks)
//                      right stick  x: smooth turn, y: up / down
//                      right trigger  faster (up to 5x), left trigger  slower
//   Right menu / A     open or close the menu (same as Escape)
//   Left menu / A      recenter
//   Menu open:         point the right controller at the panel, trigger = click
// --------------------------------------------------------------------------
void Application::UpdateVRControls()
{
    const VRSystem::Controller& L = m_vr->GetController(0);
    const VRSystem::Controller& R = m_vr->GetController(1);
    ImGuiIO& io = ImGui::GetIO();

    const bool menuBtn = R.connected && (R.menu || R.a);
    if (menuBtn && !m_vrs.prevMenuBtn)
        SetUiState(m_shell.ui == UiState::Menu ? UiState::Fly : UiState::Menu);
    m_vrs.prevMenuBtn = menuBtn;

    const bool recenterBtn = L.connected && (L.menu || L.a);
    if (recenterBtn && !m_vrs.prevRecenterBtn)
        RecenterVR();
    m_vrs.prevRecenterBtn = recenterBtn;

    // ---- Menu: the right controller is the mouse ---------------------------------
    m_vrs.laserOnPanel = false;
    if (m_shell.ui == UiState::Menu && m_vrs.panelEnabled && R.poseValid && m_vrs.panelExtent.width != 0)
    {
        // Ray in the panel's own space: the panel is the z = 0 plane, x right, y up.
        const DMat4 panelFromTracking = glm::inverse(m_vrs.menuPose);
        const DVec3 o = DVec3(panelFromTracking * R.pose * DVec4(0.0, 0.0, 0.0, 1.0));
        const DVec3 d = DVec3(panelFromTracking * R.pose * DVec4(0.0, 0.0, -1.0, 0.0));
        if (d.z < -1e-6 && o.z > 0.0)
        {
            const double t = -o.z / d.z;
            const double w = static_cast<double>(m_vrs.panelWidthM);
            const double h = w * static_cast<double>(m_vrs.panelExtent.height) / static_cast<double>(m_vrs.panelExtent.width);
            const double u = (o.x + d.x * t) / w + 0.5;
            const double v = 0.5 - (o.y + d.y * t) / h;
            if (u >= 0.0 && u <= 1.0 && v >= 0.0 && v <= 1.0)
            {
                m_vrs.laserOnPanel = true;
                io.AddMousePosEvent(static_cast<float>(u) * io.DisplaySize.x, static_cast<float>(v) * io.DisplaySize.y);
            }
        }
        if (m_vrs.laserOnPanel && R.triggerClick != m_vrs.prevTrigger)
            io.AddMouseButtonEvent(0, R.triggerClick);
        else if (!m_vrs.laserOnPanel && m_vrs.prevTrigger)
            io.AddMouseButtonEvent(0, false);            // never leave the button held
        m_vrs.prevTrigger = m_vrs.laserOnPanel && R.triggerClick;
    }
    else if (m_vrs.prevTrigger)
    {
        io.AddMouseButtonEvent(0, false);
        m_vrs.prevTrigger = false;
    }
    io.MouseDrawCursor = m_vrs.laserOnPanel;               // the pointer has to be visible in the headset

    // ---- Flying -----------------------------------------------------------------------
    // The sticks are thrusters, like the keys and mouse on the desktop (the flight model): the
    // left stick adds thrust along where the head looks (forward and sideways), the right stick
    // pushes up and down and adds turn rate; letting go keeps the speed and the spin (stabilised
    // RCS damps the spin, as on the desktop). Right trigger = sprint thrust, left trigger = brake.
    if (m_shell.ui != UiState::Fly || RenderLocked())
        return;
    auto dead = [](float v) {
        const float a = std::abs(v);
        return a < 0.15f ? 0.0f : (v < 0.0f ? -1.0f : 1.0f) * (a - 0.15f) / 0.85f;
    };
    const double mx = L.connected ? dead(L.stick.x) : 0.0, my = L.connected ? dead(L.stick.y) : 0.0;
    const double tx = R.connected ? dead(R.stick.x) : 0.0, ty = R.connected ? dead(R.stick.y) : 0.0;

    const double dt = std::min(static_cast<double>(m_timer.DeltaTime()), 0.1);
    // Directions come from where the head looks, levelled to the rig's up axis.
    const DMat4 worldFromRig  = glm::inverse(m_scene.camera.GetViewMatrix());
    const DMat4 worldFromHead = worldFromRig * (m_vrs.recenterInv * m_vr->GetHeadPose());
    const DVec3 up    = glm::normalize(DVec3(worldFromRig[1]));
    DVec3 fwd   = -DVec3(worldFromHead[2]);
    DVec3 right = DVec3(worldFromHead[0]);
    fwd   = fwd - up * glm::dot(fwd, up);
    right = right - up * glm::dot(right, up);
    DVec3 thrustDir(0.0);
    if (glm::length(fwd) > 1e-6 && glm::length(right) > 1e-6)
        thrustDir = glm::normalize(fwd) * my + glm::normalize(right) * mx + up * ty;
    if (glm::length(thrustDir) > 1.0)
        thrustDir = glm::normalize(thrustDir);

    bool keys[CameraKey_Count] = {};
    keys[CameraKey_Sprint] = R.trigger > 0.5f;
    // Yaw: the stick adds turn rate (the flight model's spin; positive turns right). The turn
    // setting is the rate a held stick builds up to, reached in about a quarter of a second.
    const double sens = std::max(m_scene.camera.GetLookSensitivity(), 1e-9) * std::max(static_cast<double>(m_flight.mouse), 1e-9);
    const double yawAccel = glm::radians(static_cast<double>(m_vrs.turnRate)) * 4.0;
    const double yawInput = tx * yawAccel * dt / sens;
    UpdateFlight(dt, keys, yawInput, 0.0, 0.0, L.trigger > 0.5f, &thrustDir);
}

// --------------------------------------------------------------------------
// In-headset panel
// --------------------------------------------------------------------------
void Application::RenderVRPanel(VkCommandBuffer cmd, VkExtent2D window)
{
    m_vrs.panelDrawn = false;
    // BHR_VR_PANEL_TEST=1 draws the panel image on the simulated headset too (it is
    // never shown there): exercises this path under the validation layers.
    static const bool testOnSim = EnvFlag("BHR_VR_PANEL_TEST");
    const bool wanted = m_vrs.panelEnabled && (m_shell.ui == UiState::Menu || m_vrs.hudInHeadset);
    const bool usable = m_vr->EnsureOverlay() || testOnSim;
    if (!wanted || !usable || window.width == 0 || window.height == 0)
        return;

    VkDevice device = m_renderer.GetDevice();
    if (m_vrs.panelExtent.width != window.width || m_vrs.panelExtent.height != window.height)
    {
        // One frame in flight in VR (see RenderVRFrame), and this runs before the
        // frame is submitted: nothing on the GPU still uses the old image.
        m_vrs.panelImage.Destroy(m_renderer.GetAllocator(), device);
        m_vrs.panelImage.Create(m_renderer.GetAllocator(), device, window.width, window.height, m_renderer.GetSwapchainFormat(),
                              VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        m_vrs.panelExtent = window;
    }

    auto barrier = [&](VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess, VkAccessFlags dstAccess,
                       VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage) {
        CmdImageBarrier(cmd, m_vrs.panelImage.GetImage(), from, to, srcStage, srcAccess, dstStage, dstAccess);
    };
    // The whole image is cleared each frame, so its old contents (and layout) do not matter.
    barrier(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    ImGuiBackend::RenderAgain(cmd, m_vrs.panelImage.GetView(), window, /*clear=*/true);
    barrier(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    m_vrs.panelDrawn = true;
}

bool Application::VrHeadBasis(DVec3& fwd, DVec3& right, DVec3& up) const
{
    if (!m_vr->IsActive() || !m_vr->HasHeadPose())
        return false;
    const DMat4 worldFromRig  = glm::inverse(m_scene.camera.GetViewMatrix());
    const DMat4 worldFromHead = worldFromRig * (m_vrs.recenterInv * m_vr->GetHeadPose());
    fwd   = glm::normalize(-DVec3(worldFromHead[2]));
    right = glm::normalize(DVec3(worldFromHead[0]));
    up    = glm::normalize(DVec3(worldFromHead[1]));
    return true;
}

void Application::SubmitVRPanel()
{
    if (!m_vr->HasOverlay())
        return;
    if (!m_vrs.panelDrawn)
    {
        m_vr->SetOverlayVisible(false);
        m_vrs.panelWasMenu = false;
        return;
    }
    const bool menu = m_shell.ui == UiState::Menu;
    if (menu)
    {
        // Opened: put the panel in front of where the head faces now, upright, and
        // leave it there (a panel that follows the head cannot be pointed at).
        if (!m_vrs.panelWasMenu && m_vr->HasHeadPose())
        {
            const DMat4& head = m_vr->GetHeadPose();
            DVec3 fwd = -DVec3(head[2]);
            fwd.y = 0.0;
            fwd = glm::length(fwd) > 1e-6 ? glm::normalize(fwd) : DVec3(0.0, 0.0, -1.0);
            const DVec3 pos = DVec3(head[3]) + fwd * static_cast<double>(m_vrs.panelDistM);
            const double yaw = std::atan2(-fwd.x, -fwd.z);
            DMat4 pose = glm::rotate(DMat4(1.0), yaw, DVec3(0.0, 1.0, 0.0));
            pose[3] = DVec4(pos, 1.0);
            m_vrs.menuPose = pose;
        }
        m_vr->SetOverlayCurvature(1e-4f);            // the menu stays flat: it is pointed at
        m_vr->SetOverlayInTracking(m_vrs.menuPose, m_vrs.panelWidthM);
    }
    else
    {
        // Flying: the HUD rides with the head and wraps around the field of view: a cylinder of
        // radius r = the panel distance with the head on its axis, theta wide (arc = r theta),
        // centred on the line of sight. curvature = width / (2 pi r) = theta / (2 pi).
        const double r     = static_cast<double>(m_vrs.panelDistM);
        const double theta = glm::radians(static_cast<double>(std::clamp(m_vrs.hudFovDeg, 40.0f, 160.0f)));
        DMat4 pose(1.0);
        pose[3] = DVec4(0.0, 0.0, -r, 1.0);
        m_vr->SetOverlayCurvature(static_cast<float>(theta / (2.0 * glm::pi<double>())));
        m_vr->SetOverlayHeadLocked(pose, static_cast<float>(r * theta));
    }
    m_vrs.panelWasMenu = menu;

    VRSystem::VulkanHandles vk{};
    vk.instance       = m_renderer.GetInstance();
    vk.physicalDevice = m_renderer.GetPhysicalDevice();
    vk.device         = m_renderer.GetDevice();
    vk.queue          = m_renderer.GetGraphicsQueue();
    vk.queueFamily    = m_renderer.GetQueueFamily();
    m_vr->SubmitOverlay(vk, m_vrs.panelImage.GetImage(), m_vrs.panelExtent.width, m_vrs.panelExtent.height,
                       m_renderer.GetSwapchainFormat());
    m_vr->SetOverlayVisible(true);
}

void Application::RecenterVR()
{
    if (!m_vr->HasHeadPose())
        return;
    const DMat4& head = m_vr->GetHeadPose();
    const DVec3  fwd  = DVec3(head * DVec4(0.0, 0.0, -1.0, 0.0));
    const double yaw  = std::atan2(-fwd.x, -fwd.z);   // R_y(yaw) maps -Z onto the level forward

    DMat4 zero = glm::rotate(DMat4(1.0), yaw, DVec3(0.0, 1.0, 0.0));
    zero[3] = head[3];
    m_vrs.recenterInv = glm::inverse(zero);
    m_vrs.recentered  = true;
}

// The desktop camera (orbit / free-fly) is the RIG: its view space is the
// headset's tracking space after recentering, so the mouse and keyboard still
// fly the viewer around while the head looks about within it. Tracking-space
// distances are metres; m_vrs.worldScale converts them to scene units (M), which
// scales head motion and the eye separation together.
CameraData Application::BuildVREyeCamera(int eye, VkExtent2D activeExtent) const
{
    VrEyePose pose;
    pose.headPose    = m_vr->GetHeadPose();
    pose.recenterInv = m_vrs.recenterInv;
    pose.eyeToHead   = m_vr->GetEyeToHead(eye);
    m_vr->GetEyeTangents(eye, pose.left, pose.right, pose.bottom, pose.top);
    pose.worldScale  = static_cast<double>(m_vrs.worldScale);
    return BuildVrEyeCamera(m_scene.camera, pose, m_timer.ElapsedTime(), activeExtent.width, activeExtent.height);
}

// --------------------------------------------------------------------------
// Frame-rate governor.
//
// The frame loop is synchronous in VR (one frame in flight, see RenderVRFrame),
// so a frame's cost is measured on the very next frame (GPU timestamps plus the
// CPU recording time; the wall time between frames when there are no timestamps)
// and responds to a budget change at once. A multiplicative controller on the
// traced-ray budget is enough:
//   - slower than the 24 fps floor   -> cut hard, at once
//   - slower than the target (twice) -> scale down in proportion
//   - comfortably faster             -> creep back up (3% a frame)
//   - on target                      -> probe upward slowly, below a ceiling
//
// The last rule exists because of how a headset compositor paces the app: when a
// frame does not fit one refresh, SteamVR locks the app to an integer fraction of
// the display rate (45 fps on a 90 Hz headset). Frame time then reads exactly
// "on target" however much of the interval the GPU actually used, so "raise only
// when faster than the target" never fires and every stray slow frame ratchets
// quality down for good. Probing upward finds the real limit; the ceiling (the
// budget at the last overrun, relaxing slowly) keeps the probe from hammering
// that limit every second.
// --------------------------------------------------------------------------
void Application::DrawVRPanel()
{
    const bool sim = m_vr->GetBackend() == VRSystem::Backend::Simulated;
    ui::Readout("Headset : %s", m_vr->GetHmdName().c_str());
    ui::Readout("Runtime : %s, %.0f Hz", sim ? "simulated" : "SteamVR", m_vr->GetDisplayHz());
    ui::Readout("Eye     : %u x %u", m_vrs.eyeExtent.width, m_vrs.eyeExtent.height);
    ui::Readout("Tracer  : %s", m_vrs.singlePrecision ? "float32 (fast)" : "float64 (BHR_VR_FP64)");

    ImGui::SeparatorText("Frame rate");
    const float fps = m_vrGov.wallMs > 0.0f ? 1000.0f / m_vrGov.wallMs : 0.0f;
    ui::Readout("Rendering : %.1f fps (%.1f ms apart)", fps, m_vrGov.wallMs);
    ui::Readout("Cost      : %.1f ms %s", m_vrGov.frameMs,
                m_vrGov.costTimed ? "(GPU + CPU, what the governor steers by)" : "(wall time: no GPU timestamps)");
    ui::Readout("Traced    : %u x %u (%.0f%% scale)", m_vrs.activeExtent.width, m_vrs.activeExtent.height,
                m_vrGov.resScale * 100.0f);
    ui::Readout("Density   : %.0f%% of near-hole rays per frame", m_vrGov.density * 100.0f);
    ImGui::SliderFloat("Target FPS", &m_vrGov.targetFps, kVRMinFps, std::max(m_vr->GetDisplayHz(), 60.0f), "%.0f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The governor trades resolution (then sample density) for speed to hold this rate.\n"
                          "It never lets the headset fall below %.0f fps: a slower frame halves the budget at once.\n"
                          "Lower target = sharper picture; the compositor reprojects between frames.", kVRMinFps);

    ImGui::SliderFloat("Lowest resolution", &m_vrGov.minScale, kFloorResScale, 1.0f, "%.2f x");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The governor never renders the eyes below this fraction of their full size. Higher = the\n"
                          "picture stays sharp near the hole and the frame rate drops instead (the headset reprojects).");
    ImGui::SliderFloat("Lowest ray density", &m_vrGov.minDensity, kFloorDensity, 1.0f, "%.2f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Smallest share of the near-hole rays traced each frame; the rest are filled in from\n"
                          "neighbours and earlier frames, which is what smears when it gets low.");

    ImGui::SliderFloat("Analytic far field (M)", &m_vrs.weakFieldM, 0.0f, 100.0f, "%.0f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Rays passing farther than this from the hole (and clear of the disk and objects) use a\n"
                          "closed-form light-bending formula instead of the geodesic integrator: several times faster.\n"
                          "0 = integrate every ray (exact, much slower). Raise it if you see a faint ring in the stars.");

    ImGui::SliderInt("Max geodesic steps", &m_vrs.maxSteps, 16, 192);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("A frame takes at least as long as its slowest ray, and the slowest rays are the ones\n"
                          "circling the photon ring. Rays that run out of steps are drawn black: lower = faster,\n"
                          "but the shadow's edge and the thin rings around it lose detail.");

    ImGui::SeparatorText("View");
    ImGui::SliderFloat("World scale (M per metre)", &m_vrs.worldScale, 0.01f, 100.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("How far one real metre of head movement (and your eye separation) reaches in the scene.\n"
                          "Larger = you are a giant: stronger stereo depth and parallax, the hole looks like a model.");

    ImGui::SeparatorText("In the headset");
    ImGui::Checkbox("Show the GUI in the headset", &m_vrs.panelEnabled);
    ImGui::SetItemTooltip("The menu opens as a panel fixed in front of you; point the right controller at it\n"
                          "and pull the trigger to click. Right menu / A button opens and closes it.");
    ImGui::BeginDisabled(!m_vrs.panelEnabled);
    ImGui::Checkbox("HUD while flying", &m_vrs.hudInHeadset);
    ImGui::SliderFloat("HUD field of view (deg)", &m_vrs.hudFovDeg, 40.0f, 160.0f, "%.0f");
    ImGui::SetItemTooltip("How far around you the flying HUD wraps (a curved sheet, centred on where the head looks).");
    ImGui::SliderFloat("Panel width (m)", &m_vrs.panelWidthM, 0.6f, 3.0f, "%.2f");
    ImGui::SliderFloat("Panel distance (m)", &m_vrs.panelDistM, 0.8f, 4.0f, "%.2f");
    ImGui::EndDisabled();
    ImGui::SliderFloat("Turn rate (deg/s)", &m_vrs.turnRate, 20.0f, 180.0f, "%.0f");
    {
        const VRSystem::Controller& cl = m_vr->GetController(0);
        const VRSystem::Controller& cr = m_vr->GetController(1);
        ui::Readout("Left  : %s  stick %+.2f %+.2f  trigger %.2f", cl.connected ? "ok  " : "none", cl.stick.x, cl.stick.y, cl.trigger);
        ui::Readout("Right : %s  stick %+.2f %+.2f  trigger %.2f", cr.connected ? "ok  " : "none", cr.stick.x, cr.stick.y, cr.trigger);
        ImGui::TextDisabled("Left stick: move. Right stick: turn, up/down. Right trigger: faster, left: slower.\n"
                            "Right menu or A: menu. Left menu or A: recenter.");
    }
    if (ImGui::Button("Recenter"))
        RecenterVR();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Make your current head position and facing the camera's. The mouse / keyboard camera\n"
                          "(orbit, free-fly) still moves the whole rig.");
    ImGui::Checkbox("Mirror both eyes", &m_vrs.mirrorBoth);
    ImGui::Checkbox("Post FX (bloom, tone map, grain)", &m_post.livePostEnabled);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Settings are on the Post FX tab.");

    ImGui::TextWrapped("VR uses the fast preview tracer. The full-quality render is desktop-only.");
}


} // namespace bhr
