// Composite/PreviewDisplay.hlsl - the display transform of the live preview and the VR eyes
// when post FX are off: exposure 2^EV and Reinhard, exactly the normal view of
// Composite/Tonemap.hlsl without its bloom, so the preview has the full render's brightness
// and roll-off instead of a hard clip at 1.
//
// Out of place: the linear HDR input is only read. A settled preview stops tracing but is
// shown again every frame, and the post chains and the full render's seed read the same
// image as linear HDR, so it must never be tone mapped in place.
//
// No gamma encode: the output is linear [0,1) and the blit into the sRGB swapchain (or the
// sRGB VR submit image) applies the display encode, as for the full render's composite.

struct Push
{
    uint  width;        // the rectangle to convert (top-left of both images)
    uint  height;
    float exposureEV;   // the full render's exposure (TileRenderer::GetExposureEV)
};

[[vk::push_constant]] Push pc;

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Hdr;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Display;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.width || id.y >= pc.height)
        return;

    const float3 hdr = g_Hdr[id.xy].rgb * exp2(pc.exposureEV);
    g_Display[id.xy] = float4(hdr / (hdr + 1.0), 1.0);
}
