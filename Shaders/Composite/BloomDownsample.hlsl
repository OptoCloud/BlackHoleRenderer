// Composite/BloomDownsample.hlsl - bright-pass + first 2x downsample (bloom level 0).
//
// Reads the full-res HDR image, applies a soft-knee bright-pass, and produces the
// first 1/2-resolution bloom level using a 5-group 13-tap box filter with Karis
// average weights to suppress fireflies from isolated bright pixels.

#include "Post/PostBloom.hlsli"

struct Push
{
    uint  dstW, dstH;   // 1/2-res (output) dimensions
    uint  srcW, srcH;   // full-res (input) dimensions
    float exposure;
    float threshold;
    float knee;         // soft-knee half-width
    float pad;
};
[[vk::push_constant]] Push pc;

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Src;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Dst;
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.dstW || id.y >= pc.dstH)
        return;

    float3 result = BloomBrightDownsamplePixel(g_Src, pc.srcW, pc.srcH, id.x, id.y,
                                               pc.exposure, pc.threshold, pc.knee);
    g_Dst[id.xy] = float4(result, 1.0);
}
