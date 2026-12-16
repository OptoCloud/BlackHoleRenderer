#include "VRSystemInternal.h"

#include "Utils/Log.h"

#if BHR_HAVE_OPENVR
#include <openvr.h>
#endif

#include <algorithm>

namespace bhr {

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
    const vr::HmdMatrix34_t m = vrdetail::ToHmd34(headFromOverlay);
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
    const vr::HmdMatrix34_t m = vrdetail::ToHmd34(trackingFromOverlay);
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
    vr::VRVulkanTextureData_t data = vrdetail::MakeVkTexture(vk, image, width, height, format);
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
