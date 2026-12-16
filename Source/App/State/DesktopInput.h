#pragma once

// App/State/DesktopInput.h - the desktop's mouse, wheel and cursor bookkeeping between
// frames (Application::ProcessInput). The key bindings are App/KeyBindings.h. StepMouse is
// the pure part: what this frame's pointer sample means for the camera, given who owns the
// pointer (Tests/TestDesktopInput.cpp).

struct GLFWwindow;

namespace bhr {

struct DesktopInput
{
    double lastMouseX  = 0.0;
    double lastMouseY  = 0.0;
    bool   firstMouse  = true;
    int    cursorMode  = -1;      // current GLFW cursor input mode (-1 = unset)
    double scrollDelta = 0.0;     // accumulated scroll-wheel ticks
    void (*prevScrollCb)(GLFWwindow*, double, double) = nullptr;   // the callback chained to (ImGui's)
    int    inputFrame  = -1;      // GUI frame whose key events were last read
    float  rollRate    = 60.0f;   // free-fly roll, degrees per second
};

// The pointer as read this frame (window coordinates).
struct MouseSample
{
    double x = 0.0, y = 0.0;
};

// Who owns the pointer this frame.
struct MouseGate
{
    bool uiMouse = false;          // the GUI is under the pointer: no wheel for the camera
    bool simVR = false;            // the simulated headset ignores the mouse (look, drag, wheel)
    bool cameraInput = true;       // the camera takes any input (keys or an orbit drag)
    bool lookBlocked = false;      // free-fly with the pointer given to a panel: no look
};

// What the camera gets from the pointer this frame.
struct MouseStep
{
    double dx = 0.0, dy = 0.0;     // pointer motion since the last frame
    double scroll = 0.0;           // wheel ticks since the last frame
    bool   cameraInput = true;     // false: no camera input at all this frame
};

// Consumes the wheel ticks and advances the pointer origin. A re-seeded origin (firstMouse)
// gives no motion, so switching cursor modes or resuming never makes the view jump.
[[nodiscard]] MouseStep StepMouse(DesktopInput& in, const MouseSample& s, const MouseGate& gate);

} // namespace bhr
