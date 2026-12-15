#pragma once

// Sky/SkyGenCore.h - the star catalog of the procedural sky, generated in plain C++.
//
// The background (glow, dust, nebulae) is Shaders/FlatSpace/SkyModel.hlsli, compiled by
// both DXC and C++ (Sky/SkyModel.h). The catalog here is uploaded to the GPU for the
// cubemap bake (FlatSpace/SkyRenderer), but only when its legacy catalog splat pass
// (SkyRenderer::kSplatCatalogStars) is turned on; it is off by default because the
// bake and the per-ray sky use the hashed procedural star field in SkyModel.hlsli.
// The SkyPreview tool does not use the catalog either.
// (A CPU cubemap generator and sampler lived here for the CPU / CUDA tracer; they went
// with that tracer.)

#include "Utils/GpuQualifiers.h"
#include "Utils/Math.h"

#include <cstdint>
#include <vector>

namespace bhr::sky {

// One catalog star. Layout is the GPU StarGen.hlsl `Star` struct (32 bytes), so
// the catalog uploads to the star SSBO with a plain memcpy.
struct CatalogStar
{
    Vec3  dir;          // unit direction, world space
    float brightness;   // peak radiance scale (HDR; already dust-extinguished)
    Vec3  color;        // linear RGB, ~unit luminance (already dust-reddened)
    float pad = 0.0f;
};
static_assert(sizeof(CatalogStar) == 32, "CatalogStar must match the GPU Star layout");

// The star catalog:
// a magnitude-limited galactic population (thin disk + bulge + halo, plus open and
// globular clusters), each star dimmed and reddened by the SAME dust field that
// Shaders/FlatSpace/SkyModel.hlsli paints into the background. Deterministic in
// (count, seed).
std::vector<CatalogStar> GenerateStarCatalog(int count, uint32_t seed);

} // namespace bhr::sky
