// BlackHole/SceneObject.hlsl - one solid, lit 3D object placed in the curved scene.
//
// The object is a signed distance function (SDF), so any analytic shape is a few
// lines (sphere / box / torus / capsule today) and the intersection code never
// changes. Rays are curved, so the object is tested per integration step against
// the straight chord of that step, by sphere tracing the SDF along the chord. Away
// from the horizon (the only place a solid object can exist) a step's path is
// straight to far better than a pixel, so the chord is an excellent stand-in.
//
// A triangle mesh plugs in at the same spot (chord vs BVH instead of chord vs
// SDF, SceneMesh.hlsl). Everything downstream (ordering against the disk and
// the star, shading, redshift) is shared.

#ifndef BLACKHOLE_SCENE_OBJECT_HLSL
#define BLACKHOLE_SCENE_OBJECT_HLSL

#include "SceneMesh.hlsl"
#include "../Common/Rec709.hlsli"
#include "DiskPattern.hlsl"

// objPosSize = (position relative to the hole xyz, half-size s); s <= 0 = no object
// objParams  = (shape 0 sphere / 1 box / 2 torus / 3 capsule / 4 imported mesh, spin rad, tilt rad, -)

float3 ObjToLocal(float3 p, float4 objParams)
{
    float cz = cos(objParams.y), sz = sin(objParams.y);
    float3 q = float3(cz * p.x + sz * p.y, -sz * p.x + cz * p.y, p.z);      // spin about world Z
    float cx = cos(objParams.z), sx = sin(objParams.z);
    return float3(q.x, cx * q.y + sx * q.z, -sx * q.y + cx * q.z);           // tilt about local X
}

float3 ObjToWorldDir(float3 n, float4 objParams)
{
    float cx = cos(objParams.z), sx = sin(objParams.z);
    float3 q = float3(n.x, cx * n.y - sx * n.z, sx * n.y + cx * n.z);
    float cz = cos(objParams.y), sz = sin(objParams.y);
    return float3(cz * q.x - sz * q.y, sz * q.x + cz * q.y, q.z);
}

// Signed distance to the object, p in the object's LOCAL frame, s = half-size.
float ObjSdf(float3 p, float s, int shape)
{
    if (shape == 1)                                   // box with slightly rounded edges
    {
        float3 q = abs(p) - float3(s, s, s) * 0.92;
        return length(max(q, 0.0)) + min(max(q.x, max(q.y, q.z)), 0.0) - 0.08 * s;
    }
    if (shape == 2)                                   // torus, ring in the local XY plane
    {
        float2 q = float2(length(p.xy) - 0.72 * s, p.z);
        return length(q) - 0.28 * s;
    }
    if (shape == 3)                                   // capsule along local X ("a ship")
    {
        float3 q = p; q.x -= clamp(q.x, -0.62 * s, 0.62 * s);
        return length(q) - 0.38 * s;
    }
    return length(p) - s;                             // sphere
}

// Result of testing one chord against the object.
struct ObjHit
{
    float  t;        // chord parameter in [0,1]; 2 = miss
    float3 normal;   // WORLD-space normal; only filled for meshes (SDF shapes use ObjNormal)
    float  hasNormal;
};

float ObjTraceChordSdf(float3 p0, float3 p1, float s, float4 objParams);

// Test the chord p0 -> p1 (both relative to the OBJECT centre) against the object.
ObjHit ObjTraceChordAny(float3 p0, float3 p1, float s, float4 objParams)
{
    ObjHit r;
    r.t = 2.0; r.normal = float3(0, 0, 1); r.hasNormal = 0.0;
    int shape = (int) (objParams.x + 0.5);
#ifdef BHR_SCENE_MESH
    if (shape == 4)
    {
        // Into the mesh's normalized local frame: rotate, then divide by the half-size.
        float3 l0 = ObjToLocal(p0, objParams) / s;
        float3 l1 = ObjToLocal(p1, objParams) / s;
        // Cheap reject against the unit cube's bounding sphere (radius sqrt 3).
        float3 ld = l1 - l0;
        float  ll = max(dot(ld, ld), 1e-20);
        float3 lc = l0 + ld * saturate(-dot(l0, ld) / ll);
        if (dot(lc, lc) > 3.0) return r;
        MeshHit mh = MeshTraceSegment(l0, l1);
        if (mh.t <= 1.0)
        {
            r.t = mh.t;
            r.normal = ObjToWorldDir(mh.normal, objParams);
            r.hasNormal = 1.0;
        }
        return r;
    }
#endif
    // Without the mesh buffers (preview pass) a mesh shows as its bounding sphere.
    float4 prm = objParams;
    if (shape == 4) prm.x = 0.0;
    r.t = ObjTraceChordSdf(p0, p1, s, prm);
    return r;
}

// Sphere-trace the SDF along the chord p0 -> p1 (both relative to the OBJECT centre).
// Returns the chord parameter t in [0,1] of the first hit, or 2.0 for a miss.
float ObjTraceChordSdf(float3 p0, float3 p1, float s, float4 objParams)
{
    float3 seg = p1 - p0;
    float  len = length(seg);
    if (len < 1e-6) return 2.0;
    float3 dir = seg / len;

    // Cheap reject: closest approach of the chord to the centre vs a bounding sphere.
    float  tc = clamp(-dot(p0, dir), 0.0, len);
    float3 pc = p0 + dir * tc;
    float  rb = 1.75 * s;
    if (dot(pc, pc) > rb * rb) return 2.0;

    int   shape = (int) (objParams.x + 0.5);
    float t = max(0.0, -dot(p0, dir) - rb);           // start where the chord enters the bound
    for (int i = 0; i < 40; ++i)
    {
        if (t > len) return 2.0;
        float d = ObjSdf(ObjToLocal(p0 + dir * t, objParams), s, shape);
        if (d < 1e-3 * s) return t / len;
        t += d;
    }
    return 2.0;
}

