// App/FrameView (BuildView), the pure decisions the frame steps take (WantTracerUnloaded,
// JobThrottleSleepMs, JobRunner::TraceBudgetMs) and SyncNav (App/State/Scene.h).

#include "App/FrameView.h"
#include "App/State/CameraMotion.h"
#include "App/State/JobRunner.h"
#include "App/State/Scene.h"
#include "Universe/Units.h"
#include "View/Camera.h"

#include <gtest/gtest.h>

#include <cmath>

using namespace bhr;

namespace {

struct ViewFixture
{
    Camera          camera;
    CameraMotion    motion;
    ModeState       mode;
    FarTierState    farTier;
    BlackHoleParams body;

    ViewFixture() { camera.SetLook(DVec3(0.0, -30.0, 2.0), 1.5707963267948966, 0.0, 0.0); }
    FrameView Build(double wallNow, uint32_t w = 320, uint32_t h = 180)
    {
        ViewInputs in;
        in.width = w;
        in.height = h;
        in.clockNow = 1.0;
        in.wallNow = wallNow;
        return BuildView({camera, motion, mode, farTier}, body, in);
    }
};

} // namespace

TEST(FrameView, FirstFrameMovesThenRests)
{
    ViewFixture f;
    f.mode.quickFull = true;
    const FrameView a = f.Build(10.0);
    EXPECT_TRUE(a.cameraMoved);
    EXPECT_FALSE(f.mode.quickFull);              // a move drops a quick render
    EXPECT_DOUBLE_EQ(f.mode.lastChangeTime, 10.0);
    EXPECT_EQ(a.width, 320u);
    EXPECT_EQ(a.height, 180u);
    EXPECT_DOUBLE_EQ(a.aspect, 320.0 / 180.0);

    f.mode.quickFull = true;
    const FrameView b = f.Build(11.0);
    EXPECT_FALSE(b.cameraMoved);
    EXPECT_TRUE(f.mode.quickFull);
    EXPECT_DOUBLE_EQ(f.mode.lastChangeTime, 10.0);
    EXPECT_EQ(b.effective, RenderMode::Full);    // the quick render goes on
}

TEST(FrameView, RelativePositionAndTierFollowTheBody)
{
    ViewFixture f;
    f.body.center = DVec3(5.0, 0.0, 0.0);       // not at the origin
    const FrameView v = f.Build(0.0);
    const DVec3 expect = f.body.center - f.camera.GetWorldPosition();
    EXPECT_EQ(v.relPos, expect);
    EXPECT_EQ(v.farTier.tier, 0);                // 30 M away: traced
    EXPECT_EQ(f.farTier.tier, v.farTier.tier);
    EXPECT_EQ(v.effective, RenderMode::Progressive);

    f.camera.SetLook(f.body.center + DVec3(0.0, -1.0e12, 0.0), 1.5707963267948966, 0.0, 0.0);
    const FrameView far = f.Build(1.0);
    EXPECT_TRUE(far.cameraMoved);
    EXPECT_GE(far.farTier.tier, 1);
    EXPECT_EQ(far.effective, RenderMode::SkyOnly);

    f.mode.farCull = false;                      // culling off: traced whatever the distance
    EXPECT_EQ(f.Build(2.0).effective, RenderMode::Progressive);
}

TEST(FrameView, ModeInputsReachEffectiveMode)
{
    ViewFixture f;
    f.mode.quickFull = true;
    ViewInputs in;
    in.width = 64;
    in.height = 64;
    in.mode.vrActive = true;                     // a headset frame: always the preview
    in.paused = true;
    in.headless = true;
    const FrameView v = BuildView({f.camera, f.motion, f.mode, f.farTier}, f.body, in);
    EXPECT_EQ(v.effective, RenderMode::Progressive);
    EXPECT_TRUE(v.paused);
    EXPECT_TRUE(v.headless);
    EXPECT_FALSE(v.vrActive);
}

TEST(FrameSteps, TracerUnloadedOnlyForTheFarTier)
{
    EXPECT_TRUE(WantTracerUnloaded(RenderMode::SkyOnly, RenderMode::Progressive, 2));
    EXPECT_FALSE(WantTracerUnloaded(RenderMode::SkyOnly, RenderMode::Progressive, 1));   // sky only, still loaded
    EXPECT_FALSE(WantTracerUnloaded(RenderMode::SkyOnly, RenderMode::SkyOnly, 2));       // the user's choice
    EXPECT_FALSE(WantTracerUnloaded(RenderMode::Progressive, RenderMode::Progressive, 2));
}

