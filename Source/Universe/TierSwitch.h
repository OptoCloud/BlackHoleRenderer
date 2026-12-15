#pragma once

// Universe/TierSwitch.h - when the camera changes tier. Pure maths on Universe/Coords.h, so it
// is unit-tested (Tests/TestUniverseTiers.cpp).
//
// The caller supplies the anchors near the camera: the galaxy, the star and the body whose
// frame the camera is in or about to enter (a null anchor means there is none, or it has been
// despawned). A tier is entered when the camera comes within the anchor's radius and left only
// beyond kTierHysteresis times that radius, so a camera hovering on a boundary cannot flicker
// between two tiers. Only adjacent tiers are crossed; a teleport crosses several in one call.
//
//   Universe <-> Galaxy   the galaxy's radius (pc) around its centre
//   Galaxy   <-> System   the star's radius (AU) around the star
//   System   <-> Body     the body's influence radius (m) around its centre (typically tens of
//                         body radii, so the sky and the horizon are the body's by then)

#include "Universe/Coords.h"

namespace bhr::universe {

constexpr double kTierHysteresis = 1.25;

struct GalaxyAnchor
{
    CellPos centre;          // in the universe frame
    double  radiusPc = 0.0;
};

struct StarAnchor
{
    CellPos pos;             // in the galaxy frame, from the galaxy's centre
    double  radiusAu = 0.0;
};

struct BodyAnchor
{
    DVec3  centreAu{0.0};    // from the star
    double influenceM = 0.0;
};

struct TierAnchors
{
    const GalaxyAnchor* galaxy = nullptr;
    const StarAnchor*   star   = nullptr;
    const BodyAnchor*   body   = nullptr;
};

namespace detail {

// One step in, when the camera is inside the next anchor; returns true when a step was taken.
inline bool StepIn(Location& l, const TierAnchors& a)
{
    switch (l.tier)
    {
    case Tier::Universe:
        if (a.galaxy &&
            Distance(l.universe, a.galaxy->centre, kUniverseGrid) * kPcPerMpc < a.galaxy->radiusPc)
        {
            l = EnterGalaxy(l, a.galaxy->centre);
            return true;
        }
        return false;
    case Tier::Galaxy:
        if (a.star && Distance(l.galaxy, a.star->pos, kGalaxyGrid) * kAuPerPc < a.star->radiusAu)
        {
            l = EnterSystem(l, a.star->pos);
            return true;
        }
        return false;
    case Tier::System:
        if (a.body && glm::length(l.system - a.body->centreAu) * kMetersPerAu < a.body->influenceM)
        {
            l = EnterBody(l, a.body->centreAu);
            return true;
        }
        return false;
    case Tier::Body:
        return false;
    }
    return false;
}

// One step out: the anchor of the current tier (or of one above it) is gone, or the camera is
// past its leave radius.
inline bool StepOut(Location& l, const TierAnchors& a)
{
    switch (l.tier)
    {
    case Tier::Universe:
        return false;
    case Tier::Galaxy:
        if (!a.galaxy || glm::length(Sub(l.galaxy, CellPos{}, kGalaxyGrid)) > a.galaxy->radiusPc * kTierHysteresis)
        {
            l = LeaveGalaxy(l);
            return true;
        }
        return false;
    case Tier::System:
        if (!a.star || !a.galaxy || glm::length(l.system) > a.star->radiusAu * kTierHysteresis)
        {
            l = LeaveSystem(l);
            return true;
        }
        return false;
    case Tier::Body:
        if (!a.body || !a.star || !a.galaxy || glm::length(l.body) > a.body->influenceM * kTierHysteresis)
        {
            l = LeaveBody(l);
            return true;
        }
        return false;
    }
    return false;
}

} // namespace detail

// Moves the camera to the right tier for where it is. Returns the number of tier changes made
// (0 almost always; several after a teleport).
inline int UpdateTier(Location& l, const TierAnchors& anchors)
{
    int changes = 0;
    // At most one change per tier boundary each way: three boundaries, so six is a safe cap
    // and a bug cannot spin here.
    for (int i = 0; i < 6; ++i)
    {
        if (detail::StepOut(l, anchors) || detail::StepIn(l, anchors))
            ++changes;
        else
            break;
    }
    return changes;
}

} // namespace bhr::universe
