#pragma once

#include "Universe/PlanetSystem.h"

#include <filesystem>
#include <memory>

namespace bhr::universe {

enum class Geology { Plates, Lunar };

struct CraterShape
{
    double diameterKm, depthKm, rimKm, floorFraction;
    static CraterShape Fresh(double diameterKm);
    // Distance in final crater radii. Apply to existing relief, oldest impact first.
    double Apply(double distance, double existingKm, double datumKm, double freshness) const;
};

struct TerrainSample
{
    float heightKm, uplift, material;
};

// Body-fixed unit directions. Persistent nested grids share every coincident sample.
// Construct one per visible body and target resolution. Safe for concurrent readers.
class BodyTerrain
{
public:
    BodyTerrain(const Satellite& body, Geology geology, double level, std::filesystem::path cache = {});
    ~BodyTerrain();
    TerrainSample Sample(DVec3 n) const;
    TerrainSample SampleAt(DVec3 n, double lod) const;
    TerrainSample SampleLevel(DVec3 n, int level) const;
    double Spacing() const;
    size_t GeneratedTiles() const;

    // Owner thread only, between frames. Streaming starts with the landing
    // neighbourhood and global coarse levels pinned for the whole flight.
    void StartStreaming(size_t tileBudget, DVec3 focus);
    void AdvanceStreaming();
    size_t ResidentTiles() const;
    size_t PendingTiles() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace bhr::universe
