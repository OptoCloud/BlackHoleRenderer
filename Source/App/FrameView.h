#pragma once

// App/FrameView.h - what one frame knows once its camera is posed: the clock that drives it
// and the view every later step (trace preparation, recording, presentation, the GUI) reads.
// Built once per frame by BuildView; the steps take it by const reference instead of
// re-reading the scene.

#include "App/FarTier.h"
#include "App/State/RenderJob.h"
#include "App/State/ModeState.h"
#include "View/CameraData.h"
#include "Utils/Math.h"

#include <cstdint>

namespace bhr {

struct FrameClock
{
    double   now = 0.0;        // seconds since start (the timer's elapsed time)
    double   dt = 0.0;         // seconds since the previous frame
    uint64_t frameNo = 0;      // frames run so far (the post seed, the capture frame)
};

// BHR_SHOT: capture the shown view at this frame and exit (-1: off); preview = the
// progressive preview instead of the converged final render.
struct ShotRequest
{
    long frame = -1;
    bool preview = false;
};

struct FrameView
{
    CameraData   cam{};                  // the camera of this frame at the render size
    uint32_t     width = 0, height = 0;  // render extent
    double       aspect = 1.0;
    double       fovY = 0.0;             // vertical field of view, radians
    DVec3        relPos{};               // hole centre minus camera position
    float        redshiftCullPt = 0.0f;  // preview rays with p_t above this are black (RedshiftCull.h)
    bool         cameraMoved = false;    // the view-projection changed since the last frame
    bool         paramsChanged = false;  // the traced body changed (set by PrepareTrace)
    bool         jobActive = false;
    bool         paused = false;
    bool         vrActive = false;
    bool         headless = false;       // a scripted job: the GUI shows only the job overlay
    RenderMode   effective = RenderMode::Progressive;   // the mode this frame renders in
    FarTierState farTier{};               // copy of the far tier after this frame's update
};

class  Camera;
struct CameraMotion;

// What BuildView poses and updates: the camera (time, resolution), the motion test, the mode
// (a move drops a quick render), the far tier.
struct ViewCtx
{
    Camera&       camera;
    CameraMotion& motion;
    ModeState&    mode;
    FarTierState& farTier;
};
struct ViewInputs
{
    uint32_t   width = 0, height = 0;   // render extent
    double     clockNow = 0.0;          // FrameClock::now (the camera's time)
    double     wallNow  = 0.0;          // glfwGetTime: lastChangeTime and the mode's clock
    ModeInputs mode{};                  // farTier is filled in here
    bool       headless = false;
    bool       paused   = false;
};
// The camera of this frame, whether it moved, the far tier of `body` and the mode it renders in.
[[nodiscard]] FrameView BuildView(const ViewCtx& c, const BlackHoleParams& body, const ViewInputs& in);

// The image a screenshot of the shown view exports (SaveShownView, App/Capture.h), always as
// linear HDR where there is one: the GPU post chain's image when a chain is shown; the full
// render's own HDR image when its beauty is shown (the display image then holds the tone-mapped
// composite or the CPU grade); else the display image (linear for the preview and the sky-only
// view, the visualisation for a debug view).
enum class ShownImage { PostChain, FullRenderHdr, Display };
[[nodiscard]] ShownImage ShownViewImage(bool postChainShown, RenderMode shown, bool normalView);

} // namespace bhr
