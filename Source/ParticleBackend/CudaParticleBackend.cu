// ParticleBackend/CudaParticleBackend.cu - CUDA implementation of the particle
// backend. The per-particle body is physics::AdvanceParticleCoordTime (BHR_HD header), so
// the device and CPU paths run byte-for-byte the same Kerr geodesic math - this
// .cu owns device memory, the launches, and the zero-copy render interop.
//
// State is device-resident: m_dStates persists across frames and is stepped in
// place. Per-frame host<->device traffic is only the cheap flag readback and the
// sparse reseed of recycled particles. For rendering, ExtractRenderPoints writes
// {position, type} directly into a Vulkan-shared buffer (cudaImportExternalMemory
// over a dedicated exportable VkBuffer) so the splat pass reads device memory with
// no D2H round-trip. The import recipe is in VulkanCudaInterop.cpp (the former geodesic
// CUDA backend, removed, first used it; getting the dedicated-allocation / size right cost
// a BSOD).
//
// AdvanceParticleCoordTime / the kernels are fully inline (no cross-TU __device__ calls),
// so this needs no relocatable device code. NOT compiled unless BHR_HAVE_CUDA.

#include "ParticleBackend/CudaParticleBackend.h"

#include "Physics/Particle.h"
#include "ParticleBackend/VulkanCudaInterop.h"
#include "ParticleBackend/DeviceMatch.h"
#include "ParticleBackend/SphKernels.cuh"

#include <cuda_runtime.h>
#include <cub/device/device_radix_sort.cuh>
#include <cub/device/device_reduce.cuh>

#include <cmath>
#include <cstdio>

// NOTE: do NOT include Utils/Log.h here - it pulls spdlog/fmt, whose headers
// fail under nvcc's host pass ("Unicode support requires compiling with /utf-8").
// The rare interop diagnostics use fprintf(stderr) instead.

namespace bhr::particle::cuda {

namespace {

bool CudaOk(cudaError_t e, const char* what)
{
    if (e != cudaSuccess)
    {
        std::fprintf(stderr, "CudaParticleBackend: %s failed: %s\n", what, cudaGetErrorString(e));
        return false;
    }
    return true;
}

__global__ void StepKernel(physics::GeoState* s, uint8_t* flags, int count, StepParams p)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= count) return;
    flags[i] = (uint8_t)physics::AdvanceParticleCoordTime<double>(
        s[i], p.M, p.a, p.rHorizon, p.rEscape, p.dt, p.maxSub);
}

// Scatter `src[k]` into `dst[idx[k]]` - recycles captured/escaped particles
// without re-uploading the whole resident set.
__global__ void ReseedKernel(physics::GeoState* dst, const int* idx,
                             const physics::GeoState* src, int n)
{
    int k = blockIdx.x * blockDim.x + threadIdx.x;
    if (k >= n) return;
    dst[idx[k]] = src[k];
}

// Extract renderable points into the shared buffer: particles [0,count) as
// {world xyz, type=0}, then `ringCount` ring-overlay samples (half inner type=1,
// half outer type=2). Lets the renderer splat straight from device memory.
__global__ void ExtractKernel(const physics::GeoState* s, const float* energy, const float* hArr,
                              float4* out, int count, int ringCount, float rInner, float rOuter,
                              float hMax, float uTop)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    int total = count + ringCount;
    if (i >= total) return;

    if (i < count)
    {
        const physics::GeoState& g = s[i];
        // .w >= 0: particle, packing TWO values for the renderer (the render point is
        // one float4 and xyz is the position):
        //   integer part  k in 1..254 = smoothing length h / hMax  (0 = unknown)
        //   fraction      f in [0,1)  = internal energy u / uTop   (0 = unknown)
        // h sizes the gas blob; u colours it. A float holds 254.999 to ~2^-16, plenty.
        float k = 0.0f, f = 0.0f;
        if (hArr && hMax > 0.0f)
            k = floorf(fminf(fmaxf(hArr[i] / hMax, 0.0f), 1.0f) * 253.0f + 0.5f) + 1.0f;
        if (energy && uTop > 0.0f)
            f = fminf(fmaxf(energy[i] / uTop, 0.0f), 0.999f);
        float w = k + f;
        out[i] = make_float4((float)g.x.y, (float)g.x.z, (float)g.x.w, w);
    }
    else
    {
        int   k    = i - count;
        int   half = ringCount > 0 ? ringCount / 2 : 1;
        bool  inner = (k < half);
        float r    = inner ? rInner : rOuter;
        int   idx  = inner ? k : (k - half);
        float ph   = (6.2831853071795864f * (float)idx) / (float)half;
        out[i] = make_float4(r * cosf(ph), r * sinf(ph), 0.0f, inner ? -1.0f : -2.0f);
    }
}

