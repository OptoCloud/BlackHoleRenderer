#include "VolumeCommon.hlsli"
// SPH reconstruction D(x) = sum_i m_i W(|x - x_i|, h_i) on the voxel grid, cubic-spline
// (M4) kernel with support 2h. Discrete weights are renormalized per particle, so the
// deposited mass is exactly m_i whatever h/voxel is. h is floored at half a voxel (a
// sub-voxel particle still lands in its neighbours, like cloud-in-cell) and the footprint
// is capped at +-4 voxels (h beyond that is clamped: raise the grid resolution instead).
// Fixed-point deposit with stochastic rounding: unbiased even when a particle's share of
// a cell is below one unit.
#define VOL_KERNEL_MAX_RADIUS 4

float M4Kernel(float q)
{
    if (q >= 2.0) return 0.0;
    if (q >= 1.0) { float t = 2.0 - q; return 0.25 * t * t * t; }
    return 1.0 - 1.5 * q * q + 0.75 * q * q * q;
}

[numthreads(64,1,1)]
void main(uint3 id:SV_DispatchThreadID)
{
    if (id.x>=vp.counts.y) return;
    VolumeParticle p=Particles[id.x];
    if (any(isnan(p.positionMass)) || any(isinf(p.positionMass)) || p.positionMass.w<=0.0) return;
    // Thermal input is unpacked simulation energy, normalized only for display.
    float heat=saturate(p.thermal.x/max(vp.medium.z,1e-6));
    float dx=vp.domain.w;
    float hv=clamp((isnan(p.thermal.y)?0.0:p.thermal.y)/dx,0.5,0.5*VOL_KERNEL_MAX_RADIUS);  // h in voxels
    float3 q=(p.positionMass.xyz-vp.domain.xyz)/dx-0.5;        // voxel-centre coordinates
    int3 lo=int3(ceil(q-2.0*hv)), hi=int3(floor(q+2.0*hv));
    lo=max(lo,0); hi=min(hi,int(vp.counts.x)-1);
    if (any(lo>hi)) return;
    float sum=0.0;
    [loop] for (int z=lo.z;z<=hi.z;++z)
    [loop] for (int y=lo.y;y<=hi.y;++y)
    [loop] for (int x=lo.x;x<=hi.x;++x)
        sum+=M4Kernel(length(float3(x,y,z)-q)/hv);
    // Footprint clipped by the domain edge: renormalizing would pile the outside mass onto
    // the boundary, so keep the full-space normalization there instead.
    float full=0.0;
    if (any(int3(ceil(q-2.0*hv))<0) || any(int3(floor(q+2.0*hv))>=int(vp.counts.x)))
    {
        int r=int(ceil(2.0*hv)); float3 f=q-floor(q);
        [loop] for (int z=-r;z<=r+1;++z)
        [loop] for (int y=-r;y<=r+1;++y)
        [loop] for (int x=-r;x<=r+1;++x)
            full+=M4Kernel(length(float3(x,y,z)-f)/hv);
    }
    float norm=1.0/max(full>0.0?full:sum,1e-6);
    float units=p.positionMass.w*vp.medium.y*norm;
    uint rng=HashVolume(id.x*0x9e3779b9u+vp.counts.z);
    [loop] for (int z=lo.z;z<=hi.z;++z)
    [loop] for (int y=lo.y;y<=hi.y;++y)
    [loop] for (int x=lo.x;x<=hi.x;++x)
    {
        float w=M4Kernel(length(float3(x,y,z)-q)/hv);
        if (w<=0.0) continue;
        float m=units*w, mh=m*heat;
        uint im=(uint)floor(m), ih=(uint)floor(mh);
        if (RandomVolume(rng)<m-float(im)) ++im;
        if (RandomVolume(rng)<mh-float(ih)) ++ih;
        uint index=GridIndex(int3(x,y,z));
        if (im) InterlockedAdd(Accum[index].x,im);
        if (ih) InterlockedAdd(Accum[index].y,ih);
    }
}
