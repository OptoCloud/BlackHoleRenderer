// Tests/PreviewDisplayGolden.hlsl - the display pass (Composite/PreviewDisplay.hlsl) as it
// was before the HDR headroom: exposure, Reinhard x / (x + 1) and the 8-bit output dither,
// written out here unchanged, with the current push block. Tests/TestGpuDisplay.cpp runs it
// next to the shipped pass and requires identical bits with headroom 1, so the 8-bit path
// cannot drift when the HDR curves change.

#include "Post/PostCompat.hlsli"
#include "Post/PostDither.hlsli"

struct Push
{
    uint  width;          // the rectangle to convert (top-left of both images)
    uint  height;
    float exposureEV;     // the full render's exposure (TileRenderer::GetExposureEV)
    uint  transform;      // 0 exposure + Reinhard, 1 copy (DisplayTransform)
    float ditherStrength; // LSB of the 8-bit sRGB output; 0 = off
    uint  ditherSeed;
    float headroom;       // ignored: the SDR curve only, as before the headroom existed
    uint  pad;
};

[[vk::push_constant]] Push pc;

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Hdr;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Display;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.width || id.y >= pc.height)
        return;

    float4 c = g_Hdr[id.xy];
    if (pc.transform == 0u)
    {
        const float3 hdr = c.rgb * exp2(pc.exposureEV);
        c = float4(hdr / (hdr + 1.0), 1.0);
    }
    if (pc.ditherStrength > 0.0)
    {
        [unroll]
        for (uint ch = 0u; ch < 3u; ++ch)
            c[ch] = DitherLinearForSrgb8(c[ch], pc.ditherStrength, DitherTpdf(id.x, id.y, ch, pc.ditherSeed));
    }
    g_Display[id.xy] = c;
}
