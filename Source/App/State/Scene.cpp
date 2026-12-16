#include "App/State/Scene.h"

#include "App/FarTier.h"
#include "Universe/Units.h"
#include "Universe/Generator.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace bhr {

universe::ObjectId HomeHoleId()
{
    using namespace universe;
    return MakeObjectId(Kind::BlackHole, Tier::Galaxy, UniverseNav::DefaultHost().pos.cell, 0, MilkyWay().seed);
}

void SyncNav(Scene& scene, const BlackHoleParams& body)
{
    const double mpu = units::MetresPerM(body.bhLog10SolarMass) / std::max(body.mass, 1e-30);
    if (scene.navScale != mpu)
    {
        scene.nav.Configure(mpu);
        scene.navScale = mpu;
    }
    // The tiered position is the truth while the app moves the camera through it (flight).
    // Anything else (mouse look-around, the timeline, a teleport) just sets the camera: follow it.
    scene.nav.Follow(scene.camera.GetWorldPosition() - body.center);
}

Scene::Scene()
{
    const BlackHoleParams& p = m_holeParams[0];
    const universe::InsertResult r = objects.Insert(universe::ActiveObject{
        .id     = HomeHoleId(),
        .local  = p.center,
        .world  = p.center,
        .mass   = p.mass,
        .radius = p.OuterHorizon(),
        .rank   = std::numeric_limits<double>::infinity()});
    m_home = r.handle;
}

universe::LevelInput HoleLevelInput(const BlackHoleParams& hole, const LevelView& view)
{
    const double M = std::max(hole.mass, 1e-9);
    const double N = std::max(view.tolerancePx, 0.1);
    return universe::LevelInput{
        .radius      = FarResolvedRadius(M, view.radPerPx, FarFeatureRadius(hole)),
        .distance    = glm::length(view.camPos - hole.center),
        .footprint   = 0.5 * N * view.radPerPx,
        .compression = view.compression,
        .reach       = FarUnloadDistance(N, view.radPerPx) * M};
}

void Scene::SelectHoleLevels(const LevelView& view)
{
    objects.ForEach(universe::Kind::BlackHole, [&](universe::Handle h, universe::ActiveObject& o) {
        const BlackHoleParams& p = m_holeParams[h.slot];
        o.local  = p.center;
        o.mass   = p.mass;
        o.radius = p.OuterHorizon();
    });
    objects.ResolveHierarchy();
    objects.ForEach(universe::Kind::BlackHole, [&](universe::Handle h, universe::ActiveObject& o) {
        o.level = universe::SelectLevel(HoleLevelInput(m_holeParams[h.slot], view), o.level);
    });
}

BlackHoleParams* Scene::HoleParams(universe::Handle h)
{
    return const_cast<BlackHoleParams*>(std::as_const(*this).HoleParams(h));
}

const BlackHoleParams* Scene::HoleParams(universe::Handle h) const
{
    if (h.kind != universe::Kind::BlackHole || !objects.Get(h))
        return nullptr;
    return &m_holeParams[h.slot];
}

} // namespace bhr
