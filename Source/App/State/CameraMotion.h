#pragma once

// App/State/CameraMotion.h - the view the last traced frame was made from, so the next one
// knows whether the camera moved (and the trace restarts). Knows nothing about what is in
// the scene.

#include "Utils/Math.h"

namespace bhr {

struct CameraMotion
{
    Mat4 prevViewProj{1.0f};
    bool havePrev = false;
};

} // namespace bhr