__global__ void ExtractVolumeKernel(const physics::GeoState* states,const float* energy,const float* h,
                                    VolumeParticle* out,int count,float mass,float defaultEnergy,float defaultH)
{
    int i=blockIdx.x*blockDim.x+threadIdx.x;
    if (i>=count) return;
    const auto& state=states[i];
    VolumeParticle v{};
    v.x=(float)state.x[1]; v.y=(float)state.x[2]; v.z=(float)state.x[3];
    v.mass=mass; v.internalEnergy=energy?energy[i]:defaultEnergy;
    v.smoothingLength=h?h[i]:defaultH;
    out[i]=v;
}

} // namespace

bool CudaParticleBackend::Init()
{
    int devices = 0;
    if (cudaGetDeviceCount(&devices) != cudaSuccess || devices == 0)
    {
        m_available = false;
        return false;
    }
    m_available = true;
    return true;
}

void CudaParticleBackend::EnsureCapacity(int count)
{
    if (count <= m_capacity) return;
    if (m_dStates)    cudaFree(m_dStates);
    if (m_dFlags)     cudaFree(m_dFlags);
    if (m_dReseedIdx) cudaFree(m_dReseedIdx);
    if (m_dReseedSt)  cudaFree(m_dReseedSt);
    cudaMalloc(&m_dStates,    (size_t)count * sizeof(physics::GeoState));
    cudaMalloc(&m_dFlags,     (size_t)count * sizeof(uint8_t));
    cudaMalloc(&m_dReseedIdx, (size_t)count * sizeof(int));
    cudaMalloc(&m_dReseedSt,  (size_t)count * sizeof(physics::GeoState));
    m_capacity = count;
}

void CudaParticleBackend::Upload(const physics::GeoState* states, int count)
{
    if (!m_available) return;
    if (count < 0) count = 0;
    EnsureCapacity(count);
    m_count = count;
    m_energyInit = true;   // fresh population -> reseed internal energy in SphStep
    if (count > 0)
        cudaMemcpy(m_dStates, states, (size_t)count * sizeof(physics::GeoState),
                   cudaMemcpyHostToDevice);
}

void CudaParticleBackend::Reseed(const int* indices, const physics::GeoState* states, int n)
{
    if (!m_available || n <= 0) return;

    cudaMemcpy(m_dReseedIdx, indices, (size_t)n * sizeof(int), cudaMemcpyHostToDevice);
    cudaMemcpy(m_dReseedSt, states, (size_t)n * sizeof(physics::GeoState),
               cudaMemcpyHostToDevice);

    const int block = 128;
    const int grid  = (n + block - 1) / block;
    ReseedKernel<<<grid, block>>>(reinterpret_cast<physics::GeoState*>(m_dStates),
                                  reinterpret_cast<int*>(m_dReseedIdx),
                                  reinterpret_cast<physics::GeoState*>(m_dReseedSt), n);

    // Recycled particles are fresh gas: reset their internal energy to u0.
    if (m_sph.enabled && m_dEnergy)
        SphScatterEnergyKernel<<<grid, block>>>(reinterpret_cast<float*>(m_dEnergy),
                                                reinterpret_cast<int*>(m_dReseedIdx), n, m_sph.u0);
}

