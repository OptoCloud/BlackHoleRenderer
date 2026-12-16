#pragma once

// App/State/Scene.h - what is in the world, as opposed to how it is drawn: the camera, its exact
// place in the tiered universe, the objects held one by one around it and the generator's seed.
// The renderers (TracedBodyGpu, the tracers) do not own any of it; they are handed what they
// draw. Tested in Tests/TestScene.cpp.
//
// The black hole is one kind of object among others (Universe/ActiveSet.h). A hole's parameters
// (BlackHoleParams, about 65 fields) are too big for the ActiveSet's blocks, so they live in a
// parallel array indexed by the hole's Handle::slot. Today the scene has one hole, the home hole,
// at the world origin, registered at construction with its ObjectId (HomeHoleId); the tracer
// draws it (Application::TracedBody()).

#include "Universe/UniverseNav.h"
#include "BlackHole/BlackHoleParams.h"
#include "Scene/Camera.h"
#include "Universe/ActiveSet.h"

#include <array>
#include <cstdint>

namespace bhr {

// The seed GalaxiesInCell (Universe/Generator.h) generates the universe from. The Milky Way, and
// with it the home hole's neighbourhood, is fixed and does not depend on it.
constexpr uint64_t kDefaultWorldSeed = 1;

constexpr uint32_t kSceneHoleCapacity = universe::kDefaultActiveCapacity[universe::Kind::BlackHole];

// The home hole's id: the black hole at the host star's place (UniverseNav::DefaultHost) in the
// Milky Way's galaxy grid. The same every run.
[[nodiscard]] universe::ObjectId HomeHoleId();

// How the scene is looked at, for the level-of-detail rule (Universe/LevelSelect.h).
struct LevelView
{
    DVec3  camPos{0.0};         // world units
    double radPerPx    = 1e-3;  // vertical field of view / height in pixels
    double tolerancePx = 1.0;   // N, as FarTierInput::tolerancePx
    double compression = 1.0;   // aberration's angular compression ahead (>= 1)
};

// A hole's LevelSelect input, on the far tier's thresholds (App/FarTier.h): its radius is what
// the tracer must resolve (FarResolvedRadius) and the footprint is N/2 pixels, so Disc and finer
// is the far tier's "traced", Point its "sky only", and Culled (beyond FarUnloadDistance) its
// "unloaded" (the out-of-view cull is not part of it). A hole has no disc radiance of its own.
[[nodiscard]] universe::LevelInput HoleLevelInput(const BlackHoleParams& hole, const LevelView& view);

struct Scene;
// The nav follows the camera when something else moved it (mouse look-around, the timeline, a
// teleport), around `body`, re-configured when the body's mass scale changed.
void SyncNav(Scene& scene, const BlackHoleParams& body);

struct Scene
{
    Camera              camera;
    UniverseNav         nav;            // the camera's tiered, exact position (Universe/UniverseNav.h)
    universe::ActiveSet objects;        // the bounded set of objects around the camera
    uint64_t            worldSeed = kDefaultWorldSeed;
    double              navScale  = 0.0;   // metres per world unit `nav` was configured with

    // Registers the home hole in `objects`, first (slot 0) and with an infinite rank so no insert
    // evicts it; an influence function passed to objects.Rank() must keep that.
    Scene();

    // The parameters of hole `h`; nullptr when `h` is stale or not a hole.
    [[nodiscard]] BlackHoleParams*       HoleParams(universe::Handle h);
    [[nodiscard]] const BlackHoleParams* HoleParams(universe::Handle h) const;

    // Copies each hole's position, mass and radius from its params into its ActiveSet entry,
    // resolves the hierarchy and selects every hole's level (from its last, for the hysteresis).
    // Not used by the renderers yet: the far tier (App/FarTier.h) still decides what is traced.
    void SelectHoleLevels(const LevelView& view);

    [[nodiscard]] universe::Handle       HomeHandle() const { return m_home; }
    [[nodiscard]] BlackHoleParams&       HomeHole()       { return m_holeParams[m_home.slot]; }
    [[nodiscard]] const BlackHoleParams& HomeHole() const { return m_holeParams[m_home.slot]; }

private:
    std::array<BlackHoleParams, kSceneHoleCapacity> m_holeParams{};   // by Handle::slot of a BlackHole
    universe::Handle                                m_home;
};

} // namespace bhr
