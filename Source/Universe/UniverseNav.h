#pragma once

// Universe/UniverseNav.h - the camera's place in the tiered universe (Universe/Coords.h), kept
// exact, and the hole-relative position the renderer wants derived from it. Pure CPU, so it is
// unit-tested (Tests/TestUniverseNav.cpp).
//
// The scene is the black hole at its origin, lengths in world units (a hole of mass `mass` is
// `mass` units; Units.h). The hole sits at a star, by default the Sun's place in the Milky Way
// (8.2 kpc from the centre, 20 pc above the plane), so the system tier's origin is the hole.
// The world axes are the tiers' axes (the universe's). The Milky Way's own frame, in which its
// stars are generated, is tilted against them (Generator.h GalaxyToTier): GalaxyModelPositionPc()
// gives the camera in that frame.
//
// The Location is the truth. Moves go through Move() so they are exact in the camera's tier: a
// metre of walking at 3 Mpc is lost in a double, but a metre of walking near a star is not.
// HoleRelative() is what the renderer uses: a plain double vector, good to the tier's
// precision, which is what the existing tracer needs. Place() puts the camera at a given
// hole-relative position (a teleport, or a move something else made).

#include "Universe/Coords.h"
#include "Universe/Generator.h"
#include "Universe/TierSwitch.h"

#include <cmath>

namespace bhr {

class UniverseNav
{
public:
    using Tier = universe::Tier;

    UniverseNav();

    // Sets the scale (metres per world unit) and the anchors, keeping the camera where it is
    // in world units. Default anchors: the Milky Way, and the Sun's star as the hole's home.
    void Configure(double metresPerUnit);
    void Configure(double metresPerUnit, const universe::GalaxyAnchor& galaxy, const universe::StarAnchor& host);

    // The camera at `rel` world units from the hole. Picks the tier from the distance.
    // Not finite (a broken flight state): ignored, the camera keeps its last place.
    void Place(const DVec3& rel);
    // The camera moved by `delta` world units, exactly in its current tier. Not finite: ignored.
    void Move(const DVec3& delta);
    // Follow a camera something else placed at `actual` (mouse look-around, the timeline, a
    // teleport): Place it there when it is not where the tracker says, beyond rounding. A tracker
    // that is not finite is always repaired; a camera that is not finite is not followed.
    void Follow(const DVec3& actual);
    // Where the camera is, in world units from the hole.
    DVec3 HoleRelative() const;

    Tier                     CurrentTier() const { return m_loc.tier; }
    const universe::Location& Loc() const { return m_loc; }
    const universe::GalaxyAnchor& Galaxy() const { return m_galaxy; }
    const universe::StarAnchor&   Host() const { return m_host; }

    // The camera's position in the galaxy frame (pc from the centre), for the starfield; exact
    // for the Galaxy and System tiers, from the Universe tier's coarser position otherwise.
    DVec3 GalaxyPositionPc() const;
    // The same position in the galaxy's own model frame (where the Sun is at (8200, 0, 20) pc),
    // for the star generator.
    DVec3 GalaxyModelPositionPc() const { return glm::transpose(m_galaxyToTier) * GalaxyPositionPc(); }
    const glm::dmat3& GalaxyToTierMatrix() const { return m_galaxyToTier; }
    // World units in a parsec / an AU, with the current scale.
    double UnitsPerPc() const { return universe::kMetersPerPc / m_metresPerUnit; }
    double UnitsPerAu() const { return universe::kMetersPerAu / m_metresPerUnit; }

