// Composite/BloomDown.hlsl - 2x downsample for bloom levels 1-4.
//
// Simple 5-group 13-tap box filter, no bright-pass.

struct Push
{
    uint dstW, dstH;
    uint srcW, srcH;
};
[[vk::push_constant]] Push pc;

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Src;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Dst;

float3 BilinearSrc(float2 pos)
{
    int2   i0  = int2(floor(pos));
    float2 f   = pos - float2(i0);
    int2   lim = int2(pc.srcW - 1, pc.srcH - 1);
    float3 p00 = g_Src[clamp(i0,            int2(0,0), lim)].rgb;
    float3 p10 = g_Src[clamp(i0+int2(1,0), int2(0,0), lim)].rgb;
    float3 p01 = g_Src[clamp(i0+int2(0,1), int2(0,0), lim)].rgb;
    float3 p11 = g_Src[clamp(i0+int2(1,1), int2(0,0), lim)].rgb;
    return lerp(lerp(p00, p10, f.x), lerp(p01, p11, f.x), f.y);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.dstW || id.y >= pc.dstH)
        return;

    float2 sc = float2(id.xy) * 2.0 + 0.5;   // 2x2 block centre (BloomDownsample.hlsl)

    float3 A = BilinearSrc(sc + float2(-1, -1));
    float3 B = BilinearSrc(sc + float2(+1, -1));
    float3 C = BilinearSrc(sc + float2(-1, +1));
    float3 D = BilinearSrc(sc + float2(+1, +1));
    float3 E = BilinearSrc(sc);

    // Equal weights (no Karis needed after first level)
    float3 result = (A + B + C + D) * 0.125 + E * 0.5;

    g_Dst[id.xy] = float4(result, 1.0);
}
