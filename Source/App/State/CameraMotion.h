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

// True when viewProj differs from the last frame's (summed absolute difference of the
// matrix entries above 1e-5) and on the first call after havePrev was cleared; remembers it
// only then, so a slow drift adds up against the last view that moved.
[[nodiscard]] bool CameraMoved(CameraMotion& m, const Mat4& viewProj);

} // namespace bhr