    static universe::GalaxyAnchor DefaultGalaxy();
    static universe::StarAnchor   DefaultHost();

private:
    static bool Finite(const DVec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
    universe::TierAnchors Anchors() const { return universe::TierAnchors{&m_galaxy, &m_host, nullptr}; }

    universe::Location        m_loc;
    DVec3                     m_residualPc{0.0};
    universe::GalaxyAnchor    m_galaxy;
    universe::StarAnchor      m_host;
    glm::dmat3                m_galaxyToTier{1.0};
    double                    m_metresPerUnit = 1.0;
};

// ---------------------------------------------------------------------------------------------

inline universe::GalaxyAnchor UniverseNav::DefaultGalaxy()
{
    universe::GalaxyAnchor g;
    g.centre   = universe::CellPos{};
    g.radiusPc = 15000.0;
    return g;
}

inline universe::StarAnchor UniverseNav::DefaultHost()
{
    universe::StarAnchor s;
    // The Sun's place in the Milky Way's model frame, rotated into the tier frame.
    const glm::dmat3 m = universe::GalaxyToTier(universe::MilkyWay());
    s.pos      = universe::FromVector(m * DVec3(universe::kSunRadiusPc, 0.0, universe::kSunHeightPc),
                                      universe::kGalaxyGrid);
    s.radiusAu = 1000.0;
    return s;
}

inline UniverseNav::UniverseNav()
    : m_galaxy(DefaultGalaxy()), m_host(DefaultHost()), m_galaxyToTier(universe::GalaxyToTier(universe::MilkyWay()))
{
    Place(DVec3(0.0));      // at the hole, in its host star's system
}

inline void UniverseNav::Configure(double metresPerUnit)
{
    Configure(metresPerUnit, m_galaxy, m_host);
}

inline void UniverseNav::Configure(double metresPerUnit, const universe::GalaxyAnchor& galaxy,
                                   const universe::StarAnchor& host)
{
    const DVec3 rel = HoleRelative();       // in the old scale: kept in world units
    m_metresPerUnit = metresPerUnit > 0.0 ? metresPerUnit : 1.0;
    m_galaxy = galaxy;
    m_host   = host;
    Place(rel);
}

inline void UniverseNav::Place(const DVec3& rel)
{
    if (!Finite(rel))
        return;
    universe::Location l;
    l.universe = m_galaxy.centre;
    if (glm::length(rel) / UnitsPerAu() < m_host.radiusAu)
    {
        // Inside the host star's system: set the offset directly, so it keeps the system
        // tier's precision (going through the galaxy tier would round it to ~a kilometre).
        l.tier   = Tier::System;
        l.galaxy = m_host.pos;
        l.system = rel / UnitsPerAu();
    }
    else
    {
        // Otherwise put the camera in the galaxy tier relative to the host star, and let the
        // tier logic move it out to the universe tier if it is beyond the galaxy.
        l.tier   = Tier::Galaxy;
        l.galaxy = universe::Add(m_host.pos, rel / UnitsPerPc(), universe::kGalaxyGrid);
    }
    universe::UpdateTier(l, Anchors());
    m_loc = l;
    m_residualPc = DVec3(0);
}

inline DVec3 UniverseNav::HoleRelative() const
{
    switch (m_loc.tier)
    {
    case Tier::System:
    case Tier::Body:
        return m_loc.system * UnitsPerAu();
    case Tier::Galaxy:
        return universe::Sub(m_loc.galaxy, m_host.pos, universe::kGalaxyGrid) * UnitsPerPc();
    case Tier::Universe:
    {
        // The hole's place in the universe frame, then the difference in Mpc.
        const universe::CellPos hole = universe::Add(m_galaxy.centre,
            universe::Sub(m_host.pos, universe::CellPos{}, universe::kGalaxyGrid) / universe::kPcPerMpc,
            universe::kUniverseGrid);
        return universe::Sub(m_loc.universe, hole, universe::kUniverseGrid) * universe::kPcPerMpc * UnitsPerPc();
    }
    }
    return DVec3(0.0);
}

inline void UniverseNav::Follow(const DVec3& actual)
{
    const DVec3 derived = HoleRelative();
    if (!Finite(derived) || glm::length(actual - derived) > 1e-9 * (1.0 + glm::length(actual)))
        Place(actual);
}

inline void UniverseNav::Move(const DVec3& delta)
{
    if (!Finite(delta))
        return;
    const universe::Location before = m_loc;
    DVec3 residual(0);
    switch (m_loc.tier)
    {
    case Tier::System:
    case Tier::Body:
        universe::Move(m_loc, delta / UnitsPerAu());
        break;
    case Tier::Galaxy:
    {
        // Tiny thruster steps can be smaller than one ulp of a kiloparsec
        // cell offset. Carry the lost displacement into the next addition.
        const DVec3 step = delta / UnitsPerPc() + m_residualPc;
        universe::Move(m_loc, step);
        residual = step - universe::Sub(m_loc.galaxy,before.galaxy,universe::kGalaxyGrid);
        break;
    }
    case Tier::Universe:
        universe::Move(m_loc, delta / (UnitsPerPc() * universe::kPcPerMpc));
        break;
    }
    universe::UpdateTier(m_loc, Anchors());
    if (!Finite(HoleRelative()))
        m_loc = before;
    else
        m_residualPc = m_loc.tier==Tier::Galaxy ? residual : DVec3(0);                     // a move past what the tiers hold: keep the last place
}

inline DVec3 UniverseNav::GalaxyPositionPc() const
{
    switch (m_loc.tier)
    {
    case Tier::System:
    case Tier::Body:
        return universe::Sub(m_host.pos, universe::CellPos{}, universe::kGalaxyGrid) + m_loc.system / universe::kAuPerPc;
    case Tier::Galaxy:
        return universe::Sub(m_loc.galaxy, universe::CellPos{}, universe::kGalaxyGrid);
    case Tier::Universe:
        return universe::Sub(m_loc.universe, m_galaxy.centre, universe::kUniverseGrid) * universe::kPcPerMpc;
    }
    return DVec3(0.0);
}

} // namespace bhr
