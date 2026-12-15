#pragma once

// Renderer/BootScreen.h - the start-up "compiling shaders" screen, drawn on the CPU.
//
// It must work before any pipeline exists (the point is to show something while the driver
// builds them), so it is not ImGui and not a shader: a black and white progress bar rasterised into an
// RGBA buffer with stb_easy_font, then copied to the swapchain image.

#include <cstdint>
#include <string>
#include <vector>

namespace bhr::boot {

struct ScreenState
{
    std::vector<std::string> lines;   // console history, oldest first (the newest is in progress)
    int done = 0;
    int expected = 1;
    float before = 0.0f;              // fraction of the work built before the current step
    float share  = 0.0f;              // the current step's fraction (its difficulty weight)
};

// Fills px (w*h, bytes R,G,B,A) with the screen: black, a white progress bar across 80% of the
// width, a caption over it and the shader being built under it. Only lines.back() is shown.
void DrawScreen(std::vector<uint32_t>& px, uint32_t w, uint32_t h, const ScreenState& s);

} // namespace bhr::boot
