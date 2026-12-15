// ParticleBackend/CudaParticleBackend.cu — CUDA implementation of the particle
// backend. The per-particle body is physics::AdvanceParticleCoordTime (BHR_HD header), so
// the device and CPU paths run byte-for-byte the same Kerr geodesic math — this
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

#include <cuda_runtime.h>
#include <cub/device/device_radix_sort.cuh>
#include <cub/device/device_reduce.cuh>

#include <cmath>
#include <cstdio>

// NOTE: do NOT include Utils/Log.h here — it pulls spdlog/fmt, whose headers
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

// Scatter `src[k]` into `dst[idx[k]]` — recycles captured/escaped particles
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

// ---- SPH --------------------------------------------------------

__device__ __forceinline__ float3 vsub(float3 a, float3 b) { return make_float3(a.x - b.x, a.y - b.y, a.z - b.z); }
__device__ __forceinline__ float  vdot(float3 a, float3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
__device__ __forceinline__ float  vlen(float3 a)           { return sqrtf(vdot(a, a)); }

// Uniform cubic grid for neighbor search. cellSize == kernel support (2h), so a
// 3x3x3 cell block contains every neighbor within 2h.
struct GridInfo { float cellSize; float origin; int dim; };

__device__ __forceinline__ int3 CellCoord(float3 p, GridInfo g)
{
    int ix = (int)floorf((p.x - g.origin) / g.cellSize);
    int iy = (int)floorf((p.y - g.origin) / g.cellSize);
    int iz = (int)floorf((p.z - g.origin) / g.cellSize);
    ix = max(0, min(g.dim - 1, ix));
    iy = max(0, min(g.dim - 1, iy));
    iz = max(0, min(g.dim - 1, iz));
    return make_int3(ix, iy, iz);
}
__device__ __forceinline__ unsigned CellId(int x, int y, int z, int dim)
{
    return (unsigned)((z * dim + y) * dim + x);
}

// 3D cubic-spline kernel and its radial derivative dW/dr (support 2h).
__device__ __forceinline__ float SphW(float r, float h)
{
    float q = r / h;
    float sigma = 1.0f / (3.14159265358979f * h * h * h);
    if (q < 1.0f)      return sigma * (1.0f - 1.5f * q * q + 0.75f * q * q * q);
    else if (q < 2.0f) { float t = 2.0f - q; return sigma * 0.25f * t * t * t; }
    return 0.0f;
}
__device__ __forceinline__ float SphdWdr(float r, float h)
{
    if (r < 1e-8f) return 0.0f;
    float q = r / h;
    float sigma = 1.0f / (3.14159265358979f * h * h * h);
    float dfdq;
    if (q < 1.0f)      dfdq = -3.0f * q + 2.25f * q * q;
    else if (q < 2.0f) { float t = 2.0f - q; dfdq = -0.75f * t * t; }
    else return 0.0f;
    return sigma * dfdq / h;
}

// Extract KS-Cartesian position + coordinate 3-velocity (u^i/u^0) per particle.
// pos.w carries u^0 = dt/dtau: the SPH sums below are all per COORDINATE time (they
// are built from coordinate velocities, and coordinate time is the one clock every
// particle shares), so the kick needs u^0 to convert back to a proper-time 4-force.
__global__ void SphPrepareKernel(const physics::GeoState* s, float4* pos, float4* vel,
                                 int count, double M, double a)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= count) return;
    const physics::GeoState& g = s[i];
    bhr::TVec3<double> x(g.x.y, g.x.z, g.x.w);
    bhr::TMat4<double> ginv = physics::InverseMetric<double>(x, M, a);

    const bhr::TVec4<double> u = physics::Raise<double>(ginv, g.p);
    double inv0 = (fabs(u[0]) > 1e-12) ? 1.0 / u[0] : 0.0;
    pos[i] = make_float4((float)x.x, (float)x.y, (float)x.z, (float)u[0]);
    vel[i] = make_float4((float)(u[1] * inv0), (float)(u[2] * inv0), (float)(u[3] * inv0), 0.0f);
}

__global__ void SphHashKernel(const float4* pos, unsigned* hash, unsigned* index,
                              int count, GridInfo grid)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= count) return;
    int3 c = CellCoord(make_float3(pos[i].x, pos[i].y, pos[i].z), grid);
    hash[i]  = CellId(c.x, c.y, c.z, grid.dim);
    index[i] = (unsigned)i;
}

