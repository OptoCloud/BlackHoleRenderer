// ApplicationVR.cpp - the head-mounted display path of the Application.
//
// Everything VR lives here: per-eye targets and renderers, the per-eye camera,
// the frame-rate governor, compositor submission, the desktop mirror and the
// "VR" UI tab. VRSystem hides the runtime (SteamVR or the simulated headset).

#include "App/Application.h"
#include "App/State/SettingRanges.h"
#include "App/State/Ship.h"
#include "App/AppParts.h"
#include "Trace/TracedBodyGpu.h"
#include "FlatSpace/SkyRenderer.h"
#include "App/Frame/TracerDeps.h"
#include "UI/ImGuiBackend.h"
#include "VR/VRSystem.h"
#include "Utils/Env.h"
#include "Renderer/VkHelpers.h"
#include "Assets/ExrWriter.h"
#include "Utils/Log.h"
#include "VR/HiddenAreaMask.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

namespace bhr {

namespace {

constexpr VkFormat kEyeHdrFormat    = VK_FORMAT_R16G16B16A16_SFLOAT;

double NowSeconds()
{
    using Clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

} // namespace

namespace {
SparseRenderer::InitInfo MakeVREyeInfo(const TracerDeps& deps, const VrState& vrs, int eye)
{
    return MakeSparseInfo(deps, vrs.eyeExtent, vrs.eyeHdr[eye].GetImage(), vrs.eyeHdr[eye].GetView(),
                          vrs.set.singlePrecision);
}
} // namespace

// Apply only after LoadSettings. Otherwise a missing key inherits the
// environment override as its saved default, bypassing PinLaunchOverrides.
void Application::ApplyVREnvOverrides()
{
    EnvFlag("BHR_VR_POST", m_post.livePostEnabled);   // BHR_VR_POST=1: start with post-FX on
    EnvNumber("BHR_VR_FPS", m_vrGov.targetFps, kVRMinFps, 240.0);
    EnvNumber("BHR_VR_STEPS", m_vrs->set.maxSteps, kVrSteps.lo, kVrSteps.hi);
    EnvNumber("BHR_VR_WEAKFIELD", m_vrs->set.weakFieldM, kVrWeakFieldAuto, kVrWeakField.hi);
    EnvNumber("BHR_VR_SCALE", m_vrs->set.worldScale, kVrWorldScale.lo, kVrWorldScale.hi);
}

void Application::ApplyLaunchOverrides()
{
    if (m_vr->IsActive())
    {
        // The user's saved choice, else half the headset's rate.
        m_vrGov.targetFps = VrTargetFps(m_vrGov.chosenFps, m_vr->GetDisplayHz());
        ApplyVREnvOverrides();
        LOG_INFO("VR initialized: '{}', {}x{} per eye, target {:.0f} fps (floor {:.0f} fps)",
                 m_vr->GetHmdName(), m_vrs->eyeExtent.width, m_vrs->eyeExtent.height, m_vrGov.targetFps, kVRMinFps);
        // Pin headset thrusters before the first frame so autosave keeps
        // the desktop flight preference even when it was off.
        if (!m_flight.on)
            m_flight.SetEnabled(true);
    }
    else
        EnvFlag("BHR_VR_POST", m_post.livePostEnabled);   // the same switch for the desktop GPU post FX
    EnvNumber("BHR_BG_DUTY", m_jobs.dutyCycle, 0.05, 1.0);
    if (double cap = 0.0; EnvNumber("BHR_FPS_CAP", cap, 0.0, 1000.0))
        m_pacing.fpsCap = static_cast<int>(cap);
    PinLaunchOverrides(m_settings, SettingsView());
    // Interactive desktop sessions fly (keys and mouse are thrusters) unless the user left
    // flight mode off; the state is saved. Scripted runs and VR keep their own camera.
    if (!Scripted() && !m_vr->IsActive())
        StartFlightMode(m_flight, m_scene.camera,
                        m_settings.file.Has("flight", "on") ? std::optional<bool>(m_flight.on) : std::nullopt);
}

void Application::InitVR()
{
    const auto [device, physicalDevice, allocator, descriptors, pipelineCache] = m_renderer->Gpu();

    // BHR_VR_FP64=1: trace the eyes in double precision (the desktop preview's
    // shader) instead of float32. Much slower; for comparing the two.
    bool fp64 = !m_vrs->set.singlePrecision;
    if (EnvFlag("BHR_VR_FP64", fp64))
        m_vrs->set.singlePrecision = !fp64;

    m_vrs->eyeExtent    = m_vr->GetEyeExtent();
    {
        const VrEyeSize first = VrLevelSize(m_vrGov.level, {m_vrs->eyeExtent.width, m_vrs->eyeExtent.height});
        m_vrs->activeExtent = {first.width, first.height};
    }

    for (int eye = 0; eye < 2; ++eye)
    {
        m_vrs->eyeHdr[eye].Create(allocator, device, m_vrs->eyeExtent.width, m_vrs->eyeExtent.height,
                               kEyeHdrFormat,
                               VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        m_vrs->eyeSubmit[eye].Create(allocator, device, m_vrs->eyeExtent.width, m_vrs->eyeExtent.height,
                                  kEyeSubmitFormat,
                                  VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                  VK_IMAGE_USAGE_SAMPLED_BIT);
        m_vrs->sparse[eye].Init(MakeVREyeInfo(Tracers(), *m_vrs, eye));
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
                hmd::RasterizeHiddenArea(mesh, m_vrs->eyeExtent.width, m_vrs->eyeExtent.height, flipV);
            const size_t hidden = static_cast<size_t>(std::count(mask.begin(), mask.end(), uint8_t{1}));
            m_vrs->sparse[eye].SetHiddenAreaMask(mask.data(), m_vrs->eyeExtent.width, m_vrs->eyeExtent.height);
            LOG_INFO("VR: {} eye hidden-area mask, {} triangles, {:.1f}% of the pixels never traced{}",
                     eye == 0 ? "left" : "right", mesh.size() / 3,
                     100.0 * static_cast<double>(hidden) / static_cast<double>(mask.size()), flipV ? " (flipped)" : "");
        }
    }

    {
        // One lens kernel per resolution level, shared by the eyes and built off the frame.
        m_vrs->lensKernels = std::make_unique<LensKernelCache>(PostContext(), kVrLevels.size(), /*background=*/true);
        for (int eye = 0; eye < 2; ++eye)
        {
            m_vrs->post[eye].ShareLensKernels(*m_vrs->lensKernels);
            m_vrs->post[eye].Init(PostContext(), m_vrs->eyeExtent, m_vrs->eyeHdr[eye].GetView());
            const std::array<VkImageView, 2> sources = {m_vrs->eyeHdr[eye].GetView(), m_vrs->post[eye].GetOutputView()};
            m_vrs->display[eye].Create(device, pipelineCache);
            m_vrs->display[eye].Bind(device, allocator, *descriptors, sources, m_vrs->eyeExtent);
        }
    }
    // The sky is the physical starfield in VR too (skyProcedural, the default): the cubemap is
    // only a 16 px stub now, so forcing it here gave an extremely blurry sky.

    // The headset flies with thrusters like the desktop: flight mode on, the ship's own view.
    m_flight.SetEnabled(true);
    if (m_scene.camera.GetMode() != CameraMode::FreeFly)
        m_scene.camera.SwitchToFreeFly();

    m_vrGov.statsClock = NowSeconds();
}

void Application::ShutdownVR()
{
    VkDevice device = m_renderer->GetDevice();
    if (device != VK_NULL_HANDLE && m_vrs->eyeExtent.width != 0)
    {
        vkDeviceWaitIdle(device);
        for (GpuPostChain& p : m_vrs->post) p.Shutdown();
        m_vrs->lensKernels.reset();
        for (int eye = 0; eye < 2; ++eye)
        {
            m_vrs->sparse[eye].Shutdown(device, m_renderer->GetAllocator());
            m_vrs->display[eye].Destroy(device, m_renderer->GetAllocator());
            m_vrs->eyeHdr[eye].Destroy(m_renderer->GetAllocator(), device);
            if (eye == 0) m_vrs->panelImage.Destroy(m_renderer->GetAllocator(), device);
            m_vrs->eyeSubmit[eye].Destroy(m_renderer->GetAllocator(), device);
        }
        m_vrs->eyeExtent = {};
    }
    m_vr->Shutdown();
}

void Application::RefreshVRRenderers()
{
    for (int eye = 0; eye < 2; ++eye)
        m_vrs->sparse[eye].Resize(MakeVREyeInfo(Tracers(), *m_vrs, eye));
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
    const bool menuBtn = R.connected && (R.menu || R.a);
    if (menuBtn && !m_vrs->prevMenuBtn)
        SetUiState(m_shell.ui == UiState::Menu ? UiState::Fly : UiState::Menu);
    m_vrs->prevMenuBtn = menuBtn;

    const bool recenterBtn = L.connected && (L.menu || L.a);
    if (recenterBtn && !m_vrs->prevRecenterBtn)
        RecenterVR();
    m_vrs->prevRecenterBtn = recenterBtn;

    // ---- Menu: either hand's ray is the mouse ----------------------------------------
    // The pointer steps both hands over the panels; the hand that owns the mouse is fed to ImGui
    // after the window backend's input (FeedVrPointer, from the NewFrame hook in RenderVRFrame).
    std::array<vrpanel::PanelView, vrpanel::kPanelCount> panels{};
    vrpanel::PanelView& menu = panels[static_cast<size_t>(vrpanel::PanelId::Menu)];
    if (m_shell.ui == UiState::Menu && m_vrs->set.panelEnabled && m_vrs->panelExtent.width != 0)
    {
        menu.visible = menu.pointable = true;
        menu.trackingFromPanel = m_vrs->menuPose;
        menu.shape = vrpanel::Shape{static_cast<double>(m_vrs->set.panelWidthM),
                                    static_cast<double>(m_vrs->panelExtent.height) / static_cast<double>(m_vrs->panelExtent.width), 0.0};
        menu.pixelW = m_vrs->panelExtent.width;
        menu.pixelH = m_vrs->panelExtent.height;
    }
    const double pointerDt = std::min(static_cast<double>(m_timer.DeltaTime()), 0.1);
    for (int hand = 0; hand < 2; ++hand)
    {
        const vrpanel::HandInput in = m_vr->GetHand(hand);
        vrpanel::HandOutput& out = m_vrs->handOut[hand];
        out = vrpanel::StepHand(m_vrs->hand[hand], in, panels, hand, pointerDt, m_vrs->pointerTuning);
        m_vr->Haptic(hand, out.hapticSeconds, out.hapticAmplitude);

        VRSystem::PointerVisual visual;
        visual.beamVisible = out.beamVisible && in.aimValid && out.beamLength >= VRSystem::kBeamLengthM;
        visual.beamOrigin = in.aim.origin;
        visual.beamDir = in.aim.dir;
        visual.dotVisible = out.hasHit;
        visual.dotPose = out.hitFrame;
        visual.dotPose[3] += visual.dotPose[2] * 0.006;       // a few millimetres towards the viewer
        visual.pressed = out.left || out.right;
        m_vr->SetPointerVisual(hand, visual);
    }
    m_vrs->mouseOwner = vrpanel::PickMouseOwner(m_vrs->handOut, m_vrs->mouseOwner);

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
    const DMat4 worldFromHead = worldFromRig * (m_vrs->recenterInv * m_vr->GetHeadPose());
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
    const double yawAccel = glm::radians(static_cast<double>(m_vrs->set.turnRate)) * 4.0;
    const double yawInput = tx * yawAccel * dt / sens;
    if (const char* msg = StepShip(m_flight, m_scene, TracedBody(), dt, keys, yawInput, 0.0, 0.0, L.trigger > 0.5f, &thrustDir,
                                   m_nearStarsOn && TracedBody().skyProcedural ? &m_nearStars->Field() : nullptr))
        ShowToast(msg, 6.0);
}

// --------------------------------------------------------------------------
// In-headset panel
// --------------------------------------------------------------------------
void Application::RenderVRPanel(VkCommandBuffer cmd, VkExtent2D window)
{
    m_vrs->panelDrawn = false;
    // BHR_VR_PANEL_TEST=1 draws the panel image on the simulated headset too (it is
    // never shown there): exercises this path under the validation layers.
    static const bool testOnSim = EnvFlag("BHR_VR_PANEL_TEST");
    const bool wanted = m_vrs->set.panelEnabled && (m_shell.ui == UiState::Menu || m_vrs->set.hudInHeadset);
    const bool usable = m_vr->EnsureOverlay() || testOnSim;
    if (!wanted || !usable || window.width == 0 || window.height == 0)
        return;

    VkDevice device = m_renderer->GetDevice();
    if (m_vrs->panelExtent.width != window.width || m_vrs->panelExtent.height != window.height)
    {
        // One frame in flight in VR (see RenderVRFrame), and this runs before the
        // frame is submitted: nothing on the GPU still uses the old image.
        m_vrs->panelImage.Destroy(m_renderer->GetAllocator(), device);
        m_vrs->panelImage.Create(m_renderer->GetAllocator(), device, window.width, window.height, m_renderer->GetUiFormat(),
                              VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        m_vrs->panelExtent = window;
    }

    auto barrier = [&](VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess, VkAccessFlags dstAccess,
                       VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage) {
        CmdImageBarrier(cmd, m_vrs->panelImage.GetImage(), from, to, srcStage, srcAccess, dstStage, dstAccess);
    };
    // The whole image is cleared each frame, so its old contents (and layout) do not matter.
    barrier(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    ImGuiBackend::RenderAgain(cmd, m_vrs->panelImage.GetView(), window, /*clear=*/true);
    barrier(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    m_vrs->panelDrawn = true;
}

bool Application::VrHeadBasis(DVec3& fwd, DVec3& right, DVec3& up) const
{
    if (!m_vr->IsActive() || !m_vr->HasHeadPose())
        return false;
    const DMat4 worldFromRig  = glm::inverse(m_scene.camera.GetViewMatrix());
    const DMat4 worldFromHead = worldFromRig * (m_vrs->recenterInv * m_vr->GetHeadPose());
    fwd   = glm::normalize(-DVec3(worldFromHead[2]));
    right = glm::normalize(DVec3(worldFromHead[0]));
    up    = glm::normalize(DVec3(worldFromHead[1]));
    return true;
}

void Application::SubmitVRPanel()
{
    if (!m_vr->HasOverlay())
        return;
    if (!m_vrs->panelDrawn)
    {
        m_vr->SetOverlayVisible(false);
        m_vrs->panelWasMenu = false;
        return;
    }
    const bool menu = m_shell.ui == UiState::Menu;
    if (menu)
    {
        // Opened: put the panel in front of where the head faces now, upright, and
        // leave it there (a panel that follows the head cannot be pointed at).
        if (!m_vrs->panelWasMenu && m_vr->HasHeadPose())
        {
            const DMat4& head = m_vr->GetHeadPose();
            DVec3 fwd = -DVec3(head[2]);
            fwd.y = 0.0;
            fwd = glm::length(fwd) > 1e-6 ? glm::normalize(fwd) : DVec3(0.0, 0.0, -1.0);
            const DVec3 pos = DVec3(head[3]) + fwd * static_cast<double>(m_vrs->set.panelDistM);
            const double yaw = std::atan2(-fwd.x, -fwd.z);
            DMat4 pose = glm::rotate(DMat4(1.0), yaw, DVec3(0.0, 1.0, 0.0));
            pose[3] = DVec4(pos, 1.0);
            m_vrs->menuPose = pose;
        }
        m_vr->SetOverlayCurvature(1e-4f);            // the menu stays flat: it is pointed at
        m_vr->SetOverlayInTracking(m_vrs->menuPose, m_vrs->set.panelWidthM);
    }
    else
    {
        // Flying: the HUD rides with the head and wraps around the field of view: a cylinder of
        // radius r = the panel distance with the head on its axis, theta wide (arc = r theta),
        // centred on the line of sight. curvature = width / (2 pi r) = theta / (2 pi).
        const double r     = static_cast<double>(m_vrs->set.panelDistM);
        const double theta = glm::radians(static_cast<double>(std::clamp(m_vrs->set.hudFovDeg, 40.0f, 160.0f)));
        DMat4 pose(1.0);
        pose[3] = DVec4(0.0, 0.0, -r, 1.0);
        m_vr->SetOverlayCurvature(static_cast<float>(theta / (2.0 * glm::pi<double>())));
        m_vr->SetOverlayHeadLocked(pose, static_cast<float>(r * theta));
    }
    m_vrs->panelWasMenu = menu;

    VRSystem::VulkanHandles vk{};
    vk.instance       = m_renderer->GetInstance();
    vk.physicalDevice = m_renderer->GetPhysicalDevice();
    vk.device         = m_renderer->GetDevice();
    vk.queue          = m_renderer->GetGraphicsQueue();
    vk.queueFamily    = m_renderer->GetQueueFamily();
    m_vr->SubmitOverlay(vk, m_vrs->panelImage.GetImage(), m_vrs->panelExtent.width, m_vrs->panelExtent.height,
                       m_renderer->GetUiFormat());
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
    m_vrs->recenterInv = glm::inverse(zero);
    m_vrs->recentered  = true;
}

// The desktop camera (orbit / free-fly) is the RIG: its view space is the
// headset's tracking space after recentering, so the mouse and keyboard still
// fly the viewer around while the head looks about within it. Tracking-space
// distances are metres; m_vrs->set.worldScale converts them to scene units (M), which
// scales head motion and the eye separation together.
CameraData Application::BuildVREyeCamera(int eye, VkExtent2D activeExtent) const
{
    VrEyePose pose;
    pose.headPose    = m_vr->GetHeadPose();
    pose.recenterInv = m_vrs->recenterInv;
    pose.eyeToHead   = m_vr->GetEyeToHead(eye);
    m_vr->GetEyeTangents(eye, pose.left, pose.right, pose.bottom, pose.top);
    pose.worldScale  = static_cast<double>(m_vrs->set.worldScale);
    return BuildVrEyeCamera(m_scene.camera, pose, m_timer.ElapsedTime(), activeExtent.width, activeExtent.height);
}

} // namespace bhr