// How much light reaches surface point `hp` (relative to the OBJECT centre, world
// axes) from direction `toLight` (unit, world). Returns 0 (fully shadowed) .. 1.
//   * Self-shadowing: a shadow segment from just off the surface, long enough to clear
//     the object's bound, tested against the object itself (mesh or SDF).
//   * The hole: a straight light path that passes within the photon-capture impact
//     parameter b_c = 3 sqrt(3) M ~ 5.2 M of the hole, on the way, never arrives.
//   * The disk: where that path crosses the equatorial plane inside the disk it is
//     dimmed by the gas there (same density field that renders the disk).
// APPROXIMATION: light travels in straight lines here. Near the hole it does not; but a
// solid object can only exist many M out, where the bending of its illumination is a
// second-order effect next to having no shadows at all.
float ObjLightVisibility(float3 hp, float3 n, float3 toLight, float3 objCentreBH, float s,
                         float4 objParams, float M, bool diskOn, float diskInner, float diskOuter,
                         float4 diskLook, float4 diskLook2, float maxDist)
{
    float3 o = hp + n * (4e-3 * s);
    ObjHit sh = ObjTraceChordAny(o, o + toLight * min(4.0 * s, maxDist), s, objParams);
    if (sh.t <= 1.0) return 0.0;

    float3 oBH = o + objCentreBH;                       // relative to the hole
    float  tca = -dot(oBH, toLight);                     // parameter of closest approach to the hole
    float  vis = 1.0;
    if (tca > 0.0 && tca < maxDist)
    {
        float3 pc = oBH + toLight * tca;
        float  b  = length(pc);
        vis *= smoothstep(5.0 * M, 5.6 * M, b);          // soft edge ~ the shadow's blur
    }
    if (diskOn && abs(toLight.z) > 1e-4)
    {
        float tz = -oBH.z / toLight.z;                   // crossing of the plane z = 0
        if (tz > 0.0 && tz < maxDist)
        {
            float3 pz = oBH + toLight * tz;
            float  rz = length(pz.xy);
            if (rz >= diskInner && rz <= diskOuter)
            {
                float dens = DiskDensity(pz.x, pz.y, rz, diskInner, diskOuter, diskLook, diskLook2);
                vis *= 1.0 - DiskOpacity(dens, rz, diskOuter, diskLook.w);
            }
        }
    }
    return vis;
}

// World-space outward normal at a surface point (relative to the object centre).
float3 ObjNormal(float3 p, float s, float4 objParams)
{
    int shape = (int) (objParams.x + 0.5);
    float3 q = ObjToLocal(p, objParams);
    float  e = 2e-3 * s;
    float3 n = float3(
        ObjSdf(q + float3(e, 0, 0), s, shape) - ObjSdf(q - float3(e, 0, 0), s, shape),
        ObjSdf(q + float3(0, e, 0), s, shape) - ObjSdf(q - float3(0, e, 0), s, shape),
        ObjSdf(q + float3(0, 0, e), s, shape) - ObjSdf(q - float3(0, 0, e), s, shape));
    return ObjToWorldDir(normalize(n + float3(1e-9, 0, 0)), objParams);
}

// Lit colour of the surface. hitBH = hit point relative to the HOLE, n = world normal.
//   * Sun: a Lambert surface facing the sun returns the sun's hue at about scene
//     white. (Deliberately NOT tied to the sun disc's display radiance: that slider is
//     an exposure choice compressed by ~6 orders of magnitude, and using it would make
//     every sunlit object black.)
//   * Disk: the accretion disk is by far the brightest thing nearby; treated as a warm
//     light at the hole with inverse-square falloff (light bending and the hole's own
//     shadow on the object are ignored).
//   * A little ambient so the night side is not a hole in the image.
float3 ShadeObject(float3 hitBH, float3 n, float3 viewDir, float3 albedo,
                   float4 sunDirSize, float4 sunColor, float diskEmission, float g,
                   float sunVis, float diskVis)
{
    if (dot(n, viewDir) > 0.0) n = -n;                 // face the viewer (thin / inside cases)
    float3 c = albedo * 0.012;

    if (sunDirSize.w > 0.0)
    {
        float3 hue = sunColor.rgb / max(Rec709Luminance(sunColor.rgb), 1e-4);
        c += albedo * hue * (1.1 * saturate(dot(n, sunDirSize.xyz)) * sunVis);
    }

    float  d2 = max(dot(hitBH, hitBH), 1.0);
    float3 toHole = -hitBH / sqrt(d2);
    float3 diskHue = float3(1.0, 0.72, 0.42);
    c += albedo * diskHue * (0.10 * diskEmission * (900.0 / d2) * saturate(dot(n, toHole)) * diskVis);

    float g4 = g * g * g * g;
    return c * g4;
}

#endif // BLACKHOLE_SCENE_OBJECT_HLSL
