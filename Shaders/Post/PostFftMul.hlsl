// Post/PostFftMul.hlsl - the grid times the kernel spectrum, element-wise (complex),
// pc.n elements, four per thread.
#include "Post/PostGpu.hlsli"
#include "Post/PostFftMath.hlsli"

[numthreads(256, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    for (uint j = 0u; j < 4u; ++j)
    {
        const uint i = id.x * 4u + j;
        if (i >= pc.n) return;
        const float2 a = g_Fft[i];
        const float2 k = g_FftKernel[i];
        g_Fft[i] = FftMultiply(a, k);
    }
}