__global__ void SphCellBoundsKernel(const unsigned* sortedHash, unsigned* cellStart,
                                    unsigned* cellEnd, int count)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= count) return;
    unsigned h = sortedHash[i];
    if (i == 0 || sortedHash[i - 1] != h)     cellStart[h] = i;
    if (i == count - 1 || sortedHash[i + 1] != h) cellEnd[h] = i + 1;
}

__global__ void SphFillKernel(float* dst, int count, float v)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < count) dst[i] = v;
}

// Density (gather, with the particle's OWN smoothing length), the velocity
// divergence / curl that feed the Balsara switch, and the next step's smoothing
// length.
//   h_i -> eta (m / rho_i)^(1/3): the kernel tracks the local particle spacing, so
//   the dense inner disk is RESOLVED (thin, structured) instead of being smeared
//   over a fixed 3 M ball, and the sparse outer disk still finds neighbours. The
//   fixed h this replaces was wider than the disk is thick: no vertical structure,
//   so no buoyancy and no convection, ever. h lags one step (cheap, standard).
//   hMax also bounds the neighbour grid (cell = 2 hMax).
__global__ void SphDensityKernel(const float4* pos, const float4* vel, const float* energy,
                                 float* density, float* hArr, float* balsara,
                                 const unsigned* sortedIdx, const unsigned* cellStart,
                                 const unsigned* cellEnd, int count, GridInfo grid,
                                 float hMax, float hMin, float eta, float mass, float gamma,
                                 int adaptive)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= count) return;
    float3 pi = make_float3(pos[i].x, pos[i].y, pos[i].z);
    float3 vi = make_float3(vel[i].x, vel[i].y, vel[i].z);
    const float hi = adaptive ? fminf(fmaxf(hArr[i], hMin), hMax) : hMax;
    int3 c = CellCoord(pi, grid);
    float rho = 0.0f, div = 0.0f;
    float3 curl = make_float3(0.0f, 0.0f, 0.0f);
    for (int dz = -1; dz <= 1; ++dz)
    for (int dy = -1; dy <= 1; ++dy)
    for (int dx = -1; dx <= 1; ++dx)
    {
        int nx = c.x + dx, ny = c.y + dy, nz = c.z + dz;
        if (nx < 0 || ny < 0 || nz < 0 || nx >= grid.dim || ny >= grid.dim || nz >= grid.dim) continue;
        unsigned cid = CellId(nx, ny, nz, grid.dim);
        for (unsigned k = cellStart[cid]; k < cellEnd[cid]; ++k)
        {
            unsigned j = sortedIdx[k];
            float3 rij = vsub(pi, make_float3(pos[j].x, pos[j].y, pos[j].z));
            float r = vlen(rij);
            if (r >= 2.0f * hi) continue;
            rho += mass * SphW(r, hi);
            if ((int)j == i || r < 1e-6f) continue;
            float  dWdr = SphdWdr(r, hi);
            float3 gW   = make_float3(dWdr * rij.x / r, dWdr * rij.y / r, dWdr * rij.z / r);
            float3 vij  = vsub(vi, make_float3(vel[j].x, vel[j].y, vel[j].z));
            div    -= mass * vdot(vij, gW);
            curl.x += mass * (vij.y * gW.z - vij.z * gW.y);
            curl.y += mass * (vij.z * gW.x - vij.x * gW.z);
            curl.z += mass * (vij.x * gW.y - vij.y * gW.x);
        }
    }
    rho = fmaxf(rho, 1e-12f);
    density[i] = rho;   // includes the self term (r=0)

    // Balsara (1995): f = |div v| / (|div v| + |curl v| + eps c/h). ~1 in a shock or
    // a compression, ~0 in pure shear. A Keplerian disk IS pure shear, so without
    // this the artificial viscosity acts everywhere, all the time: it irons out every
    // small eddy and drives a spurious accretion flow.
    float adiv  = fabsf(div) / rho;
    float acurl = vlen(curl) / rho;
    float ci    = sqrtf(fmaxf(gamma * (gamma - 1.0f) * fmaxf(energy[i], 0.0f), 0.0f));
    balsara[i]  = adiv / (adiv + acurl + 1e-4f * ci / hi + 1e-12f);

    if (adaptive)
    {
        float hNew = eta * cbrtf(mass / rho);
        hNew = fminf(fmaxf(hNew, hMin), hMax);
        hArr[i] = 0.5f * (hi + hNew);            // relaxed: avoids h/rho flip-flopping
    }
    else
        hArr[i] = hMax;
}

