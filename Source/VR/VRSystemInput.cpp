#include "VRSystemInternal.h"

#if BHR_HAVE_OPENVR

#include <algorithm>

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

} // namespace bhr::vrdetail

#endif
