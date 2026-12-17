#pragma once

#include "Universe/SurfaceNoise.h"

namespace bhr::universe::detail {

struct NoiseFields
{
    DVec3 warp, indent;
    double ridge, folds, broken, relief;
};

// Braced initialization fixes the order in which the batch is packed.
template<class Evaluate>
NoiseFields EvaluateFields(DVec3 p, Evaluate noise)
{
    return {{noise(p,4),noise(p+8.,4),noise(p-21.,4)},
            {noise(p*4.,5),noise(p*4.+37.,5),noise(p*4.-61.,5)},
            noise(p*13.,7),noise(p*8.,5),noise(p*1.6,3),noise(p,8)};
}

NoiseFields ContinentalNoise(DVec3 p);
const char* TerrainTarget();

} // namespace bhr::universe::detail