// Random solenoidal stirring: the stand-in for the magnetorotational instability.
// A purely hydrodynamic Keplerian disk is linearly STABLE (Rayleigh), so without
// magnetic fields nothing ever makes it turbulent and it stays laminar forever - the
// "too neat" look. Real disks are stirred by the MRI to turbulent speeds of about
// sqrt(alpha) c_s. This injects exactly that: a divergence-free (so it stirs, it
// does not compress or heat directly) sum of transverse plane waves, of amplitude
// sqrt(alpha_t) c_s Omega, evaluated in a frame that CO-ROTATES with the local orbit
// so eddies ride along with the gas and get sheared like real ones. The winding is
// reset every orbit through two cross-faded layers, otherwise differential rotation
// would wind the pattern into infinitely fine radial stripes.
__device__ __forceinline__ float3 TurbAccel(float3 p, float ci, float t, float M, float a,
                                            float alphaT, float lambda0)
{
    float rc = sqrtf(p.x * p.x + p.y * p.y) + 1e-3f;
    float Om = sqrtf(M) / (rc * sqrtf(rc) + a * sqrtf(M));
    float amp = sqrtf(alphaT) * ci * Om;
    if (!(amp > 0.0f)) return make_float3(0.0f, 0.0f, 0.0f);

    const float TWO_PI_F = 6.2831853f;
    float theta = Om * t;
    float3 sum = make_float3(0.0f, 0.0f, 0.0f);
    for (int layer = 0; layer < 2; ++layer)
    {
        float th = fmodf(theta + (layer ? 0.5f * TWO_PI_F : 0.0f), TWO_PI_F);
        float w  = 1.0f - fabsf(2.0f * th / TWO_PI_F - 1.0f);        // triangle window
        float cs = cosf(-th), sn = sinf(-th);
        float3 q = make_float3(p.x * cs - p.y * sn, p.x * sn + p.y * cs, p.z);
        float3 f = make_float3(0.0f, 0.0f, 0.0f);
        for (int m = 0; m < 6; ++m)
        {
            // Fixed pseudo-random wave directions + transverse polarizations.
            float fm = (float)(m + 1 + 7 * layer);
            float3 kd = make_float3(sinf(fm * 12.9898f), sinf(fm * 78.233f), 0.6f * sinf(fm * 37.719f));
            float kl = vlen(kd) + 1e-6f;
            kd = make_float3(kd.x / kl, kd.y / kl, kd.z / kl);
            float3 o = make_float3(sinf(fm * 3.17f), cosf(fm * 5.31f), sinf(fm * 9.73f));
            float3 e = make_float3(kd.y * o.z - kd.z * o.y, kd.z * o.x - kd.x * o.z, kd.x * o.y - kd.y * o.x);
            float el = vlen(e) + 1e-6f;                                // e perpendicular to k: solenoidal
            float kmag = TWO_PI_F / (lambda0 * (1.0f + 0.6f * (float)m));
            float ph = kmag * vdot(kd, q) + fm * 2.399f + 0.7f * theta * (0.5f + 0.13f * fm);
            float cph = cosf(ph) / el;
            f.x += e.x * cph; f.y += e.y * cph; f.z += e.z * cph;
        }
        // rotate back into the inertial frame
        float cb = cosf(th), sb = sinf(th);
        sum.x += w * (f.x * cb - f.y * sb);
        sum.y += w * (f.x * sb + f.y * cb);
        sum.z += w * f.z;
    }
    float norm = amp / 1.7320508f;                                     // ~sqrt(6 modes / 2)
    return make_float3(sum.x * norm, sum.y * norm, sum.z * norm);
}

