#pragma once

// Renderer/DisplayParams.h - what the display pass (Renderer/DisplayPass,
// Shaders/Composite/PreviewDisplay.hlsl) does to one picture before it is blitted into an
// 8-bit sRGB target (the swapchain, a VR eye's submit image).

#include <cstdint>

namespace bhr {

enum class DisplayTransform : uint32_t
{
    ExposureReinhard = 0,   // linear HDR in: exposure 2^EV and Reinhard (the preview, sky-only)
    Passthrough      = 1,   // already display-referred (the full render's composite, a post chain)
};

struct DisplayParams
{
    DisplayTransform transform      = DisplayTransform::ExposureReinhard;
    float            exposureEV     = 0.0f;   // ExposureReinhard only
    float            ditherStrength = 0.0f;   // TPDF dither in LSB of the 8-bit sRGB output; 0 = off
    uint32_t         ditherSeed     = 0;      // held while the picture is held, so it does not crawl
    // ExposureReinhard only: peak / paper white of an HDR output (Post/PostDisplayEncode.hlsli,
    // TonemapReinhardH); 1 = the SDR Reinhard curve, bit for bit.
    float            headroom       = 1.0f;
};

} // namespace bhr
