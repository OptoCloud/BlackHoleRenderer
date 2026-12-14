// Post/PostSmear.hlsl - Camera style blooming: charge above the full well spills up and
// down its column, falling off exponentially. One thread per column, two recursive passes
// (forward partial sums in g_Scratch), g_Src (the stress source) -> g_Smear.
#include "Post/PostGpu.hlsli"

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const int w = g_Frame[0].w, h = g_Frame[0].h;
    const int x = int(id.x);
    if (x >= w) return;
    const float expo = g_Frame[0].cf.expo, sat = g_Frame[0].cf.sat;
    const float a = g_Frame[0].smearA, k = g_Frame[0].smearK;
    float3 run = F3(0.0f);
    for (int y = 0; y < h; ++y)
    {
        const float3 ex = max(g_Src[uint2(x, y)].xyz * expo - F3(sat), F3(0.0f));
        run = run * a + ex;
        g_Scratch[y * w + x] = float4(run - ex, 0.0f);
    }
    run = F3(0.0f);
    for (int y = h - 1; y >= 0; --y)
    {
        const float3 ex = max(g_Src[uint2(x, y)].xyz * expo - F3(sat), F3(0.0f));
        run = run * a + ex;
        const float3 acc = g_Scratch[y * w + x].xyz + (run - ex);
        g_Smear[uint2(x, y)] = Half4Texel(min(acc * k, F3(60000.0f)), 1.0f);
    }
}
