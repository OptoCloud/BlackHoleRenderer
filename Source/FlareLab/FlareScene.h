#pragma once

// FlareLab/FlareScene.h — synthetic HDR test-scene generators for the standalone
// lens-flare iteration tool. Each scene fills a linear, scene-referred RGBA16F
// buffer (the same space the renderer's hdrColor lives in) with bright sources
// laid out to exercise a specific flare behavior (ghost placement, offscreen
// drive, extended-source softening, veiling/threshold response). No file IO —
// the whole point is to tweak flare params against a known, instant input
// (validation sweeps, in interactive form).

#include "Utils/Half.h"   // geo::Half4, geo::ToHalf4
#include "Utils/Math.h"

#include <vector>

namespace bhr::flarelab {

enum class SceneType : int
{
    PointGrid = 0,   // grid of compact dots — ghost train placement / spacing
    OffscreenSun,    // bright source mostly outside the frame — offscreen drive
    ExtendedDisk,    // Doppler-bright crescent ring — accretion-disk extended source
    Plume,           // vertical elongated emitter — rocket-plume extended source
    MultiLight,      // several colored compact sources — multi-source compositing
    Ramp,            // horizontal exposure ramp — threshold / veiling response
    Count
};

const char* SceneName(SceneType type);

// A discrete bright source the flare model can treat as an explicit emitter
// (crisp ghosts even when it is not the brightest texel, and — crucially — when
// it is offscreen, uv outside [0,1]). Extended scenes leave this list empty and
// rely on the backend's auto bright-pixel extraction instead.
struct SceneLight
{
    Vec2 uv;      // screen-space, may lie outside [0,1] for offscreen sources
    Vec3 color;   // linear HDR radiance
};

struct SceneParams
{
    float intensity = 24.0f;            // master radiance of the bright sources
    Vec2  sourceUV  = Vec2(0.62f, 0.40f); // primary source position (single-source scenes)
    float bgLevel   = 0.02f;            // dim uniform background so the frame isn't pure black
};

// Fill `out` (w*h linear HDR Half4) for `type`, and populate `lights` (cleared
// first) with the discrete emitters that scene wants fed to the flare explicitly.
void GenerateScene(SceneType type, const SceneParams& params, int w, int h,
                   geo::Half4* out, std::vector<SceneLight>& lights);

} // namespace bhr::flarelab
