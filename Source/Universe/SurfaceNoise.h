#pragma once

#include "Universe/ObjectId.h"
#include <glm/gtc/noise.hpp>

namespace bhr::universe {

inline DVec3 SurfaceOffset(ObjectId id)
{
    return DVec3(id.value & 255, (id.value >> 8) & 255, (id.value >> 16) & 255);
}

// The octave recurrence is part of the terrain cache format.
template<class Kernel>
inline double AccumulateNoise(DVec3 p, int octaves, Kernel kernel, double frequency = 2.07,
                              double gain = 0.54, DVec3 shift = DVec3(13, 5, 9))
{
    double value = 0, weight = 0.65;
    for (int i = 0; i < octaves; ++i)
    {
        value += weight * kernel(glm::vec3(p));
        p = p * frequency + shift;
        weight *= gain;
    }
    return value;
}

inline double SurfaceNoise(DVec3 p, int octaves, double frequency = 2.07,
                           double gain = 0.54, DVec3 shift = DVec3(13, 5, 9))
{
    return AccumulateNoise(p,octaves,[](glm::vec3 v){ return glm::simplex(v); },frequency,gain,shift);
}

} // namespace bhr::universe