// Ideal-gas EOS: P = (gamma-1) rho u. Momentum 3-accel + thermal-energy rate:
//   PdV work + viscous heating (irreversible) + heat CONDUCTION between neighbours.
// Also writes the particle's stable time step (CFL + acceleration criterion).
__global__ void SphForceKernel(const float4* pos, const float4* vel, const float* density,
                               const float* energy, const float* hArr, const float* balsara,
                               float4* accel, float* dudt, float* dtCfl,
                               const unsigned* sortedIdx, const unsigned* cellStart,
                               const unsigned* cellEnd, int count, GridInfo grid,
                               float mass, float gamma, float alpha, float beta,
                               int useBalsara, float condAlpha,
                               float turbAlpha, float turbLambda, float time, float M, float a)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= count) return;
    float3 pi = make_float3(pos[i].x, pos[i].y, pos[i].z);
    float3 vi = make_float3(vel[i].x, vel[i].y, vel[i].z);
    float rhoi = fmaxf(density[i], 1e-12f);
    float ui = fmaxf(energy[i], 0.0f);
    float Pi = (gamma - 1.0f) * rhoi * ui;
    float ci = sqrtf(fmaxf(gamma * (gamma - 1.0f) * ui, 0.0f));
    float hi = hArr[i];
    float fi = useBalsara ? balsara[i] : 1.0f;

    int3 c = CellCoord(pi, grid);
    float3 acc = make_float3(0.0f, 0.0f, 0.0f);
    float du = 0.0f;
    float vsigMax = ci;
    for (int dz = -1; dz <= 1; ++dz)
    for (int dy = -1; dy <= 1; ++dy)
    for (int dx = -1; dx <= 1; ++dx)
    {
        int nx = c.x + dx, ny = c.y + dy, nz = c.z + dz;
        if (nx < 0 || ny < 0 || nz < 0 || nx >= grid.dim || ny >= grid.dim || nz >= grid.dim) continue;
        unsigned cid = CellId(nx, ny, nz, grid.dim);
        for (unsigned k = cellStart[cid]; k < cellEnd[cid]; ++k)
        {
            unsigned j = sortedIdx[k];
            if ((int)j == i) continue;
            float3 pj = make_float3(pos[j].x, pos[j].y, pos[j].z);
            float3 rij = vsub(pi, pj);
            float r = vlen(rij);
            float hj = hArr[j];
            if (r >= 2.0f * fmaxf(hi, hj) || r < 1e-6f) continue;

            float rhoj = fmaxf(density[j], 1e-12f);
            float uj = fmaxf(energy[j], 0.0f);
            float Pj = (gamma - 1.0f) * rhoj * uj;
            float cj = sqrtf(fmaxf(gamma * (gamma - 1.0f) * uj, 0.0f));

            // Symmetrized kernel gradient (each particle has its own h): keeps the
            // pair force equal and opposite, i.e. momentum conserving.
            float dWdr = 0.5f * (SphdWdr(r, hi) + SphdWdr(r, hj));
            float3 gradW = make_float3(dWdr * rij.x / r, dWdr * rij.y / r, dWdr * rij.z / r);
            float hbar = 0.5f * (hi + hj);
            float rhobar = 0.5f * (rhoi + rhoj);
            float cbar = 0.5f * (ci + cj);

            // Monaghan artificial viscosity (approaching pairs only), Balsara-limited.
            float visc = 0.0f, amu = 0.0f;
            float3 vij = vsub(vi, make_float3(vel[j].x, vel[j].y, vel[j].z));
            float vr = vdot(vij, rij);
            if (vr < 0.0f)
            {
                float mu = hbar * vr / (r * r + 0.01f * hbar * hbar);
                float fb = useBalsara ? 0.5f * (fi + balsara[j]) : 1.0f;
                visc = fb * (-alpha * cbar * mu + beta * mu * mu) / rhobar;
                amu  = fabsf(mu);
            }
            vsigMax = fmaxf(vsigMax, cbar * (1.0f + 1.2f * alpha) + 1.2f * beta * amu);

            float coeff = Pi / (rhoi * rhoi) + Pj / (rhoj * rhoj) + visc;
            acc.x -= mass * coeff * gradW.x;
            acc.y -= mass * coeff * gradW.y;
            acc.z -= mass * coeff * gradW.z;

            // du_i/dt = sum_j m_j (P_i/rho_i^2 + Pi_ij/2) (v_ij . grad W):
            // adiabatic compression heating + viscous (irreversible) heating.
            float vdotgrad = vdot(vij, gradW);
            du += mass * (Pi / (rhoi * rhoi) + 0.5f * visc) * vdotgrad;

            // Heat conduction (Price 2008 artificial conductivity): neighbours
            // exchange internal energy at the signal speed sqrt(|dP|/rho), hot -> cold.
            // dWdr < 0, so u_i > u_j cools i. Pairwise antisymmetric => conserves heat.
            // Without it a hot particle next to a cold one never warms it, which is
            // both unphysical and what makes temperature maps look like confetti.
            if (condAlpha > 0.0f)
            {
                float vsigU = sqrtf(fabsf(Pi - Pj) / rhobar);
                du += mass * condAlpha * vsigU * (ui - uj) * dWdr / rhobar;
            }
        }
    }

    if (turbAlpha > 0.0f)
    {
        float3 ta = TurbAccel(pi, ci, time, M, a, turbAlpha, turbLambda);
        acc.x += ta.x; acc.y += ta.y; acc.z += ta.z;
    }

    accel[i] = make_float4(acc.x, acc.y, acc.z, 0.0f);
    dudt[i]  = du;

    // Stable step: Courant on the signal speed, plus the force criterion.
    float amag = vlen(acc);
    float dtC = 0.3f * hi / fmaxf(vsigMax, 1e-6f);
    float dtA = (amag > 1e-12f) ? 0.3f * sqrtf(hi / amag) : 1e30f;
    dtCfl[i] = fminf(dtC, dtA);
}

