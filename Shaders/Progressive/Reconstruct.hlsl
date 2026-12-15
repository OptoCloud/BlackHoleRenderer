// Progressive/Reconstruct.hlsl - sparse spatial fill (preview only).
//
// The sparse renderer is a ROUGH, FAST framing preview and never produces the
// final image (that is the tile path). So this pass keeps only the cheap
// spatial fill and drops the image-quality machinery that used to live here:
// temporal reprojection, the previous-frame history, and the convergence-driven
// blend are all gone (they caused ghosting and cost a full extra image + copy
// per frame for quality the preview does not need).
//
// One thread per output pixel:
//   - pixel sampled this frame  -> use its freshly-traced colour
//   - else                      -> Gaussian gather over nearby sampled pixels
//   - else (no neighbours yet)  -> black (fills in within a frame or two)

struct Push
{
    uint width;
    uint height;
};

[[vk::push_constant]] Push pc;

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_AccumColor; // sparse traced
[[vk::binding(1, 0)]] [[vk::image_format("r32ui")]]   RWTexture2D<uint>   g_SampleMap;  // 1 = traced this frame
[[vk::binding(2, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Output;     // final HDR output

// Gather spatial neighbors that were sampled this frame.
float4 SpatialGather(int2 px, uint2 res)
{
    const int kRadius = 3;
    float4 sum = float4(0, 0, 0, 0);
    float  w   = 0.0;

    [unroll]
    for (int dy = -kRadius; dy <= kRadius; ++dy)
    [unroll]
    for (int dx = -kRadius; dx <= kRadius; ++dx)
    {
        int2 n = px + int2(dx, dy);
        if (any(n < int2(0, 0)) || any(n >= int2(res)))
            continue;
        uint m = g_SampleMap[uint2(n)];
        if (m == 0u)
            continue;

        float d2 = float(dx * dx + dy * dy);
        float weight = exp(-0.5 * d2);
        sum += weight * g_AccumColor[uint2(n)];
        w   += weight;
    }

    if (w > 0.0)
        return sum / w;
    return float4(0, 0, 0, 0);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.width || id.y >= pc.height)
        return;
    uint2 px  = id.xy;
    uint2 res = uint2(pc.width, pc.height);

    float4 out_;
    if (g_SampleMap[px] != 0u)
        out_ = g_AccumColor[px];          // freshly traced this frame
    else
        out_ = SpatialGather(int2(px), res); // cheap fill from sampled neighbours

    g_Output[px] = out_;
}
