#pragma once

// App/Ui/UiView.h - what the GUI reads about the frame, gathered once per frame before the
// panels draw (Application::MakeUiView): the trace status, the render lock, the job, the
// HUD readouts. The panels take it by const reference, together with the state structs they
// edit, and never reach into the renderers; side effects go out as commands
// (App/Ui/UiCommands.h). No Vulkan, ImGui or GLFW here.

#include "App/State/DisplaySettings.h"
#include "App/State/ModeState.h"
#include "Universe/Units.h"
#include "Universe/NearStars.h"
#include <array>
#include "Utils/Math.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace bhr {

class KeyBindings;
struct TimelineTelemetry;

struct UiView
{
    double now   = 0.0;             // seconds, glfwGetTime
    float  dt    = 0.0f;            // this frame's duration, seconds (the frame timer)
    float  dtMs  = 0.0f;            // the same in ms
    double elapsed = 0.0;           // seconds since start (the frame timer)

    // What draws the view and how far it is.
    RenderMode  effective = RenderMode::Progressive;
    FullQuality quality   = FullQuality::Final;   // of the full render (a job's when one runs)
    bool     traceComplete    = true;   // the full render has converged
    double   traceProgress    = 0.0;    // 0..1
    double   traceSeconds     = 0.0;
    double   traceMsPerFrame  = 0.0;
    uint32_t traceUnits       = 0;      // trace units dispatched last frame
    uint64_t traceTotalPixels  = 0;
    uint64_t traceTracedPixels = 0;
    bool     previewSettled   = false;  // the preview stopped tracing (nothing changed)
    bool     tileAnalytic     = false;  // the full render's closed-form shadow mode
    int      tileDebugView    = 0;      // TileRenderer::DebugView
    float    tileExposureEV   = 0.0f;   // the full render's display exposure and bloom
    float    tileBloom        = 0.0f;
    uint32_t renderW = 0, renderH = 0;  // the traced image
    bool     renderOffscreen  = false;  // a render size that is not the window's
    const std::unordered_map<std::string, float>* passMs = nullptr;   // GPU pass timings
    int      previewQuality   = 2;      // SparseRenderer::QualityPreset
    bool     previewFp32      = true;   // the preview tracer is the float32 build
    float    previewDensity   = 0.0f;   // its sample density, 0..1
    uint32_t previewFramesSinceMove = 0;
    int      windowW = 0, windowH = 0;  // the window's framebuffer
    // The desktop output (App/Frame/DisplayOutput): the swapchain's mode now and the monitor.
    OutputMode                outputMode     = OutputMode::Sdr8;
    float                     paperWhiteNits = 80.0f;    // in effect (setting, monitor or 80)
    float                     peakNits       = 0.0f;     // in effect; 0 = unknown
    bool                      outputModeEnv  = false;    // BHR_HDR overrides the setting
    const DisplayOutputState* output         = nullptr;

    // Modes and locks.
    bool        jobActive    = false;
    bool        vrActive     = false;
    bool        renderLocked = false;
    const char* lockReason   = "";
    bool        flightActive = false;   // flight mode in free-fly
    bool        freeFly      = false;   // the camera is in free-fly (not orbit)

    // HUD readouts of the camera around the traced body.
    double rOverM = 0.0, altOverM = 0.0, latDeg = 0.0;   // Kerr radius, above the horizon, latitude
    double spinOverM  = 0.0;            // a/M
    double metresPerM = 1.0;            // the display units' scale (Universe/Units.h)
    double yawRad = 0.0, pitchRad = 0.0, rollRad = 0.0, fovYRad = 0.0;   // the camera
    double attPitchDeg = 0.0, attRollRad = 0.0, attHeadingDeg = 0.0;      // attitude in the HUD frame
    double flightSpeed = 0.0;           // c, seen by the local non-rotating observer
    double flightSpeedDeficit = 1.0;    // 1 - v/c of the ship, exact near c (flight mode only)
    double moveSpeed = 0.0;             // free-fly camera speed, world units per second
    double mass = 1.0;                  // of the traced body (world units per M)
    // The view axes the HUD reads against: the camera's, or the head's in a headset (vrHud).
    DVec3  viewF{0.0, 0.0, -1.0}, viewR{1.0, 0.0, 0.0}, viewU{0.0, 1.0, 0.0};
    std::array<universe::NearStarInfo, 8> contacts{};
    size_t contactCount = 0;
    bool   vrHud = false;               // the HUD is the headset's head-locked cylinder
    float  vrHudFovDeg = 90.0f;         // the angle it wraps around
    const TimelineTelemetry* telemetry = nullptr;   // at the playhead, while the camera is there

    // The headset (VR group), filled while vrActive. vrHmdName lives as long as the headset.
    struct VrPad { bool connected = false; float stickX = 0.0f, stickY = 0.0f, trigger = 0.0f; };
    const char* vrHmdName   = "";
    float       vrDisplayHz = 0.0f;
    bool        vrSimulated = false;
    uint32_t    vrEyeW = 0, vrEyeH = 0;         // full per-eye size
    uint32_t    vrActiveW = 0, vrActiveH = 0;   // traced this frame
    VrPad       vrPads[2]{};                    // left, right

    const KeyBindings* binds = nullptr;

    // A full render is tracing.
    [[nodiscard]] bool Tracing() const { return effective == RenderMode::Full && !traceComplete; }
    [[nodiscard]] bool Realtime() const { return effective != RenderMode::Full; }
};

// Display values in the HUD's chosen units (Universe/Units.h; unit indices from HudState).
[[nodiscard]] inline units::Value HudDist(const UiView& v, int distUnit, double inM)
{
    return units::ToDist(inM, v.metresPerM,
                         static_cast<units::Dist>(std::clamp(distUnit, 0, static_cast<int>(units::Dist::Count) - 1)));
}
[[nodiscard]] inline units::Value HudSpeed(int speedUnit, double inC)
{
    return units::ToSpeed(inC, static_cast<units::Speed>(std::clamp(speedUnit, 0, static_cast<int>(units::Speed::Count) - 1)));
}

} // namespace bhr
