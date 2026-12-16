// Post/PostLink.hlsl - Physical style: the failing camera link moves and corrupts the
// display image, a gather from a copy, g_Src -> g_Dst.
#include "Post/PostGpu.hlsli"
#include "Post/PostStress.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const int w = g_Frame[0].w, h = g_Frame[0].h;
    if (int(id.x) >= w || int(id.y) >= h) return;
    g_Dst[id.xy] = Half4Texel(LinkFailurePixel(g_Src, int(id.x), int(id.y), w, h, g_Frame[0].lf), 1.0f);
}
