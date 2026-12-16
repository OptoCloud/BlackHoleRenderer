// Post/PostBloomDown.hlsl - bloom levels 1..4: 13-tap box downsample, g_Src -> g_Dst.
#include "Post/PostGpu.hlsli"
#include "Post/PostBloom.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (int(id.x) >= pc.dstW || int(id.y) >= pc.dstH) return;
    g_Dst[id.xy] = Half4Texel(BloomDownsamplePixel(g_Src, pc.srcW, pc.srcH, int(id.x), int(id.y)), 1.0f);
}
