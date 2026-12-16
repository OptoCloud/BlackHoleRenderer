#include "App/State/Scene.h"

#include "Universe/Generator.h"

#include <limits>
#include <utility>

namespace bhr {

universe::ObjectId HomeHoleId()
{
    using namespace universe;
    return MakeObjectId(Kind::BlackHole, Tier::Galaxy, UniverseNav::DefaultHost().pos.cell, 0, MilkyWay().seed);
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
