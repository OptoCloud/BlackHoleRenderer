#pragma once

#include "Universe/NearStars.h"
#include <array>
#include <future>

namespace bhr {

// Fixed-epoch lighting in body coordinates. The worker owns its inputs, so
// changing systems never invalidates the terrain it is currently sampling.
class OrbitalMaps
{
public:
    static constexpr unsigned width = 512;
    static constexpr unsigned words = 1 + width*width/2;
    static constexpr unsigned bytes = 2*words*sizeof(uint32_t);
    using Residency = std::array<uint64_t,2>;

    bool Update(const universe::NearStarField& field, const universe::NearStarBuffer& set);
    void Write(const universe::NearStarBuffer& set, void* dst, unsigned firstWord, Residency& resident) const;

private:
    struct Map
    {
        universe::ObjectId id{};
        std::vector<uint32_t> pixels;
    };
    static Map Bake(universe::Star star, universe::Planet planet, bool satellite, DVec3 sun, unsigned size);
    std::future<Map> m_pending;
    std::array<Map,2> m_maps;
};

} // namespace bhr
