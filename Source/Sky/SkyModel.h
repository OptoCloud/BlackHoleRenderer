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

// The glm names the model calls, next to the C library's overloads of the same names: the
// overload sets a `using namespace glm` gave, without pulling all of glm into the namespace.
using glm::abs;   using ::abs;
using glm::asin;  using ::asin;
using glm::cos;   using ::cos;
using glm::exp;   using ::exp;
using glm::floor; using ::floor;
using glm::sin;   using ::sin;
using glm::sqrt;  using ::sqrt;
using glm::clamp;
using glm::cross;
using glm::dot;
using glm::length;
using glm::max;
using glm::min;
using glm::normalize;
using glm::smoothstep;
using glm::uint;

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
