#pragma once

// App/State/Scene.h - what is in the world, as opposed to how it is drawn: the camera, its exact
// place in the tiered universe, the objects held one by one around it and the generator's seed.
// The renderers (BlackHoleRenderer, the tracers) do not own any of it; they are handed what they
// draw.
//
// The black hole is one kind of object among others (Universe/ActiveSet.h). Today the scene has
// one, the home hole, at the world origin; the tracer draws it (Application::TracedBody()).

#include "Scene/Camera.h"
#include "Universe/ActiveSet.h"
#include "UniverseNav.h"

#include <cstdint>

namespace bhr {

// The seed GalaxiesInCell (Universe/Generator.h) generates the universe from. The Milky Way, and
// with it the home hole's neighbourhood, is fixed and does not depend on it.
constexpr uint64_t kDefaultWorldSeed = 1;

struct Scene
{
    Camera              camera;
    UniverseNav         nav;            // the camera's tiered, exact position (App/UniverseNav.h)
    universe::ActiveSet objects;        // the bounded set of objects around the camera
    uint64_t            worldSeed = kDefaultWorldSeed;
};

} // namespace bhr
