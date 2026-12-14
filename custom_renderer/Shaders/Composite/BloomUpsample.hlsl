// Composite/BloomUpsample.hlsl - 9-tap tent upsample with accumulation.
//
// Upsamples g_Src (coarser level) using a 3x3 tent filter and accumulates
// (adds) the result into g_Acc (finer level). Each upsample step doubles the
// bloom resolution and accumulates energy from smaller scales.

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

float3 BilinearSrc(float2 pos)
{
    int2   i0  = int2(floor(pos));
    float2 f   = pos - float2(i0);
    int2   lim = int2(pc.coarseW - 1, pc.coarseH - 1);
    float3 p00 = g_Src[clamp(i0,            int2(0,0), lim)].rgb;
    float3 p10 = g_Src[clamp(i0+int2(1,0), int2(0,0), lim)].rgb;
    float3 p01 = g_Src[clamp(i0+int2(0,1), int2(0,0), lim)].rgb;
    float3 p11 = g_Src[clamp(i0+int2(1,1), int2(0,0), lim)].rgb;
    return lerp(lerp(p00, p10, f.x), lerp(p01, p11, f.x), f.y);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.fineW || id.y >= pc.fineH)
        return;

    // Map fine pixel to coarse texture space for the tent filter centre.
    float2 coarsePos = (float2(id.xy) + 0.5) * float2(pc.coarseW, pc.coarseH)
                       / float2(pc.fineW, pc.fineH) - 0.5;

    // 3x3 tent: sample at integer coarse offsets with bilinear.
    // Weights: corners=1, edges=2, centre=4 (normalised to 16).
    float3 s = float3(0, 0, 0);
    [unroll] for (int dy = -1; dy <= 1; ++dy)
    [unroll] for (int dx = -1; dx <= 1; ++dx)
    {
        float w = (dx == 0 ? 2.0 : 1.0) * (dy == 0 ? 2.0 : 1.0);
        s += BilinearSrc(coarsePos + float2(dx, dy)) * w;
    }
    s /= 16.0;

    // Accumulate (add) into the finer level.
    float3 existing = g_Acc[id.xy].rgb;
    g_Acc[id.xy] = float4(existing + s * pc.scatter, 1.0);
}
