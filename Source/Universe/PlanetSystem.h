#pragma once

#include "Universe/Generator.h"
#include "Universe/ObjectId.h"

#include <cmath>
#include <vector>

namespace bhr::universe {

// Circular approximation. Both masses must use the same units (kg or GM/c^2).
inline double HillRadius(double separation, double mass, double parentMass)
{
    return separation * std::cbrt(mass / (3 * parentMass));
}

// Circular orbits relative to the parent, with a shared ecliptic and epoch.
struct Orbit
{
    double radiusKm, periodSeconds, phaseRad, inclinationRad;
    DVec3 PositionKm(double seconds) const;
};

struct Satellite
{
    ObjectId id;
    double radiusKm, massKg;
    Orbit orbit;
};

enum class PlanetType { Airless, Arid, Temperate, Ice, Steam, SubNeptune, IceGiant, GasGiant };

enum class SurfaceRegime
{
    Rock, Melt, Basalt, Highlands, Iron, Frost, FracturedIce, Steam,
    Haze, Convection, Jets, Vortices
};

struct Planet
{
    Satellite body;
    std::vector<Satellite> moons;
    PlanetType type = PlanetType::Temperate;
    double formationKm = 0;
    double flux = 1; // current bolometric flux relative to Earth
    double ringOuter = 0; // equatorial radii, zero when no dense ring survives
    double SubstellarK() const;
    SurfaceRegime Regime() const;
    bool Envelope() const
    {
        return type==PlanetType::SubNeptune || type==PlanetType::IceGiant || type==PlanetType::GasGiant;
    }
};

// Fraction of a uniformly bright source visible behind a circular occultor.
// Radii and separation are in the same tangent-plane units.
double VisibleDisc(double source, double occultor, double separation);

// Reproducible third-orbit terrain fixture for the original landing studies.
std::vector<Planet> ReferencePlanets(const Star& star);

// Mixed systems ordered by increasing semimajor axis.
std::vector<Planet> GeneratePlanets(const Star& star);

} // namespace bhr::universe