void CudaParticleBackend::Step(const StepParams& p)
{
    if (!m_available || m_count <= 0) return;

    const int block = 128;
    const int grid  = (m_count + block - 1) / block;

    // Pure geodesics: one drift over the whole step (regression path).
    if (!m_sph.enabled)
    {
        StepKernel<<<grid, block>>>(reinterpret_cast<physics::GeoState*>(m_dStates),
                                    reinterpret_cast<uint8_t*>(m_dFlags), m_count, p);
        m_time += p.dt;
        return;
    }

    // Fluid: kick-drift, sub-stepped so each sub-step respects the stable step
    // measured last Step (Courant on the signal speed + the force criterion). An
    // explicit SPH integrator taken past that limit does not just lose accuracy, it
    // pumps energy in and the disk puffs up or explodes. Capped for cost; if the cap
    // binds the UI dt is simply too large for the current h / temperature.
    int n = 1;
    if (m_cflDt > 0.0f && m_cflDt < 1e29f)
        n = (int)ceil(p.dt / (double)m_cflDt);
    const int cap = m_sph.maxSubsteps > 0 ? m_sph.maxSubsteps : 1;
    n = n < 1 ? 1 : (n > cap ? cap : n);

    StepParams sub = p;
    sub.dt = p.dt / n;
    for (int k = 0; k < n; ++k)
    {
        SphStep(sub);
        StepKernel<<<grid, block>>>(reinterpret_cast<physics::GeoState*>(m_dStates),
                                    reinterpret_cast<uint8_t*>(m_dFlags), m_count, sub);
        m_time += sub.dt;
    }

    // Measure the stable step and the mean density for the NEXT Step (one tiny
    // readback; the reductions run on the device).
    if (m_dReduceTemp && m_count > 1)
    {
        float out = 0.0f;
        size_t bytes = m_reduceTempBytes;
        cub::DeviceReduce::Min(m_dReduceTemp, bytes, reinterpret_cast<float*>(m_dDtCfl),
                               reinterpret_cast<float*>(m_dReduceOut), m_count);
        cudaMemcpy(&out, m_dReduceOut, sizeof(float), cudaMemcpyDeviceToHost);
        if (out > 0.0f) m_cflDt = out;
        bytes = m_reduceTempBytes;
        cub::DeviceReduce::Sum(m_dReduceTemp, bytes, reinterpret_cast<float*>(m_dDensity),
                               reinterpret_cast<float*>(m_dReduceOut), m_count);
        cudaMemcpy(&out, m_dReduceOut, sizeof(float), cudaMemcpyDeviceToHost);
        m_rhoMean = out / (float)m_count;
    }
}

