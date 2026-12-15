#pragma once

// BlackHole/UnitCosts.h - sanity for the tile renderer's per-class unit costs.
//
// The tile renderer plans a frame from the cost (GPU ms) of one trace unit of each class:
// far (rays that miss the hole's neighbourhood), near (inside the influence radius) and ring
// (through the photon ring). A class whose cost is believed to be tiny is admitted without
// limit, so one frame can take every remaining unit and run the GPU for minutes.
//
// Rays near the hole take at least as long as rays far from it, so the costs must not fall
// as the class gets closer to the hole. A stored or measured value that does is a glitch
// (a timestamp pair that bracketed almost no work): it is raised to the previous class.

namespace bhr {

// ms[0..n-1], classes ordered far, near, ring. Zero means "not measured" and is left alone.
inline void MonotoneUnitCosts(double* ms, int n)
{
    double floorMs = 0.0;
    for (int c = 0; c < n; ++c)
    {
        if (ms[c] <= 0.0)
            continue;
        if (ms[c] < floorMs)
            ms[c] = floorMs;
        floorMs = ms[c];
    }
}

} // namespace bhr
