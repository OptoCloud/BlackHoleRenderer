// App/State/ModeState: which renderer draws the frame, and the full-render quality.

#include "App/State/ModeState.h"

#include <gtest/gtest.h>

using namespace bhr;

namespace {

struct ModeCase
{
    const char* what;
    RenderMode  renderMode;
    bool        quickFull, idleRefine, farCull;
    bool        vr, studio, job;
    int         farTier;
    double      restedS;     // now - lastChangeTime
    RenderMode  expect;
};

} // namespace

TEST(ModeState, EffectiveModeTable)
{
    using RM = RenderMode;
    const ModeCase cases[] = {
        // what                          mode             quick  idle   cull   vr     studio job    tier rest  expect
        {"preview at rest, no refine",   RM::Progressive, false, false, true,  false, false, false, 0,   9.0, RM::Progressive},
        {"explicit full wins",           RM::Full,        false, false, true,  true,  false, false, 2,   0.0, RM::Full},
        {"explicit sky only wins",       RM::SkyOnly,     true,  false, true,  false, false, false, 0,   0.0, RM::SkyOnly},
        {"quick render",                 RM::Progressive, true,  false, true,  false, false, false, 0,   0.0, RM::Full},
        {"quick render, not in VR",      RM::Progressive, true,  false, true,  true,  false, false, 0,   0.0, RM::Progressive},
        {"quick render, not in studio",  RM::Progressive, true,  false, true,  false, true,  false, 0,   0.0, RM::Progressive},
        {"far: sky only",                RM::Progressive, false, false, true,  false, false, false, 1,   0.0, RM::SkyOnly},
        {"unloaded: sky only",           RM::Progressive, true,  false, true,  false, false, false, 2,   0.0, RM::SkyOnly},
        {"far, culling off",             RM::Progressive, false, false, false, false, false, false, 2,   0.0, RM::Progressive},
        {"far, but a job traces",        RM::Progressive, true,  false, true,  false, false, true,  2,   0.0, RM::Full},
        {"far, in VR stays preview",     RM::Progressive, false, false, true,  true,  false, false, 2,   0.0, RM::Progressive},
        {"idle refine, rested",          RM::Progressive, false, true,  true,  false, false, false, 0,   2.0, RM::Full},
        {"idle refine, not yet",         RM::Progressive, false, true,  true,  false, false, false, 0,   1.9, RM::Progressive},
    };
    for (const ModeCase& c : cases)
    {
        ModeState m;
        m.renderMode      = c.renderMode;
        m.quickFull       = c.quickFull;
        m.idleRefine      = c.idleRefine;
        m.idleRefineDelay = 2.0f;
        m.farCull         = c.farCull;
        m.lastChangeTime  = 100.0;
        ModeInputs in;
        in.vrActive  = c.vr;
        in.inStudio  = c.studio;
        in.jobActive = c.job;
        in.farTier   = c.farTier;
        in.now       = 100.0 + c.restedS;
        EXPECT_EQ(EffectiveMode(m, in), c.expect) << c.what;
    }
}

TEST(ModeState, EffectiveQuality)
{
    ModeState m;
    m.quickQuality = FullQuality::Draft;
    m.fullQuality  = FullQuality::Final;
    m.renderMode   = RenderMode::Progressive;
    EXPECT_EQ(EffectiveQuality(m, false), FullQuality::Draft);   // quick render of the live view
    EXPECT_EQ(EffectiveQuality(m, true),  FullQuality::Final);   // a job uses the full-render quality
    m.renderMode = RenderMode::Full;
    EXPECT_EQ(EffectiveQuality(m, false), FullQuality::Final);   // render mode
}
