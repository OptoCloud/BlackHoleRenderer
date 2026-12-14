// Post/PostFft.hlsl - one radix-2 FFT line per workgroup, in groupshared memory
// (decimation in time, like Fft1D on the host; no normalisation). Line `gid.x` of channel
// `gid.y` starts at gid.y*chanStride + gid.x*lineStride; its elements are elemStride apart.
// sign -1 forward, +1 inverse. n <= kPostFftMaxN, a power of two.
#include "Post/PostGpu.hlsli"

groupshared float2 s_line[kPostFftMaxN];

[numthreads(256, 1, 1)]
void main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID)
{
    const uint n = pc.n;
    const uint base = gid.y * pc.chanStride + gid.x * pc.lineStride;
    for (uint i = tid.x; i < n; i += 256u)
        s_line[reversebits(i) >> (32u - pc.logN)] = g_Fft[base + i * pc.elemStride];
    GroupMemoryBarrierWithGroupSync();

    for (uint len = 2u; len <= n; len <<= 1u)
    {
        const uint hl = len >> 1u;
        const uint tstep = uint(kPostFftMaxN) / len;
        for (uint b = tid.x; b < (n >> 1u); b += 256u)
        {
            const uint k  = b % hl;
            const uint i0 = (b / hl) * len + k;
            const uint i1 = i0 + hl;
            float2 tw = g_Twiddle[k * tstep];
            if (pc.sign > 0) tw.y = -tw.y;
            const float2 u = s_line[i0];
            const float2 v = s_line[i1];
            const float2 vw = float2(v.x * tw.x - v.y * tw.y, v.x * tw.y + v.y * tw.x);
            s_line[i0] = u + vw;
            s_line[i1] = u - vw;
        }
        GroupMemoryBarrierWithGroupSync();
    }

    for (uint i = tid.x; i < n; i += 256u)
        g_Fft[base + i * pc.elemStride] = s_line[i];
}