TEST(FrameSteps, JobTraceBudget)
{
    JobRunner j;
    EXPECT_DOUBLE_EQ(j.TraceBudgetMs(), j.liveBudgetMs);
    j.job.kind = RenderJob::Kind::Still;
    EXPECT_TRUE(j.Active());
    EXPECT_DOUBLE_EQ(j.TraceBudgetMs(), j.jobBudgetMs);
    j.job.headless = true;
    EXPECT_DOUBLE_EQ(j.TraceBudgetMs(), j.headlessBudgetMs);
}

TEST(FrameSteps, ThrottleHoldsTheDutyCycle)
{
    // Full duty: never idle.
    EXPECT_EQ(JobThrottleSleepMs(1.0, 10.0, 10.0, 500.0, 0.0), 0.0);
    // Half duty: 400 ms of GPU since the start plus a 100 ms frame in flight need 1000 ms of
    // wall time; 700 ms have passed, so 300 ms of idle.
    EXPECT_DOUBLE_EQ(JobThrottleSleepMs(0.5, 100.0, 150.0, 400.0, 700.0), 300.0);
    // The in-flight frame counts at the smaller of the measured average and the prediction.
    EXPECT_DOUBLE_EQ(JobThrottleSleepMs(0.5, 100.0, 50.0, 400.0, 700.0), 200.0);
    // No measurement yet: the prediction.
    EXPECT_DOUBLE_EQ(JobThrottleSleepMs(0.5, 0.0, 50.0, 400.0, 700.0), 200.0);
    // Ahead of the duty: no idle; the idle is capped at 2 s; the duty is clamped to 5 %.
    EXPECT_LE(JobThrottleSleepMs(0.5, 10.0, 10.0, 100.0, 1000.0), 0.0);
    EXPECT_DOUBLE_EQ(JobThrottleSleepMs(0.1, 10.0, 10.0, 1000.0, 0.0), 2000.0);
    EXPECT_DOUBLE_EQ(JobThrottleSleepMs(0.0, 0.0, 0.0, 10.0, 0.0), 200.0);
}

TEST(SceneNav, SyncNavConfiguresOnceAndFollowsTheCamera)
{
    Scene s;
    BlackHoleParams& body = s.HomeHole();
    body.center = DVec3(3.0, -2.0, 1.0);
    s.camera.SetLook(body.center + DVec3(0.0, -40.0, 5.0), 0.0, 0.0, 0.0);
    SyncNav(s, body);
    const double mpu = units::MetresPerM(body.bhLog10SolarMass) / body.mass;
    EXPECT_EQ(s.navScale, mpu);
    const DVec3 rel = s.nav.HoleRelative();
    EXPECT_NEAR(rel.x, 0.0, 1e-9);
    EXPECT_NEAR(rel.y, -40.0, 1e-9);
    EXPECT_NEAR(rel.z, 5.0, 1e-9);

    // Something else moves the camera: the nav follows, the scale stays.
    s.camera.SetPosition(body.center + DVec3(100.0, 0.0, 0.0));
    SyncNav(s, body);
    EXPECT_EQ(s.navScale, mpu);
    EXPECT_NEAR(s.nav.HoleRelative().x, 100.0, 1e-9);

    // A new mass scale re-configures it.
    body.mass = 2.0;
    SyncNav(s, body);
    EXPECT_EQ(s.navScale, units::MetresPerM(body.bhLog10SolarMass) / 2.0);
}

// A screenshot of the full render exports its linear HDR image, not the tone-mapped composite
// on the display image; a shown post chain and the other views export what is on screen.
TEST(FrameView, ShownViewExportsTheFullRenderLinear)
{
    EXPECT_EQ(ShownViewImage(false, RenderMode::Full, true),         ShownImage::FullRenderHdr);
    EXPECT_EQ(ShownViewImage(true,  RenderMode::Full, true),         ShownImage::PostChain);
    EXPECT_EQ(ShownViewImage(false, RenderMode::Full, false),        ShownImage::Display);
    EXPECT_EQ(ShownViewImage(false, RenderMode::Progressive, true),  ShownImage::Display);
    EXPECT_EQ(ShownViewImage(false, RenderMode::SkyOnly, true),      ShownImage::Display);
    EXPECT_EQ(ShownViewImage(true,  RenderMode::Progressive, true),  ShownImage::PostChain);
}
