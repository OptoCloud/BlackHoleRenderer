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

// What the compositor is handed. 8-bit sRGB is the one format every OpenVR
// Vulkan compositor path accepts; the blit into it applies the display encode,
// exactly as the desktop blit into the sRGB swapchain does.
constexpr VkFormat kEyeSubmitFormat = VK_FORMAT_R8G8B8A8_SRGB;
constexpr VkFormat kEyeHdrFormat    = VK_FORMAT_R16G16B16A16_SFLOAT;

// Governor range. The budget is the fraction of a full-size eye's NEAR-HOLE rays
// (the ones that need the geodesic integrator) traced each frame. Rays that pass
// far from the hole are closed-form and effectively free, so the far sky is
// always drawn at every pixel; the budget only decides how the expensive region
// is paid for: render scale and sample density drop together, so the picture
// softens rather than turning sparse and flickery at full resolution.
// The floors are the user's (VR page: the "Lowest resolution" and "Lowest ray density"
// sliders): the governor may not go
// below them, so near the hole the frame rate gives way before the picture does (the
// headset's compositor reprojects between frames). Absolute limits of the sliders:
constexpr float kFloorResScale = 0.25f;
constexpr float kFloorDensity  = 1.0f / 12.0f;   // below this the fill-in leaves holes

void Barrier(VkCommandBuffer cmd, VkImage image,
             VkImageLayout oldLayout, VkImageLayout newLayout,
             VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
             VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
    CmdImageBarrier(cmd, image, oldLayout, newLayout, srcStage, srcAccess, dstStage, dstAccess);
}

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
    const double scale = static_cast<double>(m_vrs.worldScale);

    DMat4 rigFromHead = m_vrs.recenterInv * m_vr->GetHeadPose();
    rigFromHead[3] = DVec4(DVec3(rigFromHead[3]) * scale, 1.0);

    DMat4 headFromEye = m_vr->GetEyeToHead(eye);
    headFromEye[3] = DVec4(DVec3(headFromEye[3]) * scale, 1.0);

    const DMat4 worldFromRig = glm::inverse(m_scene.camera.GetViewMatrix());
    const DMat4 worldFromEye = worldFromRig * rigFromHead * headFromEye;
    const DMat4 viewD        = glm::inverse(worldFromEye);

    // Off-axis frustum straight from the headset's per-eye tangents. The shaders
    // only unproject NDC through invViewProj, so any valid projection works.
    double l, r, b, t;
    m_vr->GetEyeTangents(eye, l, r, b, t);
    const double n = m_scene.camera.GetNearPlane();
    const double f = m_scene.camera.GetFarPlane();
    const DMat4 projD     = glm::frustumRH_ZO(l * n, r * n, b * n, t * n, n, f);
    const DMat4 viewProjD = projD * viewD;

    CameraData data{};
    data.view        = Mat4(viewD);
    data.proj        = Mat4(projD);
    data.invView     = Mat4(worldFromEye);
    data.invProj     = Mat4(glm::inverse(projD));
    data.viewProj    = Mat4(viewProjD);
    data.invViewProj = Mat4(glm::inverse(projD * CameraRelative(viewD)));
    data.positionWS  = Vec3(DVec3(worldFromEye[3]));
    data.time        = m_timer.ElapsedTime();
    data.resolution  = Vec2(static_cast<float>(activeExtent.width), static_cast<float>(activeExtent.height));
    data.nearPlane   = static_cast<float>(n);
    data.farPlane    = static_cast<float>(f);
    return data;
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
void Application::UpdateVRQuality()
{
    const float wallMs = m_timer.DeltaTime() * 1000.0f;
    if (wallMs <= 0.0f)
        return;
    m_vrGov.wallMs = (m_vrGov.wallMs <= 0.0f) ? wallMs : glm::mix(m_vrGov.wallMs, wallMs, 0.15f);

    // What the frame cost, rather than how far apart the compositor let the frames be: the
    // wall time is quantised to display refreshes (a frame that fits reads exactly one
    // interval, one that just misses reads two), the GPU timestamps of the previous frame plus
    // the CPU time spent recording it are not. The frame loop is serial (the queue-idle wait
    // in RenderVRFrame), so their sum is the frame's critical path, and the previous frame's
    // timestamps are complete here. Without timestamps (none recorded, not available) the
    // wall time is used as before.
    float gpuMs = 0.0f;
    m_vrGov.costTimed = m_vrGov.lastSubmitted && m_renderer.GetTimestamps().SlotSpanMs(m_renderer.GetDevice(), m_vrGov.lastSlot, gpuMs);
    m_vrGov.gpuMs = m_vrGov.costTimed ? gpuMs : 0.0f;
    const float dtMs = m_vrGov.costTimed ? gpuMs + m_vrGov.cpuMs : wallMs;
    // The measured cost leaves out the compositor's own GPU work (distortion, reprojection)
    // and the CPU outside the measured span; it aims a tenth below the frame interval.
    // Wall time already contains both.
    constexpr float kCostAim = 0.9f;
    const float aim = m_vrGov.costTimed ? kCostAim : 1.0f;

    // A lone stall (file dialog, window drag, shader compile) says nothing about
    // render cost; only react if it persists.
    if (dtMs > 250.0f && ++m_vrGov.hitchFrames < 3)
        return;
    if (dtMs <= 250.0f)
        m_vrGov.hitchFrames = 0;

    m_vrGov.frameMs = (m_vrGov.frameMs <= 0.0f) ? dtMs : glm::mix(m_vrGov.frameMs, dtMs, 0.15f);
    m_vrGov.worstMs = std::max(m_vrGov.worstMs, dtMs);

    const float targetFps = std::max(m_vrGov.targetFps, kVRMinFps);
    const float targetMs  = aim * 1000.0f / targetFps;
    const float floorMs   = aim * 1000.0f / kVRMinFps;

    if (dtMs > targetMs * 1.08f)
    {
        ++m_vrGov.overruns;
        float cut = 1.0f;
        if (dtMs > floorMs)
        {
            cut = (m_vrGov.overruns >= 2) ? 0.5f : 0.7f;    // the floor is defended immediately
            ++m_vrGov.framesBelowFloor;
        }
        else if (m_vrGov.overruns >= 2)                     // one late frame is noise; two is load
            cut = std::clamp(std::pow(targetMs / dtMs, 0.75f), 0.6f, 1.0f);
        if (cut < 1.0f)
        {
            m_vrGov.budget *= cut;
            m_vrGov.ceiling = m_vrGov.budget;
        }
    }
    else
    {
        m_vrGov.overruns = 0;
        m_vrGov.ceiling  = std::min(m_vrGov.ceiling * 1.0015f, 1.0f);
        if (dtMs < targetMs * 0.88f && m_vrGov.frameMs < targetMs * 0.88f)
        {
            m_vrGov.budget *= 1.03f;                        // clear headroom
            m_vrGov.ceiling = std::max(m_vrGov.ceiling, m_vrGov.budget);
        }
        else if (m_vrGov.budget < m_vrGov.ceiling)
            m_vrGov.budget = std::min(m_vrGov.budget * 1.01f, m_vrGov.ceiling);   // on target: probe
    }

    const float kMinResScale = std::clamp(m_vrGov.minScale, kFloorResScale, 1.0f);
    const float kMinDensity  = std::clamp(m_vrGov.minDensity, kFloorDensity, 1.0f);
    const float kMinBudget   = kMinResScale * kMinResScale * kMinDensity;
    m_vrGov.budget = std::clamp(m_vrGov.budget, kMinBudget, 1.0f);
    // BHR_VR_BUDGET=<0..1> pins the budget (governor off): for measuring cost.
    EnvNumber("BHR_VR_BUDGET", m_vrGov.budget, kMinBudget, 1.0);

    // Spend the budget on resolution and density together (scale^2 * density).
    m_vrGov.resScale = std::clamp(std::pow(m_vrGov.budget, 0.25f), kMinResScale, 1.0f);
    m_vrGov.density  = std::clamp(m_vrGov.budget / (m_vrGov.resScale * m_vrGov.resScale), kMinDensity, 1.0f);

    // Even dimensions, never below a usable minimum.
    auto scaled = [&](uint32_t full) {
        const auto v = static_cast<uint32_t>(static_cast<float>(full) * m_vrGov.resScale + 0.5f) & ~1u;
        return std::clamp(v, 64u, full);
    };
    m_vrs.activeExtent = {scaled(m_vrs.eyeExtent.width), scaled(m_vrs.eyeExtent.height)};
}

