#include "VRSystemInternal.h"

#if BHR_HAVE_OPENVR

#include <algorithm>
#include <array>

namespace bhr::vrdetail {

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

// How OpenVR wants a Vulkan image described (eye textures and the overlay panel).
vr::VRVulkanTextureData_t MakeVkTexture(const VRSystem::VulkanHandles& vk, VkImage image,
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

// Legacy (pre-action-manifest) controller state: works with every SteamVR
// controller through its default legacy binding. Which axis is the stick and
// which the trigger differs per controller, so the axis types are asked for.
void ReadController(vr::IVRSystem* sys, vr::TrackedDeviceIndex_t idx, const vr::TrackedDevicePose_t* poses,
                    VRSystem::Controller& out, VRTipLookup& tip)
{
    out = {};
    if (idx == vr::k_unTrackedDeviceIndexInvalid || idx >= vr::k_unMaxTrackedDeviceCount)
    {
        tip = {};
        return;
    }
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
        if (type == vr::k_eControllerAxis_Joystick || type == vr::k_eControllerAxis_TrackPad)
            out.thumbTouch = out.thumbTouch || touched(button);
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

    // The pointing pose: the render model's "tip" component, which sits where a person aims
    // (the grip pose points well above that). Looked up once the model is loaded; until then
    // the device pose stands in.
    if (tip.device != idx)
        tip = {};
    tip.device = idx;
    if (!tip.known && out.poseValid)
    {
        if (tip.cooldown > 0)
            --tip.cooldown;
        else if (vr::IVRRenderModels* models = vr::VRRenderModels())
        {
            std::array<char, 256> name{};
            vr::ETrackedPropertyError perr = vr::TrackedProp_Success;
            sys->GetStringTrackedDeviceProperty(idx, vr::Prop_RenderModelName_String, name.data(), static_cast<uint32_t>(name.size()), &perr);
            vr::RenderModel_ControllerMode_State_t mode{};
            vr::RenderModel_ComponentState_t comp{};
            if (perr == vr::TrackedProp_Success && name[0]
                && models->GetComponentState(name.data(), vr::k_pch_Controller_Component_Tip, &st, &mode, &comp))
            {
                tip.tipFromDevice = ToMat4(comp.mTrackingToComponentLocal);
                tip.known = true;
            }
            else
                tip.cooldown = 120;
        }
    }
    out.aim = tip.known ? out.pose * tip.tipFromDevice : out.pose;
    out.aimValid = out.poseValid;
}

void Pulse(vr::IVRSystem* sys, uint32_t device, float seconds, float amplitude)
{
    if (!sys || device >= vr::k_unMaxTrackedDeviceCount || amplitude <= 0.0f || seconds <= 0.0f)
        return;
    // One pulse is at most 3999 microseconds; a longer tick is a single full pulse.
    const float level = std::clamp(amplitude, 0.0f, 1.0f);
    sys->TriggerHapticPulse(device, 0, static_cast<unsigned short>(std::max(500.0f, 3999.0f * level)));
}

} // namespace bhr::vrdetail

#endif
