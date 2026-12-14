#pragma once

// Renderer/BloomCommon.h - what the two bloom chains (the full render's composite in
// TileRenderer and the per-eye / preview post in VRPostFX) share: the pyramid's size rule
// and the push-constant blocks of the three bloom shaders. Typed once, so a change to a
// shader's Push struct is made in one C++ place.

#include <algorithm>
#include <cstdint>

namespace bhr::bloom {

constexpr int kLevels = 5;      // mip levels of the pyramid (level 0 = half resolution)

// Size of pyramid level `level` for a full-resolution dimension.
inline uint32_t MipDim(uint32_t full, int level)
{
    uint32_t d = full;
    for (int i = 0; i <= level; ++i)
        d = (d + 1u) / 2u;
    return std::max(1u, d);
}

// Shaders/Composite/BloomDownsample.hlsl Push: bright pass + first downsample.
struct PushBright
{
    uint32_t dstW, dstH, srcW, srcH;
    float    exposure, threshold, knee, pad;
};
static_assert(sizeof(PushBright) == 32, "PushBright must match BloomDownsample.hlsl");

// Shaders/Composite/BloomDown.hlsl Push: level i-1 -> level i.
struct PushDown
{
    uint32_t dstW, dstH, srcW, srcH;
};
static_assert(sizeof(PushDown) == 16, "PushDown must match BloomDown.hlsl");

// Shaders/Composite/BloomUpsample.hlsl Push: accumulate a coarser level into the finer one.
struct PushUp
{
    uint32_t fineW, fineH, coarseW, coarseH;
    float    scatter;
    uint32_t pad;
};
static_assert(sizeof(PushUp) == 24, "PushUp must match BloomUpsample.hlsl");

} // namespace bhr::bloom
