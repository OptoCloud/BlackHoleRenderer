// Composite/OutputEncode.hlsl - the last pass before a swapchain that is deeper than 8 bits
// or HDR (Renderer/OutputEncodePass): the frame's picture (the compose image: linear,
// display-relative, 1 = paper white, what the blits of the 8-bit path would have written
// into the swapchain) under the UI layer (ImGui, drawn into its own 8-bit sRGB image and
// read through an sRGB view, so the loads are linear and premultiplied), composed in linear
// light and encoded for the swapchain (Post/PostDisplayEncode.hlsli):
//   - kEncodeSrgb:  sRGB OETF, for a 10-bit or fp16 SDR swapchain (SRGB_NONLINEAR);
//   - kEncodeScRgb: nits / 80, for an fp16 EXTENDED_SRGB_LINEAR swapchain;
//   - kEncodeHdr10: PQ of the BT.2020 nits, for a 10-bit HDR10_ST2084 swapchain.
// The output is an image of the swapchain's own bit layout, copied into it unchanged
// (vkCmdCopyImage): rgba16f here, rgb10a2 in Composite/OutputEncode10.hlsl (which includes
// this file). swapRedBlue writes a 10-bit A2R10G10B10 swapchain through the A2B10G10R10
// image. The 8-bit sRGB swapchain never runs this pass.

#include "Post/PostCompat.hlsli"
#include "Post/PostDither.hlsli"
#include "Post/PostDisplayEncode.hlsli"

struct Push
{
    uint  width;        // the swapchain extent
    uint  height;
    uint  encoding;     // kEncodeSrgb, kEncodeScRgb, kEncodeHdr10
    uint  swapRedBlue;  // 1: write B, G, R (A2R10G10B10 swapchain)
    float sceneWhite;   // nits of d = 1 (paper white); HDR encodings only
    float uiWhite;      // nits of UI white; HDR encodings only
};

[[vk::push_constant]] Push pc;

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Compose;
[[vk::binding(1, 0)]] Texture2D<float4> g_Ui;
#if defined(OUTPUT_RGB10A2)
[[vk::binding(2, 0)]] [[vk::image_format("rgb10a2")]] RWTexture2D<float4> g_Out;
#else
[[vk::binding(2, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Out;
#endif

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.width || id.y >= pc.height)
        return;
    const float3 scene = g_Compose[id.xy].rgb;
    const float4 ui = g_Ui.Load(int3(id.xy, 0));
    float3 e = ComposeAndEncode(scene, ui, pc.sceneWhite, pc.uiWhite, pc.encoding);
#if defined(OUTPUT_RGB10A2)
    e = float3(Unorm10Store(e.x), Unorm10Store(e.y), Unorm10Store(e.z));
#endif
    if (pc.swapRedBlue != 0u)
        e = e.bgr;
    g_Out[id.xy] = float4(e, 1.0);
}
