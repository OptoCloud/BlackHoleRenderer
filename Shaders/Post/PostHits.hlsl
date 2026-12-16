// Post/PostHits.hlsl - radiation hits added to a private copy of the bloom source
// (pre-exposure units), g_Src -> g_Dst.
#include "Post/PostGpu.hlsli"
#include "Post/PostStress.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const int w = g_Frame[0].w, h = g_Frame[0].h;
    if (int(id.x) >= w || int(id.y) >= h) return;
    const float4 c = g_Src[id.xy];
    const float3 v = c.xyz + RadiationHitsPixel(int(id.x), int(id.y), w, h, g_Frame[0].p) * g_Frame[0].invE;
    g_Dst[id.xy] = Half4Texel(v, c.w);
}