// u(0) = u0 for all particles (called after a Reset / first SPH step).
__global__ void SphInitEnergyKernel(float* energy, int count, float u0)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < count) energy[i] = u0;
}

// Integrate internal energy over the COORDINATE step dt (du/dt above is per
// coordinate time), then radiative cooling.
//   uniform    : u *= exp(-dt / coolTime)                       (old behaviour)
//   local      : t_cool,i = coolTime * (rhoMean / rho_i) * sqrt(u0 / u_i)
// i.e. a two-body (bremsstrahlung-like, ~rho^2 sqrt(T)) emissivity: dense hot gas
// cools faster. That is thermally unstable - a slightly denser blob cools, loses
// pressure, gets squeezed denser - which is what breaks a smooth disk into clumps
// and filaments. A uniform cooling time can never do that.
__global__ void SphEnergyUpdateKernel(float* energy, const float* dudt, const float* density,
                                      int count, float dt, float coolTime, float uFloor,
                                      int localCooling, float rhoMean, float u0)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= count) return;
    float u = fmaxf(energy[i] + dudt[i] * dt, uFloor);
    if (coolTime > 0.0f)
    {
        float tc = coolTime;
        if (localCooling && rhoMean > 0.0f)
        {
            // sqrt of the density ratio and a tight clamp: the mean is dominated by the
            // dense inner disk, so a linear ratio with a wide clamp declared everything
            // else "underdense", gave it a 20x cooling time, and left a hot puffy halo
            // that never settled. The instability only needs the SIGN of the trend.
            float f = sqrtf(rhoMean / fmaxf(density[i], 1e-12f)) * sqrtf(fmaxf(u0, 1e-8f) / fmaxf(u, 1e-8f));
            tc *= fminf(fmaxf(f, 0.3f), 3.0f);
        }
        u *= expf(-dt / tc);
    }
    energy[i] = fmaxf(u, uFloor);
}

// Reset internal energy at recycled (respawned) particle indices to u0.
__global__ void SphScatterEnergyKernel(float* energy, const int* idx, int n, float u0)
{
    int k = blockIdx.x * blockDim.x + threadIdx.x;
    if (k < n) energy[idx[k]] = u0;
}

// Apply the SPH 3-acceleration as a covariant 4-force kick on p_mu.
// `accel` is a COORDINATE-time acceleration a = dv/dt. For unit rest mass
//   du^i/dtau = (u^0)^2 a^i + (terms along u),
// so the proper-time 4-force is F^i = (u^0)^2 a^i, projected orthogonal to u (which
// supplies the along-u terms and preserves the timelike norm to first order), and
// it acts for the proper time this particle experiences during the shared coordinate
// step: dtau = dt / u^0. (Previously F = a and dtau = dt were used, under-applying
// every fluid force by (u^0)^2 - worst exactly where the disk is densest.)
__global__ void SphKickKernel(physics::GeoState* s, const float4* accel, int count,
                              double M, double a, double dt)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= count) return;
    physics::GeoState& st = s[i];
    bhr::TVec3<double> x(st.x.y, st.x.z, st.x.w);
    bhr::TMat4<double> g    = physics::Metric<double>(x, M, a);
    bhr::TMat4<double> ginv = physics::InverseMetric<double>(x, M, a);

    const bhr::TVec4<double> u = physics::Raise<double>(ginv, st.p);
    const double u0 = (fabs(u[0]) > 1e-9) ? u[0] : 1.0;
    const double k  = u0 * u0;
    const double dTau = dt / u0;

    double F[4] = {0.0, k * (double)accel[i].x, k * (double)accel[i].y, k * (double)accel[i].z};
    double Fu = F[1] * st.p[1] + F[2] * st.p[2] + F[3] * st.p[3];   // F^mu p_mu
    bhr::TVec4<double> Fp;
    for (int mu = 0; mu < 4; ++mu) Fp[mu] = F[mu] + Fu * u[mu];     // orthogonal to u

    const bhr::TVec4<double> lowered = physics::Lower<double>(g, Fp);
    for (int mu = 0; mu < 4; ++mu) st.p[mu] += lowered[mu] * dTau;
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
