#pragma once

#include "Universe/Watershed.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <vector>

namespace bhr::preview {

using universe::Runoff;

// Route precipitation to the steepest lower neighbour. Accumulation is evaluated
// before incision so traversal order cannot change the downstream receiver.
inline void Route(std::vector<double>& bed, int stride, std::vector<Runoff>& water,
                  const std::vector<float>& loose, bool incise)
{

    std::vector<int> order(bed.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return bed[a] > bed[b]; });
    std::vector<double> change(bed.size());
    const std::array offsets{1,-1,stride,-stride,stride+1,stride-1,1-stride,-1-stride};
    for (int i : order)
    {
        if (i < stride || i >= int(bed.size()) - stride || i % stride == 0 || i % stride == stride-1) continue;
        int target = i;
        double slope = 0;
        for (size_t d = 0; d < offsets.size(); ++d)
        {
            const int k = i + offsets[d];
            const double drop = (bed[i] - bed[k]) * (d < 4 ? 1 : std::sqrt(0.5));
            if (drop > slope)
            {
                slope = drop;
                target = k;
            }
        }
        if (target == i) continue;
        water[target].Receive(water[i], slope, loose[i]);
        if (!incise) continue;
        const double removed = std::min(0.44 * (bed[i] - bed[target]), 0.072 * std::sqrt(water[i].flow) * slope);
        change[i] -= removed;
        change[target] += removed * 0.23;
    }
    if (incise) for (size_t i = 0; i < bed.size(); ++i) bed[i] += change[i];
}

} // namespace bhr::preview
