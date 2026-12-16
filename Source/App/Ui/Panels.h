#pragma once

// App/Ui/Panels.h - the GUI panels as free functions. Each takes the frame's snapshot
// (App/Ui/UiView.h), the state structs it edits, and the command queue for anything else
// (App/Ui/UiCommands.h). No Vulkan, GLFW or Application here.

#include "App/State/ModeState.h"
#include "App/State/SettingRanges.h"

#include <cstddef>

namespace bhr {

struct UiView;
struct HudState;
class FlightModel;
struct JobRunner;
class UiCommands;

// ---- HUD (App/Ui/Hud.cpp, CornerHud.cpp, Cockpit.cpp) ----
// The HUD's render-state line ("PREVIEW", "FINAL 42 %", "JOB 12.0 %", ...). Returns whether
// a full render is tracing.
bool RenderStateText(const UiView& v, char* buf, std::size_t n, bool job);
void DrawStatusBar(const UiView& v, const HudState& hud);           // menu open / job running
void DrawRenderProgressHud(const UiView& v, const HudState& hud);   // full render: progress, then a clean picture
void DrawCornerHud(const UiView& v, const HudState& hud);           // layout B: flying in a realtime view
void DrawCockpit(const UiView& v, const HudState& hud, const FlightModel& flight);   // layout D: optional, H

// Frame counter and graphs (F3).
void DrawStatsOverlay(const UiView& v, const HudState& hud);

// ---- Job controls (App/Ui/JobControls.cpp) ----
// The controls several panels repeat (main menu options, render job page, render mode, the
// Renderer group, the job overlay). True when the value changed.
bool GpuShareSlider(const char* label, JobRunner& jobs);
bool BudgetSlider(const char* label, double& ms, ValueRange r);
bool QualityCombo(const char* label, FullQuality& q, const char* draftName = "Draft (1 ray per pixel)",
                  const char* finalName = "Final (supersampled)");
// Render size of a job: the window size, or an offscreen size of its own.
void DrawJobSizeControl(JobRunner& jobs);
// The running job's progress (and the headless start-up line); Cancel finishes the job.
void DrawJobOverlay(const UiView& v, JobRunner& jobs, UiCommands& cmds);

} // namespace bhr
