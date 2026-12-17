#pragma once

// CudaBackend/DeviceMatch.h - find the CUDA device that is the same physical
// GPU Vulkan picked. Device index 0 is not guaranteed
// to mean the same thing in both APIs (multi-GPU/laptop systems especially),
// so the two sides are matched by the 16-byte device UUID both APIs expose.

#include <array>
#include <cstdint>
#include <optional>

namespace bhr::cuda {

// Returns the CUDA device ordinal whose driver-reported UUID matches
// vulkanDeviceUUID (Device::GetDeviceUUID()), or std::nullopt if none of the
// CUDA-visible devices match - e.g. the active Vulkan ICD selected a
// non-NVIDIA GPU, in which case the CUDA backend cannot run at all.
std::optional<int> FindMatchingCudaDevice(const std::array<uint8_t, 16>& vulkanDeviceUUID);

} // namespace bhr::cuda
