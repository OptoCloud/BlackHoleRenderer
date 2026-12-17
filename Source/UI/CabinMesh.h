#pragma once
#include "Utils/Math.h"
#include <vector>

namespace bhr {

struct CabinVertex
{
    Vec3 position;
    Vec3 normal;
    Vec4 finish; // linear paint and material index
};

std::vector<CabinVertex> BuildCabinMesh();

} // namespace bhr
