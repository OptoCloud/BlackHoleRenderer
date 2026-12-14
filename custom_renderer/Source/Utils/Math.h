#pragma once

#include "Utils/GpuQualifiers.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace bhr {

using Vec2  = glm::vec2;
using Vec3  = glm::vec3;
using Vec4  = glm::vec4;
using Mat3  = glm::mat3;
using Mat4  = glm::mat4;
using Quat  = glm::quat;

using DVec3 = glm::dvec3;
using DVec4 = glm::dvec4;
using DMat4 = glm::dmat4;
using DQuat = glm::dquat;

// Precision-generic vector/matrix aliases for the templated geodesic math
// (Physics/*: the CPU reference integrator, tests and particle backends).
// T = double for FP64, float where low accuracy is acceptable. DVec3 == TVec3<double>, Vec3 == TVec3<float>.
template<class T> using TVec3 = glm::vec<3, T>;
template<class T> using TVec4 = glm::vec<4, T>;
template<class T> using TMat4 = glm::mat<4, 4, T>;

constexpr double PI = 3.14159265358979323846;
constexpr double TWO_PI = 2.0 * PI;

// Blackbody temperature (Kelvin) to linear sRGB color.
// Uses Tanner Helland's approximation fit to CIE 1964 10-degree CMFs.
// Valid range: ~1000K - 40000K. Naturally white at ~6500K.
BHR_HD inline Vec3 BlackbodyToRGB(float kelvin)
{
    float t = kelvin / 100.f;
    float r, g, b;

    if (t <= 66.f) {
        r = 1.f;
        g = (99.4708025861f * std::log(t) - 161.1195681661f) / 255.f;
    } else {
        r = 329.698727446f * std::pow(t - 60.f, -0.1332047592f) / 255.f;
        g = 288.1221695283f * std::pow(t - 60.f, -0.0755148492f) / 255.f;
    }

    if (t >= 66.f)
        b = 1.f;
    else if (t <= 19.f)
        b = 0.f;
    else
        b = (138.5177312231f * std::log(t - 10.f) - 305.0447927307f) / 255.f;

    return Vec3(glm::clamp(r, 0.f, 1.f),
                glm::clamp(g, 0.f, 1.f),
                glm::clamp(b, 0.f, 1.f));
}

} // namespace bhr
