// Composite/PreviewDisplay.hlsl - the last pass before a picture is blitted into an 8-bit
// sRGB target (the swapchain, a VR eye's submit image), with the output dither.
//
// transform 0 (the live preview and the VR eyes with post FX off): exposure 2^EV and
// Reinhard, exactly the normal view of Composite/Tonemap.hlsl without its bloom, so the
// preview has the full render's brightness and roll-off instead of a hard clip at 1.
// transform 1: a copy of a picture that is already display-referred (the full render's
// composite, a post chain's output).
//
// Out of place: the input is only read. A settled preview stops tracing but is shown again
// every frame, and the post chains, the full render's seed and the EXR screenshots read the
// same images, so they never carry a tone map twice or the dither.
//
// No gamma encode: the output is linear and the blit into the sRGB target applies the
// display encode. That blit rounds to 8 bits in hardware, with no dither. So with
// ditherStrength > 0 this pass does the rounding itself (Post/PostDither.hlsli: encode,
// TPDF noise of ditherStrength LSB, round, decode) and writes the linear value of exactly
// the chosen code; the blit then re-encodes it to the same code. ditherStrength 0 leaves
// the value untouched, as before the dither existed.
//
// headroom (peak / paper white, Post/PostDisplayEncode.hlsli): 1 is the SDR Reinhard curve,
// bit for bit as before; above 1 the highlights roll off to the display's peak instead (an
// HDR swapchain, through Composite/OutputEncode.hlsl).

#include "Post/PostCompat.hlsli"
#include "Post/PostDither.hlsli"
#include "Post/PostDisplayEncode.hlsli"

struct Push
{
    uint  width;          // the rectangle to convert (top-left of both images)
    uint  height;
    float exposureEV;     // the full render's exposure (TileRenderer::GetExposureEV)
    uint  transform;      // 0 exposure + Reinhard, 1 copy (DisplayTransform)
    float ditherStrength; // LSB of the 8-bit sRGB output; 0 = off
    uint  ditherSeed;
    float headroom;       // transform 0: the curve's asymptote; 1 = SDR Reinhard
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
        c = float4(TonemapReinhardH(hdr, pc.headroom), 1.0);
    }
    if (pc.ditherStrength > 0.0)
    {
        [unroll]
        for (uint ch = 0u; ch < 3u; ++ch)
            c[ch] = DitherLinearForSrgb8(c[ch], pc.ditherStrength, DitherTpdf(id.x, id.y, ch, pc.ditherSeed));
    }
    g_Display[id.xy] = c;
}
