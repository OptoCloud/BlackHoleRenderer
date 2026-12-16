// Post/PostComposite.hlsl - the display image: exposure, bloom, flare, CA, vignette,
// sensor model (normal or Camera style), tone map, gamma; then film grain and the Classic
// readout failure, each rounded to half as the CPU backend's Half4 buffers are between its
// stages. g_Src (the stress source) -> g_Dst.
#include "Post/PostGpu.hlsli"
#include "Post/PostStress.hlsli"
#include "Post/PostComposite.hlsli"
#include "Post/PostCamera.hlsli"
#include "Post/PostGrain.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const int w = g_Frame[0].w, h = g_Frame[0].h;
    const int x = int(id.x), y = int(id.y);
    if (x >= w || y >= h) return;
    const PostParams p = g_Frame[0].p;
    const int mw = g_Frame[0].mipW, mh = g_Frame[0].mipH;

    float3 c;
    if (g_Frame[0].cameraComposite != 0u)
        c = CameraCompositePixel(g_Src, w, h, x, y, g_Bloom0, mw, mh, g_Flare, mw, mh, g_Smear, p, g_Frame[0].cf);
    else
        c = CompositeTonemapPixel(g_Src, w, h, x, y, g_Bloom0, mw, mh, g_Flare, mw, mh, p, g_Frame[0].up);
    c = RoundHalf(c);
    if (p.grainEnable != 0u)
        c = RoundHalf(FilmGrainPixel(c, x, y, p));
    if (g_Frame[0].classicFailure != 0u)
        c = ClassicSensorFailurePixel(c, x, y, w, h, p);
    g_Dst[id.xy] = Half4Texel(c, 1.0f);
}
