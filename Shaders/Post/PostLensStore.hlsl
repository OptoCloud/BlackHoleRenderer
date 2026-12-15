// Post/PostLensStore.hlsl - lens-PSF bloom: the convolved grid back into bloom level 0
// (max(re / N, 0) per channel), g_Fft -> g_Dst (dstW x dstH).
#include "Post/PostGpu.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (int(id.x) >= pc.dstW || int(id.y) >= pc.dstH) return;
    const uint nx = uint(g_Frame[0].lensNx), ny = uint(g_Frame[0].lensNy);
    const uint i = id.y * nx + id.x;
    const float invN = g_Frame[0].lensInvN;
    float3 v;
    v.x = max(g_Fft[i].x * invN, 0.0f);
    v.y = max(g_Fft[i + nx * ny].x * invN, 0.0f);
    v.z = max(g_Fft[i + 2u * nx * ny].x * invN, 0.0f);
    g_Dst[id.xy] = Half4Texel(v, 1.0f);
}
