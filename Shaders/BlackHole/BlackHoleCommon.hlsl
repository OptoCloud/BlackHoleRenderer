// BlackHole/BlackHoleCommon.hlsl - GPU layout for a single black hole.
//
// Must stay in sync with Source/BlackHole/BlackHoleParams.h (GpuBlackHole).

#ifndef BLACKHOLE_COMMON_HLSL
#define BLACKHOLE_COMMON_HLSL

struct GpuBlackHole
{
    float4 centerMass;        // xyz = center, w = mass M
    float4 spinAndRadii;      // x = a, y = r_horizon, z = r_influence, w = r_isco
    float4 diskParams;        // x = enabled, y = inner, z = outer, w = disk debug view (0 normal, 1 g map, 2 relativity off)
    float4 integratorParams;  // x = stepSize, y = maxSteps, z = sub-pixel samples, w = procedural sky (> 0.5)
    float4 diskLook;          // x = peak temperature (K), y = emission scale, z = pattern contrast, w = opacity scale
    float4 diskLook2;         // x = shear winding, y = ring gap depth, z = photon ring gain, w = volume H/r (0 = sheet)
    float4 skyLook;           // x = star gain, y = glow gain, z = dust gain, w = nebula/galaxy gain
    float4 sunDirSize;        // xyz = unit direction to the sun, w = angular radius (rad); w <= 0 = no sun
    float4 sunColor;          // rgb = disc-centre radiance (linear)
    float4 starPosRadius;     // xyz = companion star position relative to the hole, w = radius (<= 0 = off)
    float4 starColor;         // rgb = disc-centre radiance
    float4 objPosSize;        // xyz = scene object position relative to the hole, w = half-size (<= 0 = off)
    float4 objParams;         // x = shape (0 sphere, 1 box, 2 torus, 3 capsule), y = spin rad, z = tilt rad
    float4 objColor;          // rgb = albedo
    float4 diskLook3;         // x = volume plasma scattering 0..1 (DiskVolume.hlsl), y = camera hover 0..1 (TetradKS ObserverKS),
                              // z = camera velocity blend 0..1 (TetradKS CameraObserverKS; 0 when no camVel),
                              // w = sky Doppler strength 0..1 (SkyLookup.hlsl SkyDopplerKS)
    float4 camVel;            // camera 4-velocity u^mu (t, x, y, z), contravariant KS, hole-relative; x <= 0 = none
    float4 starfield0;        // physical starfield (FlatSpace/Starfield.hlsli): x = pc per world unit,
                              // y = brightness gain, z = seed, w > 0.5 = on (replaces the procedural sky)
    float4 starfield1;        // x = dust gain, y = glow gain, z = reach (cells), w = visibility limit
                              // sqrt(gain / eps) (Starfield.hlsli), 0 = none
    float4 starfieldOrigin;   // xyz = the hole's position in the field (pc), w = unused
    float4 starfieldNear;     // generated stars near the camera (Universe/NearStars.h): x = radius pc (0 = off),
                              // y = bins per cube face side, z/w = low/high 32 bits of the buffer address
    float4 starfieldNearShift; // xyz = the observer's displacement from where the near stars were built (pc), w = bound of the drift of any star's direction (rad)
};

// Accessors.
float3 BH_Center(GpuBlackHole bh)       { return bh.centerMass.xyz; }
float  BH_Mass(GpuBlackHole bh)         { return bh.centerMass.w; }
float  BH_Spin(GpuBlackHole bh)         { return bh.spinAndRadii.x; }
float  BH_HorizonRadius(GpuBlackHole bh) { return bh.spinAndRadii.y; }
float  BH_InfluenceRadius(GpuBlackHole bh) { return bh.spinAndRadii.z; }
float  BH_StepSize(GpuBlackHole bh)     { return bh.integratorParams.x; }
int    BH_MaxSteps(GpuBlackHole bh)     { return (int) bh.integratorParams.y; }
int    BH_SsaaSamples(GpuBlackHole bh)  { return max(1, (int) bh.integratorParams.z); }
// Sky source: 0 = sample the cubemap (loaded file or baked), 1 = evaluate the
// procedural sky per ray (FlatSpace/SkyModel.hlsli). Rides in the spare .w.
bool   BH_SkyProcedural(GpuBlackHole bh) { return bh.integratorParams.w > 0.5; }
bool   BH_DiskEnabled(GpuBlackHole bh)  { return abs(bh.diskParams.x) > 0.5; }
// Orbit direction rides in the sign of the enable flag: +1 counterclockwise about +Z, -1 clockwise.
float  BH_DiskDirection(GpuBlackHole bh) { return bh.diskParams.x < 0.0 ? -1.0 : 1.0; }
float  BH_DiskInner(GpuBlackHole bh)    { return bh.diskParams.y; }
float  BH_DiskOuter(GpuBlackHole bh)    { return bh.diskParams.z; }
int    BH_DiskDebug(GpuBlackHole bh)    { return (int) bh.diskParams.w; }   // 0 normal, 1 g map, 2 relativity off

#endif // BLACKHOLE_COMMON_HLSL
