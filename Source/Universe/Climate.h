#pragma once

#include "Universe/BodyTerrain.h"
#include "Universe/Watershed.h"

#include <array>
#include <string_view>

namespace bhr::universe {

enum class Biome { Ocean, Forest, Grassland, Tundra, Glacier, Fjord, Karst, Canyon, Dunes, Mesa, Barren, SeaIce, Lake, Count };
inline constexpr std::array<std::string_view, size_t(Biome::Count)> biomeNames{
    "ocean", "forest", "grassland", "tundra", "glacier", "fjord", "karst", "canyon", "dunes", "outback", "barren", "sea-ice", "lake"};

struct ClimateOptions
{
    double warming = 0;     // K offset for the entire history
    double water = 1;       // surface water inventory multiplier
    int epochKyr = 0;       // scenario time, thousands of years from the seed epoch
    int season = 0;         // twelfths of an orbit since northern spring equinox
};

struct Environment
{
    double temperature, moisture, ice, formerIce, relief, runoff, rock, coast;
    double seaIce = -1;     // negative for inputs without a seasonal ocean survey
    double snowCover = 0;
    DVec3 iceDriftKm{0};   // one monthly transport step in body coordinates
    Runoff drainage{};
    double lakeKm = 0, lakeWeight = 0;
    double bedChange = 0;   // net deposition per relative cell area
    double iceVolume = 0;   // m3 of floating ice per m2 of ocean
    double lakeBankKm = 0; // local shoreline datum, also on exposed banks
};

struct Habitat
{
    Environment env{};
    std::array<double, size_t(Biome::Count)> weights{};
    double Weight(Biome b) const { return weights[size_t(b)]; }
    Biome Dominant() const;
    DVec3 Colour() const;
};

class Climate
{
public:
    Climate(const Star& star, const Satellite& body, const BodyTerrain& terrain, ClimateOptions options = {});
    Habitat Sample(DVec3 n, TerrainSample terrain) const;
    struct Outlet { DVec3 inland, marine; double discharge; };
    const auto& IceOutlets() const { return outlets; }
    double Flux() const { return flux; }
    double TiltDegrees() const { return tilt; }
    double Water() const { return water; }
    static Habitat Classify(Environment env, TerrainSample terrain, double water);

private:
    static constexpr int width = 256, height = 128;
    std::vector<Environment> cells;
    std::vector<Outlet> outlets;
    double flux, tilt, water;
};

} // namespace bhr::universe
