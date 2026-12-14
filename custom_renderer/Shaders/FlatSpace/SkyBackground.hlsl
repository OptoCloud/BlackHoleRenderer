// FlatSpace/SkyBackground.hlsl - fill the cubemap with the star-free galaxy sky
// (diffuse disk + bulge glow, dust lanes, emission nebulae, distant galaxies).
// The model itself lives in SkyModel.hlsli, which the host C++ compiles too (CPU
// cubemap + the star catalog's dust attenuation), so this pass is only the
// cube-face -> direction mapping around it.

[[vk::binding(0, 0)]] RWTexture2DArray<float4> Cubemap;

struct PushConstants
{
    uint faceSize;
    uint faceIndex;
};

[[vk::push_constant]] PushConstants pc;

#include "FlatSpace/SkyModel.hlsli"
#include "FlatSpace/CubeFace.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.faceSize || id.y >= pc.faceSize)
        return;

    float fSize = float(pc.faceSize);
    float u = (2.0 * (float(id.x) + 0.5) / fSize) - 1.0;
    float v = (2.0 * (float(id.y) + 0.5) / fSize) - 1.0;
    float3 dir = CubeFaceDir(pc.faceIndex, u, v);

    // Texture mode bakes the SAME function the procedural mode evaluates per ray,
    // band-limited to this texel (stars included, so no separate splat pass).
    float texelRadius = 0.5 * 1.5707963 / fSize;
    Cubemap[uint3(id.xy, pc.faceIndex)] = float4(SkyColor(dir, texelRadius), 1.0);
}
