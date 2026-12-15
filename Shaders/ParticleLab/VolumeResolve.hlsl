#include "VolumeCommon.hlsli"
[numthreads(64,1,1)]
void main(uint3 id:SV_DispatchThreadID)
{
    uint n=vp.counts.x;
    if (id.x>=n*n*n) return;
    uint2 a=Accum[id.x];
    float mass=float(a.x)/vp.medium.y;
    Grid[id.x]=float2(mass/(vp.domain.w*vp.domain.w*vp.domain.w),a.x>0?float(a.y)/float(a.x):0.0);
}
