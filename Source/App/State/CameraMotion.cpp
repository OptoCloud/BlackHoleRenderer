#include "App/State/CameraMotion.h"

#include <cmath>

namespace bhr {

bool CameraMoved(CameraMotion& m, const Mat4& viewProj)
{
    if (!m.havePrev)
    {
        m.havePrev     = true;
        m.prevViewProj = viewProj;
        return true;
    }
    float diff = 0.f;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            diff += std::abs(m.prevViewProj[c][r] - viewProj[c][r]);
    m.prevViewProj = viewProj;
    return diff > 1e-5f;
}

} // namespace bhr
