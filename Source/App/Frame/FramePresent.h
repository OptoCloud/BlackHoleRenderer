#pragma once

// App/Frame/FramePresent.h - the frame's picture into the swapchain through the display pass,
// with the output dither (PreviewSettings::ditherStrength, BHR_DITHER), and the CPU grade of a
// converged full render after submit.

#include "App/State/RenderJob.h"

#include <cstdint>

namespace bhr {

class  Renderer;
class  TileRenderer;
struct FrameView;
struct LiveView;
struct PostState;
struct PreviewSettings;

// The dither strength: BHR_DITHER when set, else the setting; then the dither mode
// (PreviewSettings::display.dither: auto runs it on 8-bit outputs only).
[[nodiscard]] float DitherStrength(const PreviewSettings& s, bool eightBitOutput);

// pictureChanged advances the dither's seed.
struct PresentCtx
{
    Renderer&           renderer;
    LiveView&           live;
    const TileRenderer& tile;     // the full render's exposure
};
void PresentView(const PresentCtx& c, RenderMode effective, bool pictureChanged);

// After submit: once the full render has converged in the Normal view, grade its linear HDR
// on the CPU (PostProcessCore) and upload it to the display image. Once per convergence.
struct CpuGradeCtx
{
    PostState&          post;
    const TileRenderer& tile;
    Renderer&           renderer;
};
void CpuGradeStep(const CpuGradeCtx& c, const FrameView& view, uint64_t frameNo);

} // namespace bhr
