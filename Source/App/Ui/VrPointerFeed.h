#pragma once

// App/Ui/VrPointerFeed.h - the headset pointer as ImGui input. The one place a hand's
// PanelPointer output becomes ImGui mouse events; everything before it is pure and tested.

#include "VR/PanelPointer.h"

#include <cstdint>

namespace bhr::ui {

// What was last sent to ImGui, to send only the changes.
struct VrMouseState
{
    bool present = false;       // a hand has been the mouse and has not left yet
    bool left = false, right = false;
};

// Queues this frame's events for the hand that owns the mouse (`owner`, null when no hand is on
// a panel). Called after the window backend's own frame step and before ImGui::NewFrame, so the
// pointer in the headset wins over the desktop cursor while it is on a panel and the desktop
// mouse is untouched otherwise. panelW / panelH: the panel image's size in pixels.
// drawCursor: ImGui draws its own cursor at the pointer (when no overlay dot does).
void FeedVrPointer(VrMouseState& state, const vrpanel::HandOutput* owner, uint32_t panelW, uint32_t panelH,
                   bool drawCursor);

} // namespace bhr::ui
