#include "VolumeCommon.hlsli"
[numthreads(8,8,1)]
void main(uint3 id:SV_DispatchThreadID)
{
    if (any(id.xy>=vp.image.zw)) return;
    uint rng=HashVolume(id.x+vp.image.z*id.y+HashVolume(vp.counts.z));
    float2 pixel=float2(id.xy)+float2(RandomVolume(rng),RandomVolume(rng));
    float2 ndc=pixel/float2(vp.image.zw)*2.0-1.0; ndc.y=-ndc.y;
    float4 farPoint=vp.c0*ndc.x+vp.c1*ndc.y+vp.c2+vp.c3;
    float3 origin=vp.camera.xyz;
    float3 direction=normalize(farPoint.xyz/farPoint.w-origin);
    float3 radiance=0.0, throughput=1.0;
    [loop] for (uint bounce=0;bounce<3;++bounce)
    {
        float distance,heat,blocked; float3 emitted;
        float event=WalkVolume(origin,direction,-log(RandomVolume(rng)),false,distance,heat,blocked,emitted);
        // Emission is integrated along the whole segment (expected value, see WalkVolume);
        // the sampled collision only carries the scattered part, weight albedo.
        radiance+=throughput*emitted;
        if (event<0.5)
        { if (blocked<0.5) radiance+=throughput*vp.background.rgb; break; }
        float3 hitPoint=origin+distance*direction;
        if (bounce>=vp.counts.w) break;
        throughput*=vp.medium.w;
        float dummyDistance,dummyHeat,dummyBlocked; float3 dummyEmitted;
        float3 lightDirection=normalize(vp.lighting.xyz);
        float visibility=WalkVolume(hitPoint+lightDirection*vp.domain.w*1e-4,lightDirection,0.0,true,
                                    dummyDistance,dummyHeat,dummyBlocked,dummyEmitted);
        radiance+=throughput*visibility*vp.lighting.w*(1.0/(4.0*3.14159265))*float3(1.0,0.94,0.84);
        float z=1.0-2.0*RandomVolume(rng), phi=6.2831853*RandomVolume(rng);
        float s=sqrt(max(1.0-z*z,0.0));
        direction=float3(s*cos(phi),s*sin(phi),z);
        origin=hitPoint+direction*vp.domain.w*1e-4;
    }
    radiance=min(max(radiance,0.0),60000.0);
    if (vp.control.x==0u)
        radiance=lerp(History[id.xy].rgb,radiance,1.0/float(vp.control.y));
    History[id.xy]=float4(radiance,1.0);
}