void CudaParticleBackend::EnsureSphCapacity(int count)
{
    if (count <= m_sphCapacity && m_dSphPos) return;

    auto freeIf = [](void*& q) { if (q) { cudaFree(q); q = nullptr; } };
    freeIf(m_dSphPos); freeIf(m_dSphVel); freeIf(m_dDensity); freeIf(m_dAccel);
    freeIf(m_dEnergy); freeIf(m_dDuDt); freeIf(m_dH); freeIf(m_dBalsara); freeIf(m_dDtCfl);
    freeIf(m_dReduceTemp); freeIf(m_dReduceOut);
    freeIf(m_dCellHash); freeIf(m_dCellHashOut); freeIf(m_dIndex); freeIf(m_dIndexOut);
    freeIf(m_dCubTemp);

    const int cap = count + count / 2 + 256;
    cudaMalloc(&m_dSphPos,     (size_t)cap * sizeof(float4));
    cudaMalloc(&m_dSphVel,     (size_t)cap * sizeof(float4));
    cudaMalloc(&m_dDensity,    (size_t)cap * sizeof(float));
    cudaMalloc(&m_dAccel,      (size_t)cap * sizeof(float4));
    cudaMalloc(&m_dEnergy,     (size_t)cap * sizeof(float));
    cudaMalloc(&m_dDuDt,       (size_t)cap * sizeof(float));
    cudaMalloc(&m_dH,          (size_t)cap * sizeof(float));
    cudaMalloc(&m_dBalsara,    (size_t)cap * sizeof(float));
    cudaMalloc(&m_dDtCfl,      (size_t)cap * sizeof(float));
    cudaMalloc(&m_dReduceOut,  sizeof(float));
    {
        size_t rb = 0, rb2 = 0;
        cub::DeviceReduce::Min(nullptr, rb,  reinterpret_cast<float*>(m_dDtCfl), reinterpret_cast<float*>(m_dReduceOut), cap);
        cub::DeviceReduce::Sum(nullptr, rb2, reinterpret_cast<float*>(m_dDtCfl), reinterpret_cast<float*>(m_dReduceOut), cap);
        m_reduceTempBytes = rb > rb2 ? rb : rb2;
        cudaMalloc(&m_dReduceTemp, m_reduceTempBytes);
    }
    m_energyInit = true;   // freshly (re)allocated -> seed u on the next SphStep
    cudaMalloc(&m_dCellHash,   (size_t)cap * sizeof(unsigned));
    cudaMalloc(&m_dCellHashOut,(size_t)cap * sizeof(unsigned));
    cudaMalloc(&m_dIndex,      (size_t)cap * sizeof(unsigned));
    cudaMalloc(&m_dIndexOut,   (size_t)cap * sizeof(unsigned));

    // Cell arrays sized for the max grid (256^3), allocated once.
    if (!m_dCellStart)
    {
        const size_t maxCells = (size_t)256 * 256 * 256;
        cudaMalloc(&m_dCellStart, maxCells * sizeof(unsigned));
        cudaMalloc(&m_dCellEnd,   maxCells * sizeof(unsigned));
    }

    size_t bytes = 0;
    cub::DeviceRadixSort::SortPairs(nullptr, bytes,
        reinterpret_cast<unsigned*>(m_dCellHash), reinterpret_cast<unsigned*>(m_dCellHashOut),
        reinterpret_cast<unsigned*>(m_dIndex),    reinterpret_cast<unsigned*>(m_dIndexOut), cap);
    cudaMalloc(&m_dCubTemp, bytes);
    m_cubTempBytes = bytes;
    m_sphCapacity  = cap;
}

