// The frame's trace and its GPU grade by effective mode (App/Frame/FrameRecord.h).

#include "App/Frame/FrameRecord.h"
#include "App/FrameView.h"
#include "App/State/LiveView.h"
#include "App/State/PreviewHold.h"
#include "App/State/PostState.h"
#include "Trace/TileRenderer.h"
#include "Renderer/Renderer.h"

#include <algorithm>

namespace bhr {

namespace {

// Far tier: the hole is unresolved but still lenses the stars beside it (UpdateSkyLens).
bool RecordSkyOnly(const RecordCtx& c, const FrameView& view)
{
    // UpdateSkyLens re-measures the lensed point only when its inputs moved, so it is the
    // one thing that can change the picture with the camera still.
    if (view.cameraMoved || view.paramsChanged || !c.live.skyOnlyDrawn)
    {
        c.live.skyPass.Dispatch(c.renderer, view.cam);
        c.live.skyOnlyDrawn = true;
        return true;
    }
    return false;
}

bool RecordPreview(const RecordCtx& c, const FrameView& view, uint64_t frameNo)
{
    LiveView& live = c.live;
    const VkCommandBuffer cmd = c.renderer.GetCurrentCmd();
    live.sparse.SetPreviewSteps(static_cast<uint32_t>(std::clamp(live.set.previewSteps, 16, 4096)));
    live.sparse.SetWeakFieldImpact(-1.0f);   // closed-form far field, quarter-pixel accurate
    live.sparse.SetRedshiftCull(view.redshiftCullPt);
    live.sparse.SetFarCamera(glm::length(view.relPos) > static_cast<double>(SparseRenderer::kFloat32MaxRadius));
    // The preview refines to one ray per pixel and then repeats itself: nothing
    // accumulates over time. Once two full-density frames are on screen and
    // nothing has changed, stop tracing and keep showing the picture.
    PreviewHoldIn hold{.cameraMoved = view.cameraMoved, .paramsChanged = view.paramsChanged,
                       .needsReset = live.sparse.NeedsReset(), .hold = live.set.previewHold, .paused = view.paused,
                       .steps = static_cast<uint32_t>(live.set.previewSteps),
                       .farCamera = glm::length(view.relPos) > static_cast<double>(SparseRenderer::kFloat32MaxRadius)};
    // The step budget and the tracer variant have no change flag of their own: a new value
    // restarts the preview, or the held picture would keep the old one until the camera moved.
    if (PreviewKeyChanged(live.hold, hold))
    {
        live.sparse.Invalidate();
        hold.needsReset = true;
    }
    const bool settled = PreviewSettled(live.hold, hold);
    if (!settled)
    {
        live.sparse.Render(cmd, view.cam, view.cameraMoved);
        PreviewTraced(live.hold, view.cameraMoved, live.sparse.GetDensity());
    }
    live.previewSettled = settled;
    bool pictureChanged = !settled;
    if (c.post.livePostEnabled && live.livePostReady)
    {
        live.shownPost = &live.livePost;
        // The post chain only has to run again when its input or its settings
        // changed (film grain changes every frame by design, except while paused:
        // Esc leaves the GPU idle).
        const bool postChanged = !settled || (post::PostIsTemporal(c.post.resolved) && !view.paused) || !live.livePostValid
                              || !(c.post.resolved == live.livePostLast);
        if (postChanged)
        {
            live.livePost.Record(cmd, {view.width, view.height}, c.post.resolved, static_cast<uint32_t>(frameNo));
            live.livePostLast = c.post.resolved;
            live.livePostValid = pictureChanged = true;
        }
    }
    else
        live.livePostValid = false;
    return pictureChanged;
}

bool RecordFull(const RecordCtx& c, const FrameView& view, uint64_t frameNo, bool fullLive)
{
    LiveView& live = c.live;
    const VkCommandBuffer cmd = c.renderer.GetCurrentCmd();
    // Esc pauses a quick render too (it carries on when the menu closes); a job
    // runs on regardless.
    const bool traceNow = !view.paused || view.jobActive;
    bool pictureChanged = traceNow && !c.tile.IsComplete();
    if (traceNow)
        c.tile.Render(cmd, view.cam);
    if (fullLive)
    {
        live.shownPost = &live.fullPost;
        // Re-grade while the trace still adds to the image, or when the grade changed.
        const bool postChanged = (!c.tile.IsComplete() && traceNow) || (post::PostIsTemporal(c.post.resolved) && traceNow)
                              || !live.fullPostValid
                              || !(c.post.resolved == live.fullPostLast);
        if (postChanged)
        {
            live.fullPost.Record(cmd, {view.width, view.height}, c.post.resolved, static_cast<uint32_t>(frameNo));
            live.fullPostLast  = c.post.resolved;
            live.fullPostValid = pictureChanged = true;
        }
    }
    else
        live.fullPostValid = false;
    return pictureChanged;
}

} // namespace

// Records the frame's trace and its GPU grade. True when the picture changed (advances the
// output dither's seed).
bool RecordView(const RecordCtx& c, const FrameView& view, uint64_t frameNo)
{
    // CPU post-process: mark the grade stale on any change.
    // TileRenderer keeps its Normal composite (live preview) until a fresh
    // grade has actually been uploaded; only then does it yield the view.
    if (view.cameraMoved || view.paramsChanged)
        c.post.dirty = true;
    const bool postOwnsNormal =
        c.post.cpuEnabled && !c.post.dirty &&
        view.effective == RenderMode::Full &&
        c.tile.GetDebugView() == TileRenderer::DebugView::Normal &&
        c.tile.IsComplete();
    // The GPU grade of the full render while it traces (and after, until a CPU grade
    // owns the view): the same chain as the preview, reading the tile HDR.
    const bool fullLive =
        c.post.livePostEnabled && c.live.livePostReady && !view.headless && !postOwnsNormal &&
        view.effective == RenderMode::Full &&
        c.tile.GetDebugView() == TileRenderer::DebugView::Normal;
    c.tile.SetSkipNormalComposite(postOwnsNormal || fullLive);
    c.live.shownPost = nullptr;
    bool pictureChanged = view.cameraMoved || view.paramsChanged;

    switch (view.effective)
    {
        case RenderMode::SkyOnly:     pictureChanged |= RecordSkyOnly(c, view); break;
        case RenderMode::Progressive: pictureChanged |= RecordPreview(c, view, frameNo); break;
        case RenderMode::Full:        pictureChanged |= RecordFull(c, view, frameNo, fullLive); break;
    }
    return pictureChanged;
}

} // namespace bhr
