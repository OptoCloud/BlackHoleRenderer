#include "VolumeCommon.hlsli"
[numthreads(8,8,1)]
void main(uint3 id:SV_DispatchThreadID)
{
    if (any(id.xy>=vp.image.xy)) return;
    int2 p=int2((float2(id.xy)+0.5)*float2(vp.image.zw)/float2(vp.image.xy));
    p=clamp(p,0,int2(vp.image.zw)-1);
    float3 center=History[p].rgb, color=0.0; float weights=0.0;
    [unroll] for (int y=-1;y<=1;++y)
    [unroll] for (int x=-1;x<=1;++x)
    {
        if (vp.control.z==0u && (x!=0 || y!=0)) continue;
        float3 sample=History[clamp(p+int2(x,y),0,int2(vp.image.zw)-1)].rgb;
        float w=exp(-0.7*float(x*x+y*y));
        float contrast=length(sample-center)/(0.15+length(center));
        w*=exp(-contrast*contrast);
        color+=w*sample; weights+=w;
    }
    color=color/max(weights,1e-6)*vp.look.y;
    // Reinhard + gamma, the same encoding as ParticleTonemap: the swapchain is UNORM and
    // the blit/dump copy the storage image verbatim.
    color=pow(saturate(color/(1.0+color)),1.0/2.2);
    Target[id.xy]=float4(color,1.0);
}