bool Application::RenderVRFrame(long frameNo)
{
    m_vr->PollEvents();
    if (m_vr->QuitRequested())
        return false;

    // Pacing. WaitGetPoses blocks until the compositor wants a frame and latches
    // the head pose for it; the GPU keeps working on the previous frame meanwhile.
    // Then let that previous frame finish before recording the next. The camera and
    // hole UBOs are now recorded into the command buffer, but the single frame in
    // flight is still relied on by host-side work done before BeginFrame's fence wait:
    // UpdateUniverseNav writes the near-star slot ring (safe only with at most two frames
    // in flight), RenderVRPanel destroys and recreates the panel image on a resize, and
    // the panel's first barrier does not wait for the compositor's read of the last
    // frame. It also makes the previous frame's timestamps complete for the governor.
    // Whether overlapping frames would judder against the compositor's pacing cannot be
    // checked without a headset; until it is, the wait stays.
    m_vr->WaitGetPoses();
    m_renderer.WaitQueueIdle();
    const double recordStart = NowSeconds();     // the CPU part of this frame's cost starts here
    UpdateVRQuality();

    if (!m_vrs.recentered)
        RecenterVR();
    if (!m_flight.on)                    // saved settings may have switched it off: the headset flies on thrusters
        m_flight.SetEnabled(true);
    UpdateVRControls();
    SyncCameraVelocity();
    UpdateUniverseNav();                 // star parallax and the near stars follow the headset too

    if (!m_renderer.BeginFrame())
    {
        m_vrGov.lastSubmitted = false;
        if (m_renderer.WasResized())
            HandleResize();
        return true;
    }
    m_vrGov.lastSlot = m_renderer.FrameIndex();

    VkCommandBuffer  cmd    = m_renderer.GetCurrentCmd();
    // Recorded into the frame (like the desktop path), not a host write: correct even
    // without the queue-idle wait above.
    m_blackHole->Record(cmd, TracedBody());
    const VkExtent2D active = m_vrs.activeExtent;
    auto&            stamps = m_renderer.GetTimestampsMut();

    stamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, "VRBegin");
    // Both eyes' trace dispatches are recorded back to back (no barrier between)
    // so the GPU overlaps them: see SparseRenderer::RenderBegin.
    for (int eye = 0; eye < 2; ++eye)
    {
        m_vrs.sparse[eye].SetActiveExtent(active.width, active.height);
        // With the weak-field split on, far rays are always drawn and the near
        // density thins the integrated ones; with it off, every ray is integrated
        // and the plain sample density has to do the thinning.
        m_vrs.sparse[eye].SetFixedDensity(m_vrGov.density);
        m_vrs.sparse[eye].SetNearDensity(m_vrGov.density);
        m_vrs.sparse[eye].SetWeakFieldImpact(m_vrs.weakFieldM);
        m_vrs.sparse[eye].SetPreviewSteps(static_cast<uint32_t>(std::max(m_vrs.maxSteps, 8)));
        m_vrs.sparse[eye].RenderBegin(cmd, BuildVREyeCamera(eye, active), /*cameraMoved=*/true);
    }
    for (int eye = 0; eye < 2; ++eye)
        m_vrs.sparse[eye].RenderTrace(cmd);
    stamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, "VR trace");
    for (int eye = 0; eye < 2; ++eye)
        m_vrs.sparse[eye].RenderEnd(cmd);
    stamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, "VR resolve");

    // Optional post-FX: grade each eye's HDR into its post image, which then
    // takes the HDR image's place as the source of everything below.
    const bool postOn = m_post.livePostEnabled;
    ++m_vrs.frameCounter;
    if (postOn)
    {
        for (int eye = 0; eye < 2; ++eye)
            m_vrs.post[eye].Record(cmd, active, m_post.resolved, m_vrs.frameCounter);
        stamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, "VR post FX");
    }

    // The display pass, out of place, into each eye's display image (left in
    // TRANSFER_SRC_OPTIMAL): post off, exposure + Reinhard as the desktop preview (source 0);
    // post on, a copy of the graded image (source 1). Both with the output dither, a new
    // pattern every frame (the head always moves) and a different one per eye.
    for (int eye = 0; eye < 2; ++eye)
        m_vrs.display[eye].Record(cmd, active,
                                  {.transform      = postOn ? DisplayTransform::Passthrough : DisplayTransform::ExposureReinhard,
                                   .exposureEV     = m_tile.GetExposureEV(),
                                   .ditherStrength = DitherStrength(),
                                   .ditherSeed     = m_vrs.frameCounter * 2u + static_cast<uint32_t>(eye)},
                                  postOn ? 1 : 0);

    // Traced sub-rectangle -> the top-left of the submit image, 1:1 (sRGB encode only). The
    // compositor is told which rectangle that is (texture bounds, Submit below) and resamples
    // it once for its lens distortion, instead of a linear upscale here and a second resample
    // there. One more column and row repeat the edge, so the compositor's bilinear taps at the
    // bounds' edge read the picture, not an old frame.
    const auto aw = static_cast<int32_t>(active.width), ah = static_cast<int32_t>(active.height);
    const auto ew = static_cast<int32_t>(m_vrs.eyeExtent.width), eh = static_cast<int32_t>(m_vrs.eyeExtent.height);
    for (int eye = 0; eye < 2; ++eye)
    {
        // The display pass's image holds this eye's final display-referred linear picture.
        const VkImage hdr    = m_vrs.display[eye].GetImage();
        const VkImage submit = m_vrs.eyeSubmit[eye].GetImage();
        // Only the active rectangle (and its edge copy) is written; what lies outside is
        // never shown, so the old contents can be discarded. After the compositor's and the
        // mirror's reads of the last frame.
        Barrier(cmd, submit, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

        // src rectangle -> dst rectangle, same size (nearest: a copy with the sRGB encode).
        VkImageBlit2 regions[4]{};
        uint32_t     n = 0;
        auto add = [&](int32_t sx0, int32_t sy0, int32_t sx1, int32_t sy1, int32_t dx, int32_t dy) {
            VkImageBlit2& r = regions[n++];
            r.sType = VK_STRUCTURE_TYPE_IMAGE_BLIT_2;
            r.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            r.srcOffsets[0] = {sx0, sy0, 0};
            r.srcOffsets[1] = {sx1, sy1, 1};
            r.dstOffsets[0] = {dx, dy, 0};
            r.dstOffsets[1] = {dx + (sx1 - sx0), dy + (sy1 - sy0), 1};
        };
        add(0, 0, aw, ah, 0, 0);
        if (aw < ew)            add(aw - 1, 0, aw, ah, aw, 0);              // right edge column
        if (ah < eh)            add(0, ah - 1, aw, ah, 0, ah);              // bottom edge row
        if (aw < ew && ah < eh) add(aw - 1, ah - 1, aw, ah, aw, ah);        // corner

        VkBlitImageInfo2 blit{};
        blit.sType          = VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2;
        blit.srcImage       = hdr;
        blit.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        blit.dstImage       = submit;
        blit.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        blit.regionCount    = n;
        blit.pRegions       = regions;
        blit.filter         = VK_FILTER_NEAREST;
        vkCmdBlitImage2(cmd, &blit);

        // The compositor requires TRANSFER_SRC_OPTIMAL at Submit; the mirror blit
        // below reads the same layout.
        Barrier(cmd, submit, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    }

    // Desktop mirror: each shown eye fills its slice of the window, cropped (not
    // stretched) to the slice's aspect ratio.
    const VkExtent2D window = m_renderer.GetSwapchainExtent();
    {
        const int   eyes        = m_vrs.mirrorBoth ? 2 : 1;
        const float sliceAspect = (static_cast<float>(window.width) / static_cast<float>(eyes))
                                / static_cast<float>(std::max(window.height, 1u));
        const int32_t W = aw, H = ah;   // the eye's picture: the active rectangle at the top-left
        int32_t cw = W, ch = H;
        if (static_cast<float>(W) / static_cast<float>(H) > sliceAspect)
            cw = std::clamp(static_cast<int32_t>(static_cast<float>(H) * sliceAspect), 1, W);
        else
            ch = std::clamp(static_cast<int32_t>(static_cast<float>(W) / sliceAspect), 1, H);
        const VkOffset2D srcMin{(W - cw) / 2, (H - ch) / 2};
        const VkOffset2D srcMax{srcMin.x + cw, srcMin.y + ch};

        std::vector<Renderer::SwapchainBlit> blits;
        for (int eye = 0; eye < eyes; ++eye)
            blits.push_back({m_vrs.eyeSubmit[eye].GetImage(), srcMin, srcMax,
                             static_cast<float>(eye) / static_cast<float>(eyes),
                             static_cast<float>(eye + 1) / static_cast<float>(eyes)});
        m_renderer.BlitImagesToSwapchain(blits);
    }

    m_imgui->NewFrame();
    DrawUI();
    m_imgui->Render(cmd, m_renderer.GetCurrentImageView(), window);
    RenderVRPanel(cmd, window);

    m_renderer.EndFrame();
    m_vrGov.cpuMs         = static_cast<float>((NowSeconds() - recordStart) * 1000.0);
    m_vrGov.lastSubmitted = true;

    // The frame's commands are on the queue: hand both eyes to the compositor.
    VRSystem::VulkanHandles vk{};
    vk.instance       = m_renderer.GetInstance();
    vk.physicalDevice = m_renderer.GetPhysicalDevice();
    vk.device         = m_renderer.GetDevice();
    vk.queue          = m_renderer.GetGraphicsQueue();
    vk.queueFamily    = m_renderer.GetQueueFamily();
    const VRSystem::TextureBounds bounds{0.0f, 0.0f,
                                         static_cast<float>(aw) / static_cast<float>(ew),
                                         static_cast<float>(ah) / static_cast<float>(eh)};
    for (int eye = 0; eye < 2; ++eye)
        m_vr->Submit(eye, vk, m_vrs.eyeSubmit[eye].GetImage(),
                    m_vrs.eyeExtent.width, m_vrs.eyeExtent.height, kEyeSubmitFormat, bounds);
    SubmitVRPanel();

    // BHR_VR_LOG=1: a line of governor stats every two seconds (headless checks).
    static const bool logStats = EnvFlag("BHR_VR_LOG");
    if (logStats && NowSeconds() - m_vrGov.statsClock > 2.0)
    {
        LOG_INFO("VR: {:.1f} fps ({:.1f} ms apart); cost {} avg {:.1f} ms (GPU {:.1f} + CPU {:.1f}), worst {:.1f} ms; "
                 "scale {:.0f}% ({}x{}), density {:.0f}%, frames below {:.0f} fps: {}",
                 m_vrGov.wallMs > 0.0f ? 1000.0f / m_vrGov.wallMs : 0.0f, m_vrGov.wallMs,
                 m_vrGov.costTimed ? "(timed)" : "(wall)", m_vrGov.frameMs, m_vrGov.gpuMs, m_vrGov.cpuMs, m_vrGov.worstMs,
                 m_vrGov.resScale * 100.0f, active.width, active.height, m_vrGov.density * 100.0f,
                 kVRMinFps, m_vrGov.framesBelowFloor);
        for (const auto& [name, ms] : m_renderer.GetTimestamps().GetAllTimesMs())
            LOG_INFO("VR:   GPU {:<14} {:.2f} ms", name, ms);
        m_vrGov.statsClock = NowSeconds();
        m_vrGov.worstMs    = 0.0f;
    }

    // BHR_VR_SHOT=<frame>: write both eyes' traced HDR (linear EXR) and exit.
    static const long shotFrame = [] { long f = -1; EnvNumber("BHR_VR_SHOT", f, 0.0, 2e9); return f; }();
    if (shotFrame >= 0 && frameNo >= shotFrame)
    {
        const char* names[2] = {"vr_left.exr", "vr_right.exr"};
        for (int eye = 0; eye < 2; ++eye)
        {
            const std::vector<uint16_t> px =
                m_renderer.ReadbackImageRGBA16F(postOn ? m_vrs.post[eye].GetOutputImage() : m_vrs.eyeHdr[eye].GetImage(),
                                                active.width, active.height);
            const std::vector<ExrLayer> layers = {{"", ExrLayer::Format::RGBA16F, px.data()}};
            const bool ok = !px.empty() && WriteMultiLayerExr(names[eye], active.width, active.height, layers, "");
            LOG_INFO("VR eye capture {} ({}x{}): {}", names[eye], active.width, active.height, ok ? "ok" : "FAILED");
        }
        return false;
    }

    return true;
}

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

void Application::DrawVRPostPanel()
{
    ImGui::TextWrapped("Post FX on the GPU every frame, on the preview and in VR. The same settings grade "
        "the finished render (render mode) and the PostProcessor.");
    ImGui::Separator();

    ImGui::Checkbox("Enable post FX", &m_post.livePostEnabled);
    ImGui::BeginDisabled(!m_post.livePostEnabled);
    DrawPostSettingsControls();
    ImGui::EndDisabled();
}

} // namespace bhr
