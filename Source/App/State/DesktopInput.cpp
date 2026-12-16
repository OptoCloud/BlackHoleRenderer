// The pure part of the desktop's pointer handling (App/State/DesktopInput.h).

#include "App/State/DesktopInput.h"

namespace bhr {

MouseStep StepMouse(DesktopInput& in, const MouseSample& s, const MouseGate& gate)
{
    if (in.firstMouse)
    {
        in.lastMouseX = s.x;
        in.lastMouseY = s.y;
        in.firstMouse = false;
    }
    MouseStep out;
    out.dx = s.x - in.lastMouseX;
    out.dy = s.y - in.lastMouseY;
    in.lastMouseX = s.x;
    in.lastMouseY = s.y;

    // The simulated headset ignores the mouse for the camera (look, drag, wheel): moving the
    // pointer across its window on the way to other work must not steer it. Keys still fly.
    out.scroll = (gate.uiMouse || gate.simVR) ? 0.0 : in.scrollDelta;   // consume accumulated wheel ticks
    in.scrollDelta = 0.0;
    if (gate.simVR)
    {
        out.dx = 0.0;
        out.dy = 0.0;
    }

    // Esc (paused): no camera input at all, the ship stands still. Tab in free-fly: the
    // pointer belongs to the panel, the keys still fly.
    if (!gate.cameraInput)
    {
        in.firstMouse = true;
        out.cameraInput = false;
        return out;
    }
    if (gate.lookBlocked)
    {
        in.firstMouse = true;
        out.dx = 0.0;
        out.dy = 0.0;
    }
    return out;
}

} // namespace bhr
