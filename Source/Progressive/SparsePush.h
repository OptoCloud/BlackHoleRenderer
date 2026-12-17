#pragma once

// Progressive/SparsePush.h - the push-constant blocks of the sparse renderer's passes, byte for
// byte as the shaders declare them (Shaders/Progressive/*.hlsl).

#include <cstdint>

namespace bhr {

struct PushGenerate
{
    uint32_t width;
    uint32_t height;
    uint32_t frameIndex;
    float    density;
    uint32_t resetAccum;
    uint32_t maxSamples;
    float    weakFieldB;
    float    nearDensity;
    uint32_t maskWidth;     // hidden-area mask (0 = none)
    uint32_t maskHeight;
    float    fovInnerDeg;   // density falloff off the view axis (Foveation.hlsli)
    float    fovWidthDeg;
    float    fovEdge;       // density factor at the edge; >= 1 = off
    float    fovAxisX;      // the view axis, world space, unit
    float    fovAxisY;
    float    fovAxisZ;
    float    cullPt;        // redshift cull threshold on p_t (BlackHole/RedshiftCull.h); <= 0 = off
};
static_assert(sizeof(PushGenerate) == 68, "PushGenerate must match the shader's push block");

struct PushFixup
{
    uint32_t workgroupSize;
    uint32_t maxSamples;
};
static_assert(sizeof(PushFixup) == 8, "PushFixup must match the shader's push block");

struct PushTransport
{
    uint32_t width;
    uint32_t height;
    uint32_t maxSamples;
    uint32_t pad3;
    float    jitterX;
    float    jitterY;
    uint32_t pad1;
    uint32_t previewSteps;
    uint32_t frameIndex;
    uint32_t pad0;
};
static_assert(sizeof(PushTransport) == 40, "PushTransport must match the shader's push block");

struct PushReconstruct
{
    uint32_t width;
    uint32_t height;
};
static_assert(sizeof(PushReconstruct) == 8, "PushReconstruct must match the shader's push block");

} // namespace bhr
