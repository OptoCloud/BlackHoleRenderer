#pragma once

// App/Ui/Panels.h - the GUI panels as free functions. Each takes the frame's snapshot
// (App/Ui/UiView.h), the state structs it edits, and the command queue for anything else
// (App/Ui/UiCommands.h). No Vulkan, GLFW or Application here.

namespace bhr {

struct UiView;
struct HudState;

// Frame counter and graphs (F3).
void DrawStatsOverlay(const UiView& v, const HudState& hud);

} // namespace bhr
