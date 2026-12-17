# ParticleBackend - advances massive particles on Kerr geodesics via the shared
# BHR_HD core (physics::AdvanceParticleCoordTime), on a CPU thread pool with a CUDA
# fallback path, mirroring the post-process backend. The CPU backend is
# always built (non-NVIDIA machines must still run); the CUDA backend is added
# only when a CUDA compiler was found at configure time.
#
# Vulkan-free: it advances a plain host array of GeoStates (no swapchain/interop).
# AdvanceParticleCoordTime is fully inline header code, so no Physics lib link is needed -
# only its include path (like PostProcessBackend and Utils/Half.h).

add_library(ParticleBackend STATIC
    CpuParticleBackend.cpp
)
target_include_directories(ParticleBackend PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(ParticleBackend PUBLIC Utils Threads::Threads)

if(BHR_HAVE_CUDA)
    # CudaParticleBackend adds the zero-copy render interop (InteropBuffer +
    # Vulkan/CUDA device-UUID match, both in this folder).
    target_sources(ParticleBackend PRIVATE
        CudaParticleBackend.cu
        VulkanCudaInterop.cpp
        DeviceMatch.cpp)
    # AdvanceParticleCoordTime is inline BHR_HD (no cross-TU __device__ calls) -> no -rdc /
    # device-link step. Do NOT define GLM_FORCE_CUDA (it makes GLM skip <cuda.h>
    # and trip its version gate); __CUDACC__ alone selects GLM's CUDA path.
    set_target_properties(ParticleBackend PROPERTIES
        CUDA_SEPARABLE_COMPILATION OFF
        POSITION_INDEPENDENT_CODE ON)
    # PUBLIC: ParticleLab #ifdefs the CUDA backend class in on the same macro.
    target_compile_definitions(ParticleBackend PUBLIC BHR_HAVE_CUDA=1)
    # CUB (the SPH neighbor sort) pulls CCCL, which hard-errors under MSVC's
    # traditional preprocessor - give the CUDA host pass the conforming one.
    target_compile_options(ParticleBackend PRIVATE
        $<$<COMPILE_LANGUAGE:CUDA>:-Xcompiler=/Zc:preprocessor>)
    # Vulkan::Headers for the interop buffer types; the loader resolves at exe link
    # (ParticleLab -> Renderer). CUDA::cudart for the runtime + external-memory API.
    target_link_libraries(ParticleBackend PUBLIC CUDA::cudart Vulkan::Headers)
endif()
