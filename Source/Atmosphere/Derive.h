#pragma once
// Atmosphere/Derive.h - AtmosphereDesc to coefficients: hydrostatic gas density from the
// temperature layers, Rayleigh from the gas mix (per-gas refractivity and King factor),
// ozone / NO2 columns, aerosol kinds with humidity growth. CPU, double; runs when a
// parameter changes. The result is the 40-bin medium of AtmoReference.h.

#include "Atmosphere/AtmoProfile.h"
#include "Atmosphere/AtmosphereDesc.h"

#include <vector>

namespace bhr::atmo {

// Hydrostatic gas profile on a uniform altitude grid: dP/dh = -rho g(h), g(h) = g0 (R / (R + h))^2,
// ideal gas, piecewise-linear temperature.
struct Hydrostatic
{
    double dhKm = 0.0;
    std::vector<double> temperatureK;
    std::vector<double> pressurePa;
    double At(const std::vector<double>& table, double h) const;   // linear interpolation
};

double TemperatureAt(const AtmosphereDesc& d, double hKm);
Hydrostatic BuildHydrostatic(const AtmosphereDesc& d, double meanMolarMass, double topKm, int cells);

struct DerivedInfo
{
    double meanMolarMass = 0.0;       // kg / mol, with the water vapour
    double vapourFraction = 0.0;      // mole fraction of water vapour at the surface
    double surfaceScaleHeightKm = 0.0;
    double topKm = 0.0;
    double visibilityKm = 0.0;        // Koschmieder, 3.912 / extinction at 550 nm at the ground
    double surfaceRayleigh550 = 0.0;  // 1/km at the ground
    double rayleighDepth550 = 0.0;    // vertical optical depth of the gas at 550 nm
    double depolarisation550 = 0.0;
};

// Water vapour pressure at saturation (Magnus), Pa; zero below 150 K.
double SaturationVapourPressure(double kelvin);

AtmoMedium DeriveAtmosphere(const AtmosphereDesc& d, DerivedInfo* info = nullptr);

// Linear interpolation of values given at 680 / 550 / 440 nm (RGB order) to a wavelength.
double InterpRgb(const std::array<double, 3>& rgb, double lambdaNm);
// The same for values at 440 / 550 / 680 nm (aerosol tables).
double InterpBlueGreenRed(const std::array<double, 3>& bgr, double lambdaNm);

} // namespace bhr::atmo
