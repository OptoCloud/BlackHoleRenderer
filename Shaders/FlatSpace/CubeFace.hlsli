// FlatSpace/CubeFace.hlsli - the sky cubemap's face layout, written once for the passes
// that fill it (SkyBackground, EquirectToCube: texel -> direction) and the star splat
// (StarGen: direction -> face texel). Vulkan face order +X, -X, +Y, -Y, +Z, -Z.

#ifndef FLATSPACE_CUBE_FACE_HLSLI
#define FLATSPACE_CUBE_FACE_HLSLI

// Unit direction through face coordinate (u, v) in [-1, 1] of face `face`.
float3 CubeFaceDir(uint face, float u, float v)
{
    float3 dir;
    switch (face)
    {
    case 0: dir = normalize(float3( 1, -v, -u)); break;
    case 1: dir = normalize(float3(-1, -v,  u)); break;
    case 2: dir = normalize(float3( u,  1,  v)); break;
    case 3: dir = normalize(float3( u, -1, -v)); break;
    case 4: dir = normalize(float3( u, -v,  1)); break;
    case 5: dir = normalize(float3(-u, -v, -1)); break;
    default: dir = float3(0, 0, 1); break;
    }
    return dir;
}

// Unit ray through the centre of one cubemap texel.
float3 CubeTexelDir(uint face, uint2 pixel, uint faceSize)
{
    float size = float(faceSize);
    float u = 2.0 * (float(pixel.x) + 0.5) / size - 1.0;
    float v = 2.0 * (float(pixel.y) + 0.5) / size - 1.0;
    return CubeFaceDir(face, u, v);
}

// The inverse: the face `dir` points into, and its face coordinate in [-1, 1].
float2 CubeFaceUV(float3 dir, out uint face)
{
    float2 uv;
    float3 ad = abs(dir);
    if (ad.x >= ad.y && ad.x >= ad.z)
    {
        float inv = 1.0 / ad.x;
        if (dir.x > 0) { face = 0; uv = float2(-dir.z, -dir.y) * inv; }
        else            { face = 1; uv = float2( dir.z, -dir.y) * inv; }
    }
    else if (ad.y >= ad.x && ad.y >= ad.z)
    {
        float inv = 1.0 / ad.y;
        if (dir.y > 0) { face = 2; uv = float2(dir.x,  dir.z) * inv; }
        else            { face = 3; uv = float2(dir.x, -dir.z) * inv; }
    }
    else
    {
        float inv = 1.0 / ad.z;
        if (dir.z > 0) { face = 4; uv = float2( dir.x, -dir.y) * inv; }
        else            { face = 5; uv = float2(-dir.x, -dir.y) * inv; }
    }
    return uv;
}

#endif // FLATSPACE_CUBE_FACE_HLSLI
