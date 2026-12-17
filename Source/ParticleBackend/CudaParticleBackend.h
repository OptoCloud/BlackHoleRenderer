#pragma once

// ParticleBackend/CudaParticleBackend.h - the NVIDIA particle backend. One device
// thread per particle runs the SAME physics::AdvanceParticleCoordTime the CPU backend
// runs. Only compiled when BHR_HAVE_CUDA (a CUDA compiler was found at configure
// time); the app falls back to CpuParticleBackend otherwise.
//
// State is DEVICE-RESIDENT: the particle states live in m_dStates across frames
// and are stepped in place, so there is no per-frame host->device upload of the
// whole set. The host only pulls flags (cheap) every step to drive respawn;
// recycled particles are pushed back sparsely via a scatter kernel (Reseed).
//
// ZERO-COPY RENDER (interop): when InitInterop succeeds, ExtractRenderPoints runs
// a kernel that writes each particle's {position, type} straight into a
// Vulkan-shared buffer (cudaImportExternalMemory over a dedicated exportable
// VkBuffer). The GPU renderer's splat pass then reads that buffer directly - no
// DownloadStates D2H, no host rebuild, no re-upload. Ring overlay points are
// generated on the device into the same buffer. One interop buffer per frame in
// flight so the host fence wait (BeginFrame) keeps CUDA from clobbering a buffer
// Vulkan is still reading. DownloadStates remains only for the CPU renderer path.

#include "ParticleBackend/IParticleBackend.h"
#include "ParticleBackend/VolumeParticle.h"

#include <array>
#include <cstdint>

#include <vulkan/vulkan.h>

namespace bhr::particle::cuda {

// Matches FrameResources::FRAMES_IN_FLIGHT; kept local to avoid pulling the
// Renderer header into the backend lib.
constexpr uint32_t kInteropFrames = 3;

class CudaParticleBackend final : public IParticleBackend
{
public:
    bool Init() override;
    void Shutdown() override;

    void Upload(const physics::GeoState* states, int count) override;
    void Reseed(const int* indices, const physics::GeoState* states, int n) override;
    void Step(const StepParams& p) override;
    void SetSphParams(const SphParams& p) override { m_sph = p; }
    void DownloadFlags(uint8_t* flags) override;
    void DownloadStates(physics::GeoState* states) override;

    const char* Name() const override { return "CUDA"; }
    bool        IsAvailable() const override { return m_available; }

    // --- Zero-copy render interop (optional) --------------------------------
    // Set up Vulkan<->CUDA shared buffers on the same GPU Vulkan picked. Returns
    // false if no matching CUDA device (interop unavailable; caller falls back to
    // the host render path). Safe to call once after Init().
    bool InitInterop(VkDevice device, VkPhysicalDevice physicalDevice,
                     const std::array<uint8_t, VK_UUID_SIZE>& vulkanDeviceUUID);
    bool InteropReady() const { return m_interopReady; }

    // Write the renderable points (particles + `ringCount` device-generated ring
    // overlay samples) into this frame's shared buffer and return it. `outCount`
    // is the total point count to dispatch. Blocks until the kernel completes
    // (CPU-timeline ordering, same as the geodesic CudaBackend).
    VkBuffer ExtractRenderPoints(uint32_t frameIndex, float rInner, float rOuter,
                                 uint32_t ringCount, bool colorByTemp, float tempTop, uint32_t& outCount);
    // Unpacked position/mass/energy/h for the volumetric preview, not display tags.
    VkBuffer ExtractVolumeParticles(uint32_t frameIndex, uint32_t& outCount);

private:
    void EnsureCapacity(int count);

    bool   m_available = false;
    int    m_capacity  = 0;        // device buffer capacity (particles)
    int    m_count     = 0;        // resident particle count
    void*  m_dStates   = nullptr;  // physics::GeoState[capacity] on device
    void*  m_dFlags    = nullptr;  // uint8_t[capacity] on device
    void*  m_dReseedIdx = nullptr; // int[capacity] scatter indices (staging)
    void*  m_dReseedSt  = nullptr; // physics::GeoState[capacity] scatter states

    // --- SPH fluid ------------------------------------------------
    void SphStep(const StepParams& p);
    void EnsureSphCapacity(int count);
    void ReleaseSphParticleBuffers();
    void DestroySph();

    SphParams m_sph;
    int    m_sphCapacity = 0;
    int    m_numCells    = 0;
    bool   m_energyInit  = false;  // (re)seed internal energy on next SphStep
    void*  m_dSphPos  = nullptr;   // float4[cap]  KS-Cartesian position (+pad)
    void*  m_dSphVel  = nullptr;   // float4[cap]  coordinate 3-velocity (+pad)
    void*  m_dDensity = nullptr;   // float[cap]   SPH density rho
    void*  m_dAccel   = nullptr;   // float4[cap]  SPH 3-acceleration (+pad)
    void*  m_dEnergy  = nullptr;   // float[cap]   specific internal energy u
    void*  m_dH       = nullptr;   // float[cap]   per-particle smoothing length
    void*  m_dBalsara = nullptr;   // float[cap]   Balsara factor f_i in [0,1]
    void*  m_dDtCfl   = nullptr;   // float[cap]   per-particle stable time step
    void*  m_dReduceTemp = nullptr; // CUB reduce scratch
    void*  m_dReduceOut  = nullptr; // float[1] reduce result
    size_t m_reduceTempBytes = 0;
    float  m_cflDt    = 1e30f;     // min stable step measured on the previous Step
    float  m_rhoMean  = 0.0f;      // mean density (for the local cooling law)
    double m_time     = 0.0;       // accumulated coordinate time (stirring phase)
    void*  m_dDuDt    = nullptr;   // float[cap]   du/dt (heating - cooling)
    void*  m_dCellHash = nullptr;  // uint[cap]    grid cell id per particle
    void*  m_dCellHashOut = nullptr;
    void*  m_dIndex    = nullptr;  // uint[cap]    0..N-1
    void*  m_dIndexOut = nullptr;  // uint[cap]    particle ids sorted by cell
    void*  m_dCellStart = nullptr; // uint[numCells]
    void*  m_dCellEnd   = nullptr; // uint[numCells]
    void*  m_dCubTemp   = nullptr; // CUB radix-sort scratch
    size_t m_cubTempBytes = 0;

    // Interop state (per frame in flight).
    void EnsureRenderCapacity(uint32_t frame, uint32_t points);
    void DestroyInterop();

    bool             m_interopReady = false;
    VkDevice         m_vkDevice = VK_NULL_HANDLE;
    VkPhysicalDevice m_vkPhysical = VK_NULL_HANDLE;

    struct InteropFrame
    {
        void*    interop  = nullptr;   // bhr::cuda::InteropBuffer* (opaque here)
        void*    extMem   = nullptr;   // cudaExternalMemory_t
        void*    mapped   = nullptr;   // float4* device pointer aliasing the VkBuffer
        void*    memHandle = nullptr;  // OS handle we own (Win32) / fd (POSIX)
        VkBuffer buffer   = VK_NULL_HANDLE;
        uint32_t capacity = 0;         // points
    };
    void ReleaseRenderFrame(InteropFrame& frame);
    std::array<InteropFrame, kInteropFrames> m_render{};
};

} // namespace bhr::particle::cuda
