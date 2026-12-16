#pragma once

// App/Frame/TracerDeps.h - what every black-hole tracer is built over: the renderer (device,
// allocator, targets), the black-hole renderer (parameters, mesh) and the sky (cubemap). The
// preview tracer, the far-tier probe, the full renderer and the VR eyes take their init info
// from here.

#include "BlackHole/TileRenderer.h"
#include "Progressive/SparseRenderer.h"

namespace bhr {

class Renderer;
class BlackHoleRenderer;
class SkyRenderer;
struct BlackHoleParams;

struct TracerDeps
{
    Renderer&          renderer;
    BlackHoleRenderer& blackHole;
    SkyRenderer&       sky;
};

// A preview tracer drawing `extent` into `out`.
[[nodiscard]] SparseRenderer::InitInfo MakeSparseInfo(const TracerDeps& d, VkExtent2D extent, VkImage out,
                                                      VkImageView outView, bool singlePrecision);
// The full renderer, drawing into the storage image, over the traced body (held by pointer).
[[nodiscard]] TileRenderer::InitInfo MakeTileInfo(const TracerDeps& d, VkExtent2D extent, const BlackHoleParams& body);

} // namespace bhr
