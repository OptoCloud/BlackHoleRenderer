// Post/PostLensLoad.hlsl - lens-PSF bloom: the half-res exposed source into the FFT grid
// (channel-major, nx*ny per channel, zero outside the dstW x dstH image), g_Src -> g_Fft.
#include "Post/PostGpu.hlsli"
#include "Post/PostFftSources.hlsli"

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const int nx = g_Frame[0].lensNx, ny = g_Frame[0].lensNy;
    if (int(id.x) >= nx || int(id.y) >= ny) return;
    float v = 0.0f;
    if (int(id.x) < pc.dstW && int(id.y) < pc.dstH)
        v = LensBloomSourceTexel(g_Src, pc.srcW, pc.srcH, int(id.x), int(id.y), int(id.z), exp2(g_Frame[0].p.exposureEV));
    g_Fft[id.z * uint(nx * ny) + id.y * uint(nx) + id.x] = float2(v, 0.0f);
}
