// Composite/BloomUpsample.hlsl - 9-tap tent upsample with accumulation.
//
// Upsamples g_Src (coarser level) using a 3x3 tent filter and accumulates
// (adds) the result into g_Acc (finer level). Each upsample step doubles the
// bloom resolution and accumulates energy from smaller scales.

#include "Post/PostBloom.hlsli"

struct Push
{
    uint  fineW, fineH;
    uint  coarseW, coarseH;
    float scatter;   // energy scatter weight (typically 0.5 - 1.0)
    uint  pad;
};
[[vk::push_constant]] Push pc;

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Src; // coarser level (read)
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Acc; // finer level (read + write)
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.fineW || id.y >= pc.fineH)
        return;

    float3 result = BloomUpsamplePixel(g_Src, pc.coarseW, pc.coarseH, g_Acc[id.xy].rgb,
                                       pc.fineW, pc.fineH, id.x, id.y, pc.scatter);
    g_Acc[id.xy] = float4(result, 1.0);
}
