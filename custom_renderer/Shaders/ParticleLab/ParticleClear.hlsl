// ParticleLab/ParticleClear.hlsl - fill the HDR target with the ambient
// background colour. One thread per pixel. Replaces the CPU std::fill that ran
// over every pixel each frame (the cost that made FPS scale with window size).

#include "ParticleLab/ParticleCommon.hlsli"

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint w = (uint)pc.view.x, h = (uint)pc.view.y;
    if (id.x >= w || id.y >= h) return;
    float3 bg = float3(pc.misc2.z, pc.misc2.w, pc.misc3.x);
    Target[id.xy] = float4(bg, 1.0);
}
