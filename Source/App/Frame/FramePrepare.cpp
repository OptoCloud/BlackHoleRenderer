// The frame's steps between posing the camera and recording the trace (App/Frame/FramePrepare.h).

#include "App/Frame/FramePrepare.h"
#include "App/FrameView.h"
#include "App/NearStarStream.h"
#include "App/State/JobRunner.h"
#include "App/State/LiveView.h"
#include "App/State/ModeState.h"
#include "App/State/Scene.h"
#include "Trace/TracedBodyGpu.h"
#include "Trace/TileRenderer.h"
#include "Renderer/Renderer.h"
#include "Universe/Generator.h"
#include "Utils/Env.h"
#include "Utils/Log.h"

namespace bhr {

void UpdateUniverseNav(Scene& scene, BlackHoleParams& bp, NearStarStream& nearStars, bool nearStarsOn)
{
    SyncNav(scene, bp);
    bp.starfieldObserverPc = scene.nav.HoleRelative() / scene.nav.UnitsPerPc();

    // The generated stars around the camera replace the starfield's own inside their radius.
    bp.starfieldNearAddress = 0;
    bp.starfieldNearRadiusPc = 0.0f;
    bp.starfieldNearBins = 0;
    bp.starfieldNearShiftPc = DVec3(0.0);
    bp.starfieldNearDriftRad = 0.0;
    if (bp.skyProcedural && nearStars.Ready() && nearStarsOn)
    {
        double radius = 0.0;
        DVec3  shift(0.0);
        double drift = 0.0;
        static const universe::Galaxy mw = universe::MilkyWay();   // constant: built once
        const uint64_t addr = nearStars.Update(mw, scene.nav.GalaxyModelPositionPc(),
                                                 scene.nav.GalaxyToTierMatrix(), radius, shift, drift);
        static const bool nearDebug = EnvFlag("BHR_NEAR_DEBUG");
        if (nearDebug)
        {
            static bool once = false;       // one line per run, not one per frame
            if (!once && nearStars.LastCount() > 0)
            {
                once = true;
                const DVec3 cm = scene.nav.GalaxyModelPositionPc();
                LOG_INFO("near stars: camera model pc ({:.9g} {:.9g} {:.9g}), {} stars within {} pc, nearest {:.4g} pc",
                         cm.x, cm.y, cm.z, nearStars.LastCount(), radius, nearStars.NearestPc());
            }
        }
        if (addr != 0 && radius > 0.0)
        {
            bp.starfieldNearAddress  = addr;
            bp.starfieldNearRadiusPc = static_cast<float>(radius);
            bp.starfieldNearBins     = universe::kNearStarBins;
            bp.starfieldNearShiftPc  = shift;
            bp.starfieldNearDriftRad = drift;
        }
    }
}

// When auto-mode flips from Progressive -> Full (or vice versa), invalidate the sparse
// accumulator so the next progressive pass doesn't show stale temporal history from a
// different path.
void ApplyModeChange(const ModeChangeCtx& c, const FrameView& view)
{
    const RenderMode effective = view.effective;
    if (effective != c.mode.lastEffectiveMode)
    {
        c.live.hold.fullFrames = 0;
        c.live.skyOnlyDrawn = false;
        c.live.sparse.Invalidate();
        if (effective == RenderMode::Full)
        {
            c.tile.Restart();   // begin the trace under the picture that was on screen
            const VkExtent2D pe = c.live.sparse.GetActiveExtent();
            const VkExtent2D se = c.renderer.GetRenderExtent();
            if (c.mode.lastEffectiveMode == RenderMode::Progressive && !view.cameraMoved)
                c.tile.SeedFromImage(c.renderer.GetStorageImage(), pe.width == se.width ? se.width : 0u,
                                     pe.height == se.height ? se.height : 0u);
        }
        c.mode.lastEffectiveMode = effective;
    }
    // Any camera movement restarts the full render.
    if (effective == RenderMode::Full && view.cameraMoved)
        c.tile.Restart();
}

bool PrepareTrace(const PrepareCtx& c, const BlackHoleParams& body, RenderMode effective)
{
    // Detect black-hole parameter edits (from the UI last frame) and restart the render,
    // so the change is not half-applied across the swept frame.
    const bool bhChanged = Edited(c.bhEdits, SceneChangeKey(ToGpu(body)));
    if (bhChanged)
    {
        c.preview.Invalidate();
        c.tile.Restart();
    }

    // A quality change restarts the full render.
    const FullQuality quality = EffectiveQuality(c.mode, c.jobs.Active());
    if (quality != c.mode.lastQuality)
    {
        c.mode.lastQuality = quality;
        if (effective == RenderMode::Full)
            c.tile.Restart();
    }
    const bool draft = (effective == RenderMode::Full) && quality == FullQuality::Draft;
    c.tile.SetSsaaOverride(draft ? 1 : 0);

    // Per-submission trace budget and composite suppression.
    c.tile.SetFrameBudgetMs(c.jobs.TraceBudgetMs());
    c.tile.SetSuppressCompositeWhileTracing(c.jobs.Active());

    // Every BH-capable mode uploads the (possibly edited) parameters. The draft override
    // goes into the uploaded copy only, never into the UI params (that would trip the
    // change detection above).
    // (The sky-only pass reads them for the physical starfield.)
    if (effective != RenderMode::SkyOnly || body.skyProcedural)
    {
        BlackHoleParams up = body;
        if (draft)
            up.ssaaSamples = 1;
        c.bodyGpu.Record(c.renderer.GetCurrentCmd(), up);
    }
    return bhChanged;
}

} // namespace bhr
