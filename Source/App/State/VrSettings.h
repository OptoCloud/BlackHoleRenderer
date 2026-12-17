#pragma once

// App/State/VrSettings.h - the headset knobs the VR page and the settings file edit: the
// in-headset panel, the rig, the per-eye tracer's limits. Plain values (no GPU), so the GUI
// edits them without the per-eye renderers (App/VrState.h).

namespace bhr {

// weakFieldM's "automatic" value: the radius follows the pixel size (quarter-pixel accurate).
inline constexpr float kVrWeakFieldAuto    = -1.0f;
inline constexpr float kVrWeakFieldDefault = 12.0f;

struct VrSettings
{
    bool  panelEnabled    = true;    // show the GUI inside the headset
    bool  hudInHeadset    = true;    // head-locked HUD while flying
    float panelWidthM     = 1.6f;    // menu panel width in metres
    float panelDistM      = 1.7f;
    float hudFovDeg       = 90.0f;   // horizontal angle the head-locked HUD wraps around you
    float turnRate        = 70.0f;   // smooth turn, degrees per second at full stick
    float worldScale      = 1.0f;    // scene units (M) per real metre
    bool  mirrorBoth      = true;    // desktop mirror: both eyes or left only
    bool  singlePrecision = true;    // float32 tracer (BHR_VR_FP64=1 selects the double one)
    float weakFieldM      = kVrWeakFieldDefault;   // analytic far-field beyond this impact parameter (0 = off, < 0 = auto)
    int   maxSteps        = 192;     // geodesic step cap in VR (latency of the slowest ray)
    bool  foveated        = true;    // thin the near-hole rays away from where the head faces
    float foveaInnerDeg   = 20.0f;   // full ray density within this angle of the head's forward
    float foveaWidthDeg   = 25.0f;   // falling over this many degrees
    float foveaEdge       = 0.35f;   // to this share of the density
};

} // namespace bhr
