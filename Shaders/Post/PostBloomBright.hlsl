// Post/PostBloomBright.hlsl - bloom level 0: bright pass + Karis 13-tap downsample of the
// exposed source, g_Src (srcW x srcH) -> g_Dst (dstW x dstH).
#include "Post/PostGpu.hlsli"
#include "Post/PostBloom.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (int(id.x) >= pc.dstW || int(id.y) >= pc.dstH) return;
    const PostParams p = g_Frame[0].p;
    const float3 v = BloomBrightDownsamplePixel(g_Src, pc.srcW, pc.srcH, int(id.x), int(id.y),
                                                exp2(p.exposureEV), p.bloomThreshold, p.bloomKnee);
    g_Dst[id.xy] = Half4Texel(v, 1.0f);
}
