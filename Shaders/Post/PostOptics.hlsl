// Post/PostOptics.hlsl - Camera style: the image the failing optics form (defocus,
// astigmatism, rolling shutter, cracked front element: direct light only), g_Input -> g_Dst.
#include "Post/PostGpu.hlsli"
#include "Post/PostCamera.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const int w = g_Frame[0].w, h = g_Frame[0].h;
    if (int(id.x) >= w || int(id.y) >= h) return;
    const CamOptics o = g_Frame[0].o;
    const int nFrag = g_Frame[0].crackFrags;
    CamCrackSample cs = SampleCrackField(g_CrackWeight, g_CrackScatter, g_CrackShift,
                                         g_Frame[0].crackQw, g_Frame[0].crackQh, g_Frame[0].crackStep,
                                         nFrag, kCrackBinsGpu, int(id.x), int(id.y));
    const float3 c = CamOpticsPixel(g_Input, w, h, int(id.x), int(id.y), o, nFrag > 0 ? 1u : 0u, cs);
    g_Dst[id.xy] = Half4Texel(c, 1.0f);
}
