// Post/PostFlare.hlsl - the half-res flare layer: diffraction starburst, anamorphic streak
// and point ghosts of the frame's emitters, -> g_Flare.
#include "Post/PostGpu.hlsli"
#include "Post/PostFlare.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const int fw = g_Frame[0].mipW, fh = g_Frame[0].mipH;
    if (int(id.x) >= fw || int(id.y) >= fh) return;
    const float aspect = float(g_Frame[0].w) / float(g_Frame[0].h);
    const float2 uv = (float2(float(id.x), float(id.y)) + 0.5f) / float2(float(fw), float(fh));
    const float3 v = FlareRenderPixel(uv, aspect, g_Psf, g_Frame[0].psfDim, g_Frame[0].hasPsf,
                                      g_Emitters, g_Frame[0].numEmitters, g_Ghosts, g_Frame[0].numGhosts,
                                      g_Frame[0].p);
    g_Flare[id.xy] = Half4Texel(v, 1.0f);
}
