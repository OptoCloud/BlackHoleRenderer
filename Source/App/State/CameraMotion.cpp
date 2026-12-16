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
    // Remember the view only when it counts as moved: a drift below the threshold per frame
    // adds up against the last view that was traced, or a held picture would never wake.
    if (diff <= 1e-5f)
        return false;
    m.prevViewProj = viewProj;
    return true;
}

} // namespace bhr
