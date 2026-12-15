#ifndef PARTICLE_VOLUME_COMMON
#define PARTICLE_VOLUME_COMMON

struct VolumeParticle { float4 positionMass; float4 thermal; };
struct VolumeParams
{
    float4 c0,c1,c2,c3;             // inverse VP columns
    float4 camera;                  // xyz, horizon radius
    float4 domain;                  // min xyz, voxel width
    uint4 counts;                   // grid size, particles, RNG frame, scatter depth
    float4 medium;                  // extinction per density, fixed-point scale, energy range, albedo
    float4 lighting;                // direction to directional light, radiance
    float4 look;                    // emission, exposure, unused, unused
    uint4 image;                    // full width/height, trace width/height
    uint4 control;                  // reset history, accumulated samples, spatial filter, unused
    float4 background;
};
[[vk::binding(0,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> Target;
[[vk::binding(1,0)]] StructuredBuffer<VolumeParticle> Particles;
[[vk::binding(2,0)]] RWStructuredBuffer<uint2> Accum;
[[vk::binding(3,0)]] RWStructuredBuffer<float2> Grid;
[[vk::binding(4,0)]] ConstantBuffer<VolumeParams> vp;
[[vk::binding(5,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> History;

uint GridIndex(int3 p) { return (uint)((p.z*(int)vp.counts.x+p.y)*(int)vp.counts.x+p.x); }
uint HashVolume(uint h)
{
    h^=h>>16; h*=0x7feb352du; h^=h>>15; h*=0x846ca68bu; return h^(h>>16);
}
float RandomVolume(inout uint state)
{
    state=HashVolume(state+0x9e3779b9u);
    return (float(state>>8)+0.5)/16777216.0;
}
float3 HeatColor(float heat)
{
    return lerp(float3(1.0,0.24,0.05),float3(0.68,0.83,1.0),smoothstep(0.0,1.0,heat));
}

// Ray interval inside the fixed preview volume. No scene-wide/geodesic march.
float2 VolumeBox(float3 origin,float3 direction)
{
    float3 safe=float3(abs(direction.x)>1e-8?direction.x:1e-8,
                       abs(direction.y)>1e-8?direction.y:1e-8,
                       abs(direction.z)>1e-8?direction.z:1e-8);
    float3 t0=(vp.domain.xyz-origin)/safe;
    float3 t1=(vp.domain.xyz+vp.domain.w*float(vp.counts.x)-origin)/safe;
    float3 lo=min(t0,t1), hi=max(t0,t1);
    return float2(max(max(lo.x,lo.y),lo.z),min(min(hi.x,hi.y),hi.z));
}
float HorizonHit(float3 origin,float3 direction)
{
    float r=vp.camera.w;
    if (dot(origin,origin)<=r*r) return 0.0;
    float b=dot(origin,direction), d=b*b-dot(origin,origin)+r*r;
    if (d<0.0) return 1e30;
    float t=-b-sqrt(d);
    return t>=0.0?t:1e30;
}

// Piecewise-constant voxel DDA. A ray crosses at most 3*N cells, N<=96.
// collision: samples an exponential free-flight scattering event AND integrates the
// thermal emission along the whole segment deterministically,
//     emitted = sum_cells T_before (1 - exp(-dtau)) (1 - albedo) j HeatColor(heat),
// the exact expectation of the analog collision estimator (far less noise, unbiased:
// emission over the full segment + albedo * L_in at the sampled collision + background
// only when nothing is hit). shadow: transmittance through exactly the same field.
// Hard cap covers the whole grid.
float WalkVolume(float3 origin,float3 direction,float tau,bool shadow,
                 out float distance,out float heat,out float blocked,out float3 emitted)
{
    distance=0.0; heat=0.0; blocked=0.0; emitted=0.0;   // blocked: 1 = the horizon stops the ray (float, not out bool: see CONTRIBUTING.md)
    float found=0.0;
    float emitScale=(1.0-vp.medium.w)*vp.look.x;
    float horizon=HorizonHit(origin,direction);
    float2 interval=VolumeBox(origin,direction);
    float t=max(interval.x,0.0)+vp.domain.w*1e-4;
    float end=min(interval.y,horizon);
    if (t>=end) { blocked=horizon<max(interval.y,0.0)?1.0:0.0; return shadow?(blocked>0.5?0.0:1.0):0.0; }
    float3 safe=float3(abs(direction.x)>1e-8?direction.x:1e-8,
                       abs(direction.y)>1e-8?direction.y:1e-8,
                       abs(direction.z)>1e-8?direction.z:1e-8);
    int3 step=int3(direction.x>=0?1:-1,direction.y>=0?1:-1,direction.z>=0?1:-1);
    int3 cell=clamp(int3(floor((origin+t*direction-vp.domain.xyz)/vp.domain.w)),0,int(vp.counts.x)-1);
    float3 edge=vp.domain.xyz+(float3(cell)+float3(step.x>0?1:0,step.y>0?1:0,step.z>0?1:0))*vp.domain.w;
    float3 next=(edge-origin)/safe;
    float3 delta=abs(vp.domain.w/safe);
    float optical=0.0;
    [loop] for (int iteration=0;iteration<384;++iteration)
    {
        float exitT=min(end,min(next.x,min(next.y,next.z)));
        float2 field=Grid[GridIndex(cell)];
        float sigma=max(field.x*vp.medium.x,0.0);
        float depth=sigma*max(exitT-t,0.0);
        if (!shadow && depth>0.0)
        {
            emitted+=exp(-optical)*(1.0-exp(-depth))*emitScale*HeatColor(field.y);
            if (found==0.0 && tau<depth) { distance=t+tau/sigma; heat=field.y; found=1.0; }
        }
        tau-=depth; optical+=depth;
        if (optical>16.0 && (shadow || found>0.0)) return found;
        if (exitT>=end)
        { blocked=horizon<=interval.y?1.0:0.0; return shadow?(blocked>0.5?0.0:exp(-optical)):found; }
        float eps=vp.domain.w*1e-5;
        if (next.x<=exitT+eps) { cell.x+=step.x; next.x+=delta.x; }
        if (next.y<=exitT+eps) { cell.y+=step.y; next.y+=delta.y; }
        if (next.z<=exitT+eps) { cell.z+=step.z; next.z+=delta.z; }
        if (any(cell<0) || any(cell>=int(vp.counts.x)))
        { blocked=horizon<=interval.y?1.0:0.0; return shadow?(blocked>0.5?0.0:exp(-optical)):found; }
        t=exitT;
    }
    blocked=1.0; return found; // should be unreachable for supported grid sizes
}

#endif
