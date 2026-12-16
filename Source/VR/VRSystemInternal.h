#pragma once

// VR/VRSystemInternal.h - helpers shared by the VRSystem*.cpp files (the OpenVR
// conversions and the controller read). Not part of the public interface.

#include "VRSystem.h"

#if BHR_HAVE_OPENVR
#include <openvr.h>

namespace bhr::vrdetail {

DMat4 ToMat4(const vr::HmdMatrix34_t& m);
vr::HmdMatrix34_t ToHmd34(const DMat4& m);
vr::VRVulkanTextureData_t MakeVkTexture(const VRSystem::VulkanHandles& vk, VkImage image,
                                        uint32_t width, uint32_t height, VkFormat format);
void ReadController(vr::IVRSystem* sys, vr::TrackedDeviceIndex_t idx, const vr::TrackedDevicePose_t* poses,
                    VRSystem::Controller& out, VRTipLookup& tip);

// A short pulse on a hand's controller (the legacy input has no amplitude: the duration carries it).
void Pulse(vr::IVRSystem* sys, uint32_t device, float seconds, float amplitude);

} // namespace bhr::vrdetail
#endif
