// Composite/BloomDown.hlsl - 2x downsample for bloom levels 1-4.
//
// Simple 5-group 13-tap box filter, no bright-pass.

#include "Post/PostBloom.hlsli"

struct Push
{
    uint dstW, dstH;
    uint srcW, srcH;
};
[[vk::push_constant]] Push pc;

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Src;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Dst;
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.dstW || id.y >= pc.dstH)
        return;

    float3 result = BloomDownsamplePixel(g_Src, pc.srcW, pc.srcH, id.x, id.y);
    g_Dst[id.xy] = float4(result, 1.0);
}