void CudaParticleBackend::SphStep(const StepParams& p)
{
    if (m_count < 2) return;
    EnsureSphCapacity(m_count);

    // Grid: cell size == kernel support (2h) so neighbors live in the 3x3x3 block;
    // capped at 256^3 cells (if h is tiny the cells grow, search just widens).
    const int   kMaxDim    = 256;
    const float h          = fmaxf(1e-3f, m_sph.h);
    const float domainHalf = fmaxf(1.0f, m_sph.domainHalf);
    float cellSize = fmaxf(2.0f * h, 2.0f * domainHalf / kMaxDim);
    int   dim = (int)(2.0f * domainHalf / cellSize);
    dim = dim < 16 ? 16 : (dim > kMaxDim ? kMaxDim : dim);
    cellSize = 2.0f * domainHalf / dim;
    GridInfo grid{cellSize, -domainHalf, dim};
    m_numCells = dim * dim * dim;

    const int block = 128;
    const int gr    = (m_count + block - 1) / block;
    auto* states  = reinterpret_cast<physics::GeoState*>(m_dStates);
    auto* pos     = reinterpret_cast<float4*>(m_dSphPos);
    auto* vel     = reinterpret_cast<float4*>(m_dSphVel);
    auto* dens    = reinterpret_cast<float*>(m_dDensity);
    auto* acc     = reinterpret_cast<float4*>(m_dAccel);
    auto* hash    = reinterpret_cast<unsigned*>(m_dCellHash);
    auto* hashOut = reinterpret_cast<unsigned*>(m_dCellHashOut);
    auto* idx     = reinterpret_cast<unsigned*>(m_dIndex);
    auto* idxOut  = reinterpret_cast<unsigned*>(m_dIndexOut);
    auto* cs      = reinterpret_cast<unsigned*>(m_dCellStart);
    auto* ce      = reinterpret_cast<unsigned*>(m_dCellEnd);
    auto* energy  = reinterpret_cast<float*>(m_dEnergy);
    auto* dudt    = reinterpret_cast<float*>(m_dDuDt);
    auto* hArr    = reinterpret_cast<float*>(m_dH);
    auto* bals    = reinterpret_cast<float*>(m_dBalsara);
    auto* dtCfl   = reinterpret_cast<float*>(m_dDtCfl);
    const float hMin = h / fmaxf(1.0f, m_sph.hMinDiv);

    if (m_energyInit)
    {
        SphInitEnergyKernel<<<gr, block>>>(energy, m_count, m_sph.u0);
        SphFillKernel<<<gr, block>>>(hArr, m_count, h);      // start wide, relax down
        m_cflDt = 1e30f; m_rhoMean = 0.0f;
        m_energyInit = false;
    }

    SphPrepareKernel<<<gr, block>>>(states, pos, vel, m_count, p.M, p.a);
    SphHashKernel<<<gr, block>>>(pos, hash, idx, m_count, grid);

    size_t bytes = m_cubTempBytes;
    cub::DeviceRadixSort::SortPairs(m_dCubTemp, bytes, hash, hashOut, idx, idxOut, m_count);

    cudaMemset(cs, 0, (size_t)m_numCells * sizeof(unsigned));
    cudaMemset(ce, 0, (size_t)m_numCells * sizeof(unsigned));
    SphCellBoundsKernel<<<gr, block>>>(hashOut, cs, ce, m_count);

    SphDensityKernel<<<gr, block>>>(pos, vel, energy, dens, hArr, bals, idxOut, cs, ce, m_count, grid,
                                    h, hMin, m_sph.eta, m_sph.mass, m_sph.gamma, m_sph.adaptiveH ? 1 : 0);
    SphForceKernel<<<gr, block>>>(pos, vel, dens, energy, hArr, bals, acc, dudt, dtCfl, idxOut, cs, ce,
                                  m_count, grid, m_sph.mass, m_sph.gamma, m_sph.alphaVisc, m_sph.betaVisc,
                                  m_sph.balsara ? 1 : 0, m_sph.condAlpha,
                                  m_sph.turbAlpha, fmaxf(0.1f, m_sph.turbLambda), (float)m_time,
                                  (float)p.M, (float)p.a);
    SphEnergyUpdateKernel<<<gr, block>>>(energy, dudt, dens, m_count, (float)p.dt,
                                         m_sph.coolTime, m_sph.uFloor,
                                         m_sph.localCooling ? 1 : 0, m_rhoMean, m_sph.u0);
    SphKickKernel<<<gr, block>>>(states, acc, m_count, p.M, p.a, p.dt);
}

void CudaParticleBackend::DestroySph()
{
    auto freeIf = [](void*& q) { if (q) { cudaFree(q); q = nullptr; } };
    freeIf(m_dSphPos); freeIf(m_dSphVel); freeIf(m_dDensity); freeIf(m_dAccel);
    freeIf(m_dEnergy); freeIf(m_dDuDt); freeIf(m_dH); freeIf(m_dBalsara); freeIf(m_dDtCfl);
    freeIf(m_dReduceTemp); freeIf(m_dReduceOut);
    freeIf(m_dCellHash); freeIf(m_dCellHashOut); freeIf(m_dIndex); freeIf(m_dIndexOut);
    freeIf(m_dCellStart); freeIf(m_dCellEnd); freeIf(m_dCubTemp);
    m_sphCapacity = 0; m_numCells = 0; m_cubTempBytes = 0; m_energyInit = false;
}

void CudaParticleBackend::DownloadFlags(uint8_t* flags)
{
    if (!m_available || m_count <= 0) return;
    cudaMemcpy(flags, m_dFlags, (size_t)m_count * sizeof(uint8_t), cudaMemcpyDeviceToHost);
}

void CudaParticleBackend::DownloadStates(physics::GeoState* states)
{
    if (!m_available || m_count <= 0) return;
    cudaMemcpy(states, m_dStates, (size_t)m_count * sizeof(physics::GeoState),
               cudaMemcpyDeviceToHost);
}

// --- Zero-copy render interop ----------------------------------------------

