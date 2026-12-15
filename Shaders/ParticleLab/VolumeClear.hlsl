#include "VolumeCommon.hlsli"
[numthreads(64,1,1)]
void main(uint3 id:SV_DispatchThreadID)
{
    uint n=vp.counts.x;
    if (id.x<n*n*n) Accum[id.x]=uint2(0,0);
}
