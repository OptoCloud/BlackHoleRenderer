#pragma once

// App/State/DesktopInput.h - the desktop's mouse, wheel and cursor bookkeeping between
// frames (Application::ProcessInput). The key bindings are App/KeyBindings.h.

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

} // namespace bhr
