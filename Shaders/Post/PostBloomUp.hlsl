// Post/PostBloomUp.hlsl - bloom upsample: the coarse level g_Src (tent) accumulated into
// the finer level g_Dst in place.
#include "Post/PostGpu.hlsli"
#include "Post/PostBloom.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (int(id.x) >= pc.dstW || int(id.y) >= pc.dstH) return;
    const float3 existing = g_Dst[id.xy].xyz;
    const float3 v = BloomUpsamplePixel(g_Src, pc.srcW, pc.srcH, existing, pc.dstW, pc.dstH,
                                        int(id.x), int(id.y), g_Frame[0].p.bloomScatter);
    g_Dst[id.xy] = Half4Texel(v, 1.0f);
}
