// FlatSpace/EquirectToCube.hlsl - Convert equirectangular panorama to
// cubemap. One dispatch per face.

[[vk::binding(0, 0)]] RWTexture2DArray<float4> Cubemap;
[[vk::binding(1, 0)]] Texture2D<float4>         Equirect;
[[vk::binding(1, 0)]] SamplerState              EquirectSampler;

struct PushConstants
{
    uint faceSize;
    uint faceIndex;
};

[[vk::push_constant]] PushConstants pc;

static const float PI = 3.14159265358979323846;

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

    // Direction to equirectangular UV. This renderer is Z-up (spin axis +Z,
    // Z-up camera), so the panorama's zenith must map to +Z - measuring the
    // polar angle from dir.y instead tipped the whole panorama 90 deg onto its
    // side.
    float theta = acos(clamp(dir.z, -1.0, 1.0));  // [0, pi], Z-up (zenith = +Z)
    float phi   = atan2(dir.y, dir.x);             // [-pi, pi]

    float2 texCoord;
    texCoord.x = (phi + PI) / (2.0 * PI);  // [0, 1]
    texCoord.y = theta / PI;                // [0, 1]

    float4 color = Equirect.SampleLevel(EquirectSampler, texCoord, 0.0);
    Cubemap[uint3(id.xy, pc.faceIndex)] = color;
}
