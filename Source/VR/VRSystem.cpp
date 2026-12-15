#include "VRSystem.h"
#include "HiddenAreaMask.h"

#include "Utils/Log.h"
#include "Utils/Env.h"

#if BHR_HAVE_OPENVR
#include <openvr.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <thread>

namespace bhr {

namespace {

double NowSeconds()
{
    using Clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

// Simulated headset: roughly a Valve Index at 100% render scale.
constexpr uint32_t kSimEyeWidth  = 2016;
constexpr uint32_t kSimEyeHeight = 2240;
constexpr double   kSimIpd       = 0.063;   // metres
constexpr float    kSimHz        = 90.0f;

std::vector<std::string> SplitSpaceSeparated(const std::string& s)
{
    std::vector<std::string> out;
    std::istringstream iss(s);
    for (std::string tok; iss >> tok;)
        out.push_back(tok);
    return out;
}

#if BHR_HAVE_OPENVR
// OpenVR 3x4 row-major pose -> glm column-major 4x4.
DMat4 ToMat4(const vr::HmdMatrix34_t& m)
{
    DMat4 r(1.0);
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col)
            r[col][row] = static_cast<double>(m.m[row][col]);
    return r;
}

vr::HmdMatrix34_t ToHmd34(const DMat4& m)
{
    vr::HmdMatrix34_t o{};
    for (int r = 0; r < 3; ++r)
        for (int col = 0; col < 4; ++col)
            o.m[r][col] = static_cast<float>(m[col][r]);
    return o;
}

// Legacy (pre-action-manifest) controller state: works with every SteamVR
// controller through its default legacy binding. Which axis is the stick and
// which the trigger differs per controller, so the axis types are asked for.
void ReadController(vr::IVRSystem* sys, vr::TrackedDeviceIndex_t idx, const vr::TrackedDevicePose_t* poses,
                    VRSystem::Controller& out)
{
    out = {};
    if (idx == vr::k_unTrackedDeviceIndexInvalid || idx >= vr::k_unMaxTrackedDeviceCount)
        return;
    vr::VRControllerState_t st{};
    if (!sys->GetControllerState(idx, &st, sizeof(st)))
        return;
    out.connected = true;
    if (poses[idx].bPoseIsValid)
    {
        out.pose = ToMat4(poses[idx].mDeviceToAbsoluteTracking);
        out.poseValid = true;
    }
    auto pressed = [&](int button) { return (st.ulButtonPressed & vr::ButtonMaskFromId(static_cast<vr::EVRButtonId>(button))) != 0; };
    auto touched = [&](int button) { return (st.ulButtonTouched & vr::ButtonMaskFromId(static_cast<vr::EVRButtonId>(button))) != 0; };
    bool haveStick = false, haveTrigger = false, havePad = false;
    Vec2 pad(0.0f);
    for (int i = 0; i < static_cast<int>(vr::k_unControllerStateAxisCount); ++i)
    {
        const int type = sys->GetInt32TrackedDeviceProperty(idx, static_cast<vr::ETrackedDeviceProperty>(vr::Prop_Axis0Type_Int32 + i));
        const vr::VRControllerAxis_t& ax = st.rAxis[i];
        const int button = vr::k_EButton_Axis0 + i;
        if (type == vr::k_eControllerAxis_Joystick && !haveStick)
        {
            out.stick = Vec2(ax.x, ax.y);
            out.stickClick = pressed(button);
            haveStick = true;
        }
        else if (type == vr::k_eControllerAxis_TrackPad && !havePad)
        {
            if (touched(button)) pad = Vec2(ax.x, ax.y);
            havePad = true;
        }
        else if (type == vr::k_eControllerAxis_Trigger)
        {
            if (!haveTrigger) { out.trigger = ax.x; haveTrigger = true; }
            else              out.grip = std::max(out.grip, ax.x);
        }
    }
    if (!haveStick && havePad)
        out.stick = pad;
    out.triggerClick = pressed(vr::k_EButton_SteamVR_Trigger) || out.trigger > 0.75f;
    out.gripClick    = pressed(vr::k_EButton_Grip);
    out.menu         = pressed(vr::k_EButton_ApplicationMenu);
    out.a            = pressed(vr::k_EButton_A);
}
#endif

} // namespace

VRSystem::~VRSystem()
{
    Shutdown();
}

bool VRSystem::Init(bool simulate)
{
    if (IsActive())
        return true;

    if (simulate)
    {
        m_backend      = Backend::Simulated;
        m_hmdName      = "Simulated headset";
        m_displayHz    = kSimHz;
        m_eyeExtent    = {kSimEyeWidth, kSimEyeHeight};
        // BHR_VR_SIM_EYE=<pixels>: square eye of that size instead (e.g. 2688 = Bigscreen Beyond).
        uint32_t eye = 0;
        if (EnvNumber("BHR_VR_SIM_EYE", eye, 256, 4096))
            m_eyeExtent = {eye, eye};
        m_simStart     = NowSeconds();
        m_simNextVsync = m_simStart;
        LOG_INFO("VR: simulated headset ({}x{} per eye, {} Hz)", m_eyeExtent.width, m_eyeExtent.height, m_displayHz);
        return true;
    }

#if BHR_HAVE_OPENVR
    // Cheap checks first: VR_Init launches SteamVR, which is not something to do
    // to a machine with no headset plugged in.
    if (!vr::VR_IsRuntimeInstalled())
    {
        LOG_WARN("VR: SteamVR runtime is not installed; running on the desktop");
        return false;
    }
    if (!vr::VR_IsHmdPresent())
    {
        LOG_WARN("VR: no headset detected; running on the desktop");
        return false;
    }

    vr::EVRInitError err = vr::VRInitError_None;
    vr::IVRSystem* sys = vr::VR_Init(&err, vr::VRApplication_Scene);
    if (err != vr::VRInitError_None || !sys)
    {
        LOG_WARN("VR: SteamVR init failed ({}); running on the desktop",
                 vr::VR_GetVRInitErrorAsEnglishDescription(err));
        return false;
    }
    if (!vr::VRCompositor())
    {
        LOG_WARN("VR: SteamVR compositor unavailable; running on the desktop");
        vr::VR_Shutdown();
        return false;
    }

    // Standing space is always defined; the app applies its own recenter on top,
    // so the choice of universe only fixes where "zero" is before that.
    vr::VRCompositor()->SetTrackingSpace(vr::TrackingUniverseStanding);

    uint32_t w = 0, h = 0;
    sys->GetRecommendedRenderTargetSize(&w, &h);
    // Bound the per-eye target: SteamVR supersampling can ask for enormous
    // buffers, and every one is traced geodesic by geodesic.
    constexpr uint32_t kMaxEyeDim = 4096;
    m_eyeExtent = {std::clamp(w, 256u, kMaxEyeDim), std::clamp(h, 256u, kMaxEyeDim)};

    vr::ETrackedPropertyError propErr = vr::TrackedProp_Success;
    const float hz = sys->GetFloatTrackedDeviceProperty(
        vr::k_unTrackedDeviceIndex_Hmd, vr::Prop_DisplayFrequency_Float, &propErr);
    m_displayHz = (propErr == vr::TrackedProp_Success && hz > 1.0f) ? hz : 90.0f;

    char name[256] = {};
    sys->GetStringTrackedDeviceProperty(vr::k_unTrackedDeviceIndex_Hmd,
                                        vr::Prop_ModelNumber_String, name, sizeof(name), &propErr);
    m_hmdName = name[0] ? name : "SteamVR headset";

    m_backend = Backend::OpenVR;
    LOG_INFO("VR: SteamVR headset '{}' ({}x{} per eye recommended {}x{}, {} Hz)",
             m_hmdName, m_eyeExtent.width, m_eyeExtent.height, w, h, m_displayHz);
    return true;
#else
    LOG_WARN("VR: this build has no OpenVR support (openvr_api not found at configure time)");
    return false;
#endif
}

void VRSystem::Shutdown()
{
#if BHR_HAVE_OPENVR
    if (m_backend == Backend::OpenVR)
    {
        if (m_overlay != 0 && vr::VROverlay())
            vr::VROverlay()->DestroyOverlay(m_overlay);
        vr::VR_Shutdown();
    }
#endif
    m_overlay = 0;
    m_controllers[0] = m_controllers[1] = {};
    m_backend   = Backend::None;
    m_headValid = false;
}

std::vector<std::string> VRSystem::GetInstanceExtensions() const
{
#if BHR_HAVE_OPENVR
    if (m_backend == Backend::OpenVR)
    {
        const uint32_t size = vr::VRCompositor()->GetVulkanInstanceExtensionsRequired(nullptr, 0);
        if (size == 0) return {};
        std::string buf(size, '\0');
        vr::VRCompositor()->GetVulkanInstanceExtensionsRequired(buf.data(), size);
        buf.resize(std::strlen(buf.c_str()));
        return SplitSpaceSeparated(buf);
    }
#endif
    return {};
}

std::vector<std::string> VRSystem::GetDeviceExtensions(VkPhysicalDevice physicalDevice) const
{
#if BHR_HAVE_OPENVR
    if (m_backend == Backend::OpenVR)
    {
        auto* pd = reinterpret_cast<VkPhysicalDevice_T*>(physicalDevice);
        const uint32_t size = vr::VRCompositor()->GetVulkanDeviceExtensionsRequired(pd, nullptr, 0);
        if (size == 0) return {};
        std::string buf(size, '\0');
        vr::VRCompositor()->GetVulkanDeviceExtensionsRequired(pd, buf.data(), size);
        buf.resize(std::strlen(buf.c_str()));
        return SplitSpaceSeparated(buf);
    }
#else
    (void) physicalDevice;
#endif
    return {};
}

DMat4 VRSystem::GetEyeToHead(int eye) const
{
#if BHR_HAVE_OPENVR
    if (m_backend == Backend::OpenVR)
        return ToMat4(vr::VRSystem()->GetEyeToHeadTransform(eye == 0 ? vr::Eye_Left : vr::Eye_Right));
#endif
    DMat4 m(1.0);
    m[3][0] = (eye == 0 ? -0.5 : 0.5) * kSimIpd;
    return m;
}

void VRSystem::GetEyeTangents(int eye, double& left, double& right, double& bottom, double& top) const
{
#if BHR_HAVE_OPENVR
    if (m_backend == Backend::OpenVR)
    {
        float l = -1.0f, r = 1.0f, t = -1.0f, b = 1.0f;
        vr::VRSystem()->GetProjectionRaw(eye == 0 ? vr::Eye_Left : vr::Eye_Right, &l, &r, &t, &b);
        left  = l;
        right = r;
        // OpenVR's raw "top"/"bottom" follow a Y-down image convention (top is the
        // negative one). Order them rather than trust the names.
        bottom = std::min(t, b);
        top    = std::max(t, b);
        return;
    }
#endif
    // Simulated: an asymmetric frustum like a real headset (wider outward).
    const double outer = 1.20, inner = 1.00;
    left   = (eye == 0) ? -outer : -inner;
    right  = (eye == 0) ?  inner :  outer;
    bottom = -1.22;
    top    =  1.22;
}

std::vector<Vec2> VRSystem::GetHiddenAreaMesh(int eye) const
{
    std::vector<Vec2> tris;
#if BHR_HAVE_OPENVR
    if (m_backend == Backend::OpenVR)
    {
        const vr::HiddenAreaMesh_t mesh = vr::VRSystem()->GetHiddenAreaMesh(eye == 0 ? vr::Eye_Left : vr::Eye_Right,
                                                                            vr::k_eHiddenAreaMesh_Standard);
        if (mesh.pVertexData && mesh.unTriangleCount > 0)
        {
            tris.reserve(static_cast<size_t>(mesh.unTriangleCount) * 3);
            for (uint32_t i = 0; i < mesh.unTriangleCount * 3; ++i)
                tris.emplace_back(mesh.pVertexData[i].v[0], mesh.pVertexData[i].v[1]);
        }
        return tris;
    }
#endif
    if (m_backend == Backend::Simulated && EnvFlag("BHR_VR_SIM_HIDDEN"))
        tris = hmd::MakeSimHiddenAreaMesh(eye);
    return tris;
}

void VRSystem::PollEvents()
{
#if BHR_HAVE_OPENVR
    if (m_backend == Backend::OpenVR)
    {
        vr::VREvent_t ev{};
        while (vr::VRSystem()->PollNextEvent(&ev, sizeof(ev)))
        {
            if (ev.eventType == vr::VREvent_Quit)
            {
                vr::VRSystem()->AcknowledgeQuit_Exiting();
                m_quit = true;
            }
        }
    }
#endif
}

void VRSystem::WaitGetPoses()
{
#if BHR_HAVE_OPENVR
    if (m_backend == Backend::OpenVR)
    {
        vr::TrackedDevicePose_t poses[vr::k_unMaxTrackedDeviceCount];
        vr::VRCompositor()->WaitGetPoses(poses, vr::k_unMaxTrackedDeviceCount, nullptr, 0);
        const auto& hmd = poses[vr::k_unTrackedDeviceIndex_Hmd];
        if (hmd.bPoseIsValid)
        {
            m_head      = ToMat4(hmd.mDeviceToAbsoluteTracking);
            m_headValid = true;
        }
        vr::IVRSystem* sys = vr::VRSystem();
        ReadController(sys, sys->GetTrackedDeviceIndexForControllerRole(vr::TrackedControllerRole_LeftHand), poses, m_controllers[0]);
        ReadController(sys, sys->GetTrackedDeviceIndexForControllerRole(vr::TrackedControllerRole_RightHand), poses, m_controllers[1]);
        return;
    }
#endif
    if (m_backend == Backend::Simulated)
    {
        // Pace like a compositor: return on the next display refresh, never faster.
        const double period = 1.0 / static_cast<double>(m_displayHz);
        double now = NowSeconds();
        if (m_simNextVsync < now)
            m_simNextVsync = now;   // running late: no catch-up burst
        else
            std::this_thread::sleep_for(std::chrono::duration<double>(m_simNextVsync - now));
        m_simNextVsync += period;

        // A slow look-around so the picture is never static (as with a real head).
        const double t   = NowSeconds() - m_simStart;
        const double yaw = 0.20 * std::sin(0.45 * t);
        DMat4 m = glm::rotate(DMat4(1.0), yaw, DVec3(0.0, 1.0, 0.0));
        m[3] = DVec4(0.04 * std::sin(0.60 * t), 1.60 + 0.015 * std::sin(0.90 * t), 0.0, 1.0);
        m_head      = m;
        m_headValid = true;
    }
}

#if BHR_HAVE_OPENVR
// How OpenVR wants a Vulkan image described (eye textures and the overlay panel).
static vr::VRVulkanTextureData_t MakeVkTexture(const VRSystem::VulkanHandles& vk, VkImage image,
                                               uint32_t width, uint32_t height, VkFormat format)
{
    vr::VRVulkanTextureData_t data{};
    data.m_nImage            = reinterpret_cast<uint64_t>(image);
    data.m_pDevice           = reinterpret_cast<VkDevice_T*>(vk.device);
    data.m_pPhysicalDevice   = reinterpret_cast<VkPhysicalDevice_T*>(vk.physicalDevice);
    data.m_pInstance         = reinterpret_cast<VkInstance_T*>(vk.instance);
    data.m_pQueue            = reinterpret_cast<VkQueue_T*>(vk.queue);
    data.m_nQueueFamilyIndex = vk.queueFamily;
    data.m_nWidth            = width;
    data.m_nHeight           = height;
    data.m_nFormat           = static_cast<uint32_t>(format);
    data.m_nSampleCount      = 1;
    return data;
}
#endif

void VRSystem::Submit(int eye, const VulkanHandles& vk, VkImage image,
                      uint32_t width, uint32_t height, VkFormat format,
                      const TextureBounds& bounds)
{
#if BHR_HAVE_OPENVR
    if (m_backend == Backend::OpenVR)
    {
        vr::VRVulkanTextureData_t data = MakeVkTexture(vk, image, width, height, format);

        vr::Texture_t tex{&data, vr::TextureType_Vulkan, vr::ColorSpace_Auto};
        // Vulkan images, like DirectX ones, have v = 0 at the top row: no flip.
        vr::VRTextureBounds_t vb{bounds.uMin, bounds.vMin, bounds.uMax, bounds.vMax};
        const vr::EVRCompositorError err =
            vr::VRCompositor()->Submit(eye == 0 ? vr::Eye_Left : vr::Eye_Right, &tex, &vb);
        // DoNotHaveFocus is routine (dashboard open, another scene app in front).
        if (err != vr::VRCompositorError_None && err != vr::VRCompositorError_DoNotHaveFocus
            && !m_submitErrorLogged)
        {
            LOG_WARN("VR: compositor Submit failed (EVRCompositorError {})", static_cast<int>(err));
            m_submitErrorLogged = true;
        }
        return;
    }
#endif
    (void) eye; (void) vk; (void) image; (void) width; (void) height; (void) format; (void) bounds;
}

// --------------------------------------------------------------------------
// In-headset panel
// --------------------------------------------------------------------------
bool VRSystem::EnsureOverlay()
{
#if BHR_HAVE_OPENVR
    if (m_backend != Backend::OpenVR)
        return false;
    if (m_overlay != 0)
        return true;
    vr::IVROverlay* ov = vr::VROverlay();
    if (!ov)
        return false;
    vr::VROverlayHandle_t handle = vr::k_ulOverlayHandleInvalid;
    const vr::EVROverlayError err = ov->CreateOverlay("blackhole.renderer.gui", "Black Hole Renderer", &handle);
    if (err != vr::VROverlayError_None)
    {
        if (!m_overlayErrorLogged)
            LOG_WARN("VR: could not create the in-headset panel ({})", ov->GetOverlayErrorNameFromEnum(err));
        m_overlayErrorLogged = true;
        return false;
    }
    // The app points at the panel itself (controller ray -> GUI mouse), so SteamVR's
    // own laser input stays off.
    ov->SetOverlayInputMethod(handle, vr::VROverlayInputMethod_None);
    m_overlay = handle;
    LOG_INFO("VR: in-headset panel created");
    return true;
#else
    return false;
#endif
}

void VRSystem::SetOverlayVisible(bool visible)
{
#if BHR_HAVE_OPENVR
    if (m_overlay == 0) return;
    if (visible) vr::VROverlay()->ShowOverlay(m_overlay);
    else         vr::VROverlay()->HideOverlay(m_overlay);
#else
    (void) visible;
#endif
}

void VRSystem::SetOverlayHeadLocked(const DMat4& headFromOverlay, float widthMeters)
{
#if BHR_HAVE_OPENVR
    if (m_overlay == 0) return;
    const vr::HmdMatrix34_t m = ToHmd34(headFromOverlay);
    vr::VROverlay()->SetOverlayWidthInMeters(m_overlay, widthMeters);
    vr::VROverlay()->SetOverlayTransformTrackedDeviceRelative(m_overlay, vr::k_unTrackedDeviceIndex_Hmd, &m);
#else
    (void) headFromOverlay; (void) widthMeters;
#endif
}

void VRSystem::SetOverlayCurvature(float curvature)
{
#if BHR_HAVE_OPENVR
    if (m_overlay == 0) return;
    vr::VROverlay()->SetOverlayCurvature(m_overlay, std::clamp(curvature, 1e-4f, 1.0f));
#else
    (void) curvature;
#endif
}

void VRSystem::SetOverlayInTracking(const DMat4& trackingFromOverlay, float widthMeters)
{
#if BHR_HAVE_OPENVR
    if (m_overlay == 0) return;
    const vr::HmdMatrix34_t m = ToHmd34(trackingFromOverlay);
    vr::VROverlay()->SetOverlayWidthInMeters(m_overlay, widthMeters);
    vr::VROverlay()->SetOverlayTransformAbsolute(m_overlay, vr::TrackingUniverseStanding, &m);
#else
    (void) trackingFromOverlay; (void) widthMeters;
#endif
}

void VRSystem::SubmitOverlay(const VulkanHandles& vk, VkImage image, uint32_t width, uint32_t height, VkFormat format)
{
#if BHR_HAVE_OPENVR
    if (m_overlay == 0) return;
    vr::VRVulkanTextureData_t data = MakeVkTexture(vk, image, width, height, format);
    vr::Texture_t tex{&data, vr::TextureType_Vulkan, vr::ColorSpace_Auto};
    const vr::EVROverlayError err = vr::VROverlay()->SetOverlayTexture(m_overlay, &tex);
    if (err != vr::VROverlayError_None && !m_overlayErrorLogged)
    {
        LOG_WARN("VR: in-headset panel texture rejected ({})", vr::VROverlay()->GetOverlayErrorNameFromEnum(err));
        m_overlayErrorLogged = true;
    }
#else
    (void) vk; (void) image; (void) width; (void) height; (void) format;
#endif
}

} // namespace bhr