bool CudaParticleBackend::InitInterop(VkDevice device, VkPhysicalDevice physicalDevice,
                                      const std::array<uint8_t, VK_UUID_SIZE>& vulkanDeviceUUID)
{
    if (!m_available) return false;

    auto matched = bhr::cuda::FindMatchingCudaDevice(vulkanDeviceUUID);
    if (!matched)
    {
        std::fprintf(stderr, "CudaParticleBackend: no CUDA device matches the Vulkan GPU; "
                             "render interop disabled (using host render path)\n");
        return false;
    }
    if (!CudaOk(cudaSetDevice(*matched), "cudaSetDevice")) return false;

    m_vkDevice     = device;
    m_vkPhysical   = physicalDevice;
    m_interopReady = true;
    std::fprintf(stderr, "CudaParticleBackend: render interop ready (CUDA device %d)\n", *matched);
    return true;
}

void CudaParticleBackend::EnsureRenderCapacity(uint32_t frame, uint32_t points)
{
    InteropFrame& f = m_render[frame];
    if (points <= f.capacity) return;

    const uint32_t cap = points + points / 2 + 1024;   // grow with slack
    const VkDeviceSize bytes = (VkDeviceSize)cap * sizeof(float4);

    // Tear down the old frame buffer (CUDA mapping first, then the Vk buffer, then
    // the OS handle we own).
    if (f.extMem) { cudaDestroyExternalMemory(reinterpret_cast<cudaExternalMemory_t>(f.extMem)); f.extMem = nullptr; }
    f.mapped = nullptr;
    if (f.interop)
    {
        auto* ib = reinterpret_cast<bhr::cuda::InteropBuffer*>(f.interop);
        ib->Destroy(m_vkDevice);
        delete ib;
        f.interop = nullptr;
    }
#if defined(_WIN32)
    if (f.memHandle) { CloseHandle(static_cast<HANDLE>(f.memHandle)); f.memHandle = nullptr; }
#else
    f.memHandle = nullptr;   // fd ownership transferred to CUDA on import
#endif
    f.buffer = VK_NULL_HANDLE;

    // Exportable, dedicated, DEVICE_LOCAL storage buffer the splat shader reads.
    auto* ib = new bhr::cuda::InteropBuffer();
    ib->Create(m_vkDevice, m_vkPhysical, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    f.interop   = ib;
    f.buffer    = ib->GetBuffer();
    f.memHandle = ib->GetMemoryHandle(m_vkDevice);

    cudaExternalMemoryHandleDesc memDesc{};
#if defined(_WIN32)
    memDesc.type                = cudaExternalMemoryHandleTypeOpaqueWin32;
    memDesc.handle.win32.handle = f.memHandle;
#else
    memDesc.type      = cudaExternalMemoryHandleTypeOpaqueFd;
    memDesc.handle.fd = static_cast<int>(reinterpret_cast<intptr_t>(f.memHandle));
#endif
    memDesc.size  = ib->GetAllocationSize();    // allocation size, NOT buffer size
    memDesc.flags = cudaExternalMemoryDedicated;
    cudaExternalMemory_t extMem = nullptr;
    if (!CudaOk(cudaImportExternalMemory(&extMem, &memDesc), "cudaImportExternalMemory"))
    { m_interopReady = false; return; }
    f.extMem = extMem;

    cudaExternalMemoryBufferDesc bufDesc{};
    bufDesc.offset = 0;
    bufDesc.size   = bytes;
    bufDesc.flags  = 0;
    void* dptr = nullptr;
    if (!CudaOk(cudaExternalMemoryGetMappedBuffer(&dptr, extMem, &bufDesc),
                "cudaExternalMemoryGetMappedBuffer"))
    { m_interopReady = false; return; }
    f.mapped   = dptr;
    f.capacity = cap;
}

VkBuffer CudaParticleBackend::ExtractRenderPoints(uint32_t frame, float rInner, float rOuter,
                                                  uint32_t ringCount, bool colorByTemp, float tempTop,
                                                  uint32_t& outCount)
{
    outCount = 0;
    if (!m_interopReady || m_count <= 0 || frame >= kInteropFrames) return VK_NULL_HANDLE;

    const uint32_t total = (uint32_t)m_count + ringCount;
    EnsureRenderCapacity(frame, total);
    if (!m_interopReady || !m_render[frame].mapped) return VK_NULL_HANDLE;

    // Pass the energy buffer only when temperature colouring is on and SPH has run.
    const float* energy = (colorByTemp && m_sph.enabled && m_dEnergy)
                              ? reinterpret_cast<const float*>(m_dEnergy) : nullptr;

    const int block = 128;
    const int grid  = (int)((total + block - 1) / block);
    const float* hArr = (m_sph.enabled && m_dH) ? reinterpret_cast<const float*>(m_dH) : nullptr;
    ExtractKernel<<<grid, block>>>(reinterpret_cast<physics::GeoState*>(m_dStates), energy, hArr,
                                   reinterpret_cast<float4*>(m_render[frame].mapped),
                                   m_count, (int)ringCount, rInner, rOuter,
                                   fmaxf(1e-3f, m_sph.h), tempTop);

    // CPU-timeline ordering: the kernel (default stream, after Step/Reseed) must
    // finish before Vulkan reads the buffer. Per-frame buffers + the BeginFrame
    // fence wait stop CUDA from clobbering a buffer Vulkan is still reading.
    cudaDeviceSynchronize();

    outCount = total;
    return m_render[frame].buffer;
}

VkBuffer CudaParticleBackend::ExtractVolumeParticles(uint32_t frame,uint32_t& outCount)
{
    outCount=0;
    if (!m_interopReady || m_count<=0 || frame>=kInteropFrames) return VK_NULL_HANDLE;
    // Shared buffers are sized in float4 units; an unpacked particle is two float4s.
    EnsureRenderCapacity(frame,uint32_t(m_count)*2u);
    if (!m_interopReady || !m_render[frame].mapped) return VK_NULL_HANDLE;
    const bool fields=m_sph.enabled && !m_energyInit && m_sphCapacity>=m_count;
    ExtractVolumeKernel<<<(m_count+127)/128,128>>>(reinterpret_cast<const physics::GeoState*>(m_dStates),
        fields?reinterpret_cast<const float*>(m_dEnergy):nullptr,
        fields?reinterpret_cast<const float*>(m_dH):nullptr,
        reinterpret_cast<VolumeParticle*>(m_render[frame].mapped),m_count,
        fmaxf(m_sph.mass,0.0f),m_sph.u0,m_sph.h);
    if (!CudaOk(cudaGetLastError(),"ExtractVolumeKernel") || !CudaOk(cudaDeviceSynchronize(),"ExtractVolume sync"))
        return VK_NULL_HANDLE;
    outCount=uint32_t(m_count);
    return m_render[frame].buffer;
}

void CudaParticleBackend::DestroyInterop()
{
    for (auto& f : m_render)
    {
        if (f.extMem) { cudaDestroyExternalMemory(reinterpret_cast<cudaExternalMemory_t>(f.extMem)); f.extMem = nullptr; }
        f.mapped = nullptr;
        if (f.interop)
        {
            auto* ib = reinterpret_cast<bhr::cuda::InteropBuffer*>(f.interop);
            ib->Destroy(m_vkDevice);
            delete ib;
            f.interop = nullptr;
        }
#if defined(_WIN32)
        if (f.memHandle) { CloseHandle(static_cast<HANDLE>(f.memHandle)); f.memHandle = nullptr; }
#else
        f.memHandle = nullptr;
#endif
        f.buffer   = VK_NULL_HANDLE;
        f.capacity = 0;
    }
    m_interopReady = false;
}

void CudaParticleBackend::Shutdown()
{
    DestroyInterop();
    DestroySph();
    if (m_dStates)    { cudaFree(m_dStates);    m_dStates    = nullptr; }
    if (m_dFlags)     { cudaFree(m_dFlags);     m_dFlags     = nullptr; }
    if (m_dReseedIdx) { cudaFree(m_dReseedIdx); m_dReseedIdx = nullptr; }
    if (m_dReseedSt)  { cudaFree(m_dReseedSt);  m_dReseedSt  = nullptr; }
    m_capacity = 0;
    m_count    = 0;
}

} // namespace bhr::particle::cuda
