#pragma once

// Private kernels for CudaParticleBackend.cu. Keep all launches in that translation unit.
#include "Physics/Particle.h"

#include <cuda_runtime.h>
#include <cmath>

namespace bhr::particle::cuda {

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

} // namespace bhr::particle::cuda
