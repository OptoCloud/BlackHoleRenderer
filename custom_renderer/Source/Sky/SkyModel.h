#pragma once

// Sky/SkyModel.h - host C++ view of the procedural galaxy sky. The model itself is
// Shaders/FlatSpace/SkyModel.hlsli, a single source written in the common subset of
// HLSL and glm-flavoured C++; this header supplies the few HLSL names glm lacks and
// includes it, so the CPU sky, the star catalog's dust attenuation and the GPU
// cubemap all run literally the same code (see the rules at the top of that file).

#include "Utils/Math.h"

#include <cmath>
#include <cstdint>

namespace bhr::sky::model {

using namespace glm;

using float3 = glm::vec3;
using float4 = glm::vec4;

inline float  frac(float x)                                { return x - std::floor(x); }
inline float  saturate(float x)                            { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
inline float  lerp(float a, float b, float t)              { return a + (b - a) * t; }
inline float3 lerp(const float3& a, const float3& b, float t) { return a + (b - a) * t; }

#define SKY_FN inline
#include "../../Shaders/FlatSpace/SkyModel.hlsli"
#undef SKY_FN

} // namespace bhr::sky::model
