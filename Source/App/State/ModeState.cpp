#include "App/State/ModeState.h"

namespace bhr {

RenderMode EffectiveMode(const ModeState& m, const ModeInputs& in)
{
    if (m.renderMode != RenderMode::Progressive)
        return m.renderMode;
    if (in.vrActive || in.inStudio)
        return RenderMode::Progressive;
    // Too far for the body to change the picture: the sky-only pass (it computes the physical
    // starfield per ray itself, and reads the baked cubemap otherwise).
    if (m.farCull && in.farTier > 0 && !in.jobActive)
        return RenderMode::SkyOnly;
    if (m.quickFull)
        return RenderMode::Full;
    if (m.idleRefine && in.now - m.lastChangeTime >= static_cast<double>(m.idleRefineDelay))
        return RenderMode::Full;
    return RenderMode::Progressive;
}

FullQuality EffectiveQuality(const ModeState& m, bool jobActive)
{
    if (!jobActive && m.renderMode == RenderMode::Progressive)
        return m.quickQuality;
    return m.fullQuality;
}

} // namespace bhr
