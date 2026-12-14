#include "ParticleBackend/DeviceMatch.h"
#include "Utils/Log.h"

#include <cuda_runtime.h>

#include <cstring>

namespace bhr::cuda {

std::optional<int> FindMatchingCudaDevice(const std::array<uint8_t, 16>& vulkanDeviceUUID)
{
    int count = 0;
    cudaError_t err = cudaGetDeviceCount(&count);
    if (err != cudaSuccess || count == 0)
    {
        LOG_WARN("CudaBackend: no CUDA devices visible to the driver ({})",
                 cudaGetErrorString(err));
        return std::nullopt;
    }

    for (int i = 0; i < count; ++i)
    {
        cudaDeviceProp prop{};
        if (cudaGetDeviceProperties(&prop, i) != cudaSuccess)
            continue;
        if (std::memcmp(prop.uuid.bytes, vulkanDeviceUUID.data(), vulkanDeviceUUID.size()) == 0)
        {
            LOG_INFO("CudaBackend: matched Vulkan physical device to CUDA device {} ({})",
                      i, prop.name);
            return i;
        }
    }

    LOG_WARN("CudaBackend: no CUDA device UUID matched the Vulkan physical device — "
              "the active Vulkan ICD likely selected a non-NVIDIA GPU. The CUDA "
              "backend cannot run.");
    return std::nullopt;
}

} // namespace bhr::cuda
