// ParticleLab/ParticleTonemap.hlsl - exposure + Reinhard + gamma, one thread per
// pixel, in place on the HDR target. Also stamps the black-hole horizon disk
// (the old DrawHorizonDisk, which zeroed pixels) by emitting black inside the
// projected horizon radius. Replaces the CPU per-pixel tonemap loop + the full
// host->device image upload that previously ran every frame.

#include "ParticleLab/ParticleCommon.hlsli"

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint w = (uint)pc.view.x, h = (uint)pc.view.y;
    if (id.x >= w || id.y >= h) return;

    // Horizon disk: pure black occluder at the projected origin.
    float2 hc = float2(pc.misc.z, pc.misc.w);
    float  hr = pc.misc2.x;
    if (hr > 0.0)
    {
        float2 d = (float2(id.xy) + 0.5) - hc;
        if (dot(d, d) <= hr * hr)
        {
            Target[id.xy] = float4(0.0, 0.0, 0.0, 1.0);
            return;
        }
    }

    float3 c = Target[id.xy].rgb * pc.misc.y;   // exposure
    c = c / (c + 1.0);                           // Reinhard
    c = pow(saturate(c), 1.0 / 2.2);             // gamma
    Target[id.xy] = float4(c, 1.0);
}
