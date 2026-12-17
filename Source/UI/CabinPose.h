#pragma once
#include "Utils/Math.h"

namespace bhr {

// Cabin space is right, down, forward. One unit is 1/800 metre.
struct CabinPose
{
    Vec4 eye{};      // xyz displacement, w drive phase (negative when idle)
    Vec4 controls{}; // velocity dial, thrust dial, throttle and drive load
    Vec4 light{};
    bool visible = false;

    // Project a marking on a panel defined at the neutral eye.
    Vec2 Project(float x, float y, float z) const
    {
        return Vec2(.5f) + (Vec2(x-800,y-450)*z-Vec2(eye)*800.f) /
            ((z-eye.z)*Vec2(1600,900));
    }
};

} // namespace bhr
