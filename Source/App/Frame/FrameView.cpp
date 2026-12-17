// BuildView: the camera of this frame, whether it moved, the far tier and the effective mode
// (App/FrameView.h). Pure CPU (AppCore), tested in Tests/TestFrameView.cpp.

#include "App/FrameView.h"
#include "BlackHole/RedshiftCull.h"
#include "App/State/CameraMotion.h"
#include "View/Camera.h"

namespace bhr {

FrameView BuildView(const ViewCtx& c, const BlackHoleParams& body, const ViewInputs& in)
{
    FrameView v;
    v.width    = in.width;
    v.height   = in.height;
    v.aspect   = static_cast<double>(in.width) / static_cast<double>(in.height);
    v.headless = in.headless;

    c.camera.SetTime(static_cast<float>(in.clockNow));
    c.camera.SetResolution(Vec2(static_cast<float>(in.width), static_cast<float>(in.height)));
    v.cam = c.camera.GetCameraData(v.aspect);

    v.cameraMoved = CameraMoved(c.motion, v.cam.viewProj);
    if (v.cameraMoved)
    {
        c.mode.quickFull = false;            // the view changed: back to the preview
        c.mode.lastChangeTime = in.wallNow;
    }

    v.fovY = c.camera.GetFovY();
    c.farTier = UpdateFarTier(c.farTier, body,
                              {.camPos = c.camera.GetWorldPosition(), .forward = c.camera.GetForward(),
                               .fovY = v.fovY, .heightPx = in.height, .aspect = v.aspect,
                               .tolerancePx = c.mode.farPixels});
    v.farTier   = c.farTier;
    ModeInputs mode = in.mode;
    mode.farTier = c.farTier.tier;
    mode.now     = in.wallNow;
    v.effective = EffectiveMode(c.mode, mode);
    v.relPos    = body.center - c.camera.GetWorldPosition();
    // The desktop's display transform has its own exposure and headroom: cull only what
    // rounds to zero in the traced image.
    v.redshiftCullPt = RedshiftCullPt(ToGpu(body), kRedshiftCullExactEps);
    v.jobActive = in.mode.jobActive;
    v.paused    = in.paused;
    v.vrActive  = false;                     // VR frames go through RenderVRFrame
    return v;
}

ShownImage ShownViewImage(bool postChainShown, RenderMode shown, bool normalView)
{
    if (postChainShown)
        return ShownImage::PostChain;
    if (shown == RenderMode::Full && normalView)
        return ShownImage::FullRenderHdr;
    return ShownImage::Display;
}

} // namespace bhr
