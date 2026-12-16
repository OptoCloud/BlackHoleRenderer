#pragma once

// VR/PanelPointer.h - the hand pointer: which panel a controller's ray is on, where, and what
// the mouse should do about it. A pure per-frame state machine over plain structs: no runtime,
// no ImGui, no allocation, no virtual calls; tested on the CPU (Tests/TestVrPointer.cpp).
// App/Ui/VrPointerFeed turns the owning hand's output into ImGui input events.

#include "VR/PanelMath.h"

#include <array>
#include <cstdint>
#include <span>

namespace bhr::vrpanel {

enum class PanelId : uint8_t { Menu, Hud, Count };
inline constexpr size_t kPanelCount = static_cast<size_t>(PanelId::Count);

// What the pointer needs to know about a panel this frame.
struct PanelView
{
    bool     visible = false;
    bool     pointable = false;
    int      anchorHand = -1;              // 0 / 1: the panel rides on that hand and ignores its ray
    DMat4    trackingFromPanel{1.0};       // resolved for this frame
    Shape    shape;
    uint32_t pixelW = 0, pixelH = 0;
};

// One hand's input for the frame (from VRSystem, latched by WaitGetPoses).
struct HandInput
{
    bool  aimValid = false;
    Ray   aim;                             // tracking space, unit direction (the aim pose's -Z)
    float trigger = 0.0f;                  // 0..1
    bool  triggerClick = false;            // digital trigger, for controllers without an analog one
    Vec2  stick{0.0f};
    bool  thumbTouch = false;              // a thumb resting on the stick or the pad
};

struct Tuning
{
    float press = 0.6f;                    // trigger value that presses
    float releaseFraction = 0.35f;         // released below press * (1 - releaseFraction)
    float scrollRate = 9.0f;               // wheel notches per second at full stick
    float stickDead = 0.2f;
    float hoverTickSeconds = 0.01f, hoverTickAmplitude = 0.2f;
    float pressTickSeconds = 0.02f, pressTickAmplitude = 0.5f;
    double beamLengthM = 0.25;             // the beam drawn from the tip
};

struct HandState
{
    bool    down = false;                  // trigger past the Schmitt gate
    bool    captured = false;              // a press that started on a panel is in progress
    bool    rightButton = false;           // latched for the press: thumb on the stick at the press
    PanelId capturedPanel = PanelId::Menu;
    bool    hovering = false;
    PanelId hoveredPanel = PanelId::Menu;
    DVec2   lastPixel{0.0};
    float   wheelAccum = 0.0f;
};

struct HandOutput
{
    bool    onPanel = false;               // the mouse is at `pixel` of `panel` (also a drag off the edge, and the release)
    bool    entered = false;               // the ray moved onto a panel this frame
    PanelId panel = PanelId::Menu;
    DVec2   pixel{0.0};
    DVec2   uv{0.0};
    bool    left = false, right = false;   // button levels this frame
    int     wheel = 0;                     // whole notches, positive scrolls up
    float   hapticSeconds = 0.0f, hapticAmplitude = 0.0f;   // 0: none
    bool    hasHit = false;                // the ray itself is on a panel (not a captured drag)
    double  hitDistance = 0.0;
    DMat4   hitFrame{1.0};                 // tracking-from-surface frame at the hit (for the dot), when hasHit
    bool    beamVisible = false;           // aim valid and a pointable panel is up
    double  beamLength = 0.0;
};

// The trigger gate on its own (tested alone): on at `press`, off below press * (1 - releaseFraction).
[[nodiscard]] bool SchmittStep(bool wasDown, float value, bool digital, const Tuning& t);

// One hand, one frame. dt in seconds.
HandOutput StepHand(HandState& st, const HandInput& in, std::span<const PanelView, kPanelCount> panels,
                    int hand, double dt, const Tuning& tune);

// One hand owns the mouse: the hand holding a button, else the hand that moved onto a panel
// last, else the hand still on a panel, else the previous owner.
[[nodiscard]] int PickMouseOwner(const std::array<HandOutput, 2>& out, int previousOwner);

} // namespace bhr::vrpanel
