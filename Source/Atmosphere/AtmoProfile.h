#pragma once
// Atmosphere/AtmoProfile.h - the medium the spectral reference integrates: a spherical
// shell of gas, aerosols and absorbers, as per-bin coefficients times altitude profiles.
// Built by DeriveAtmosphere (Derive.h) from an AtmosphereDesc, or by hand in tests.
// Units: kilometres, 1/km, nm. Any bin count works (40 spectral, 3 reduced).

#include <string>
#include <vector>

namespace bhr::atmo {

enum class ProfileKind
{
    Gas,           // the hydrostatic number density table, 1 at the ground
    Exponential,   // exp(-h / scaleKm)
    Layer,         // 1 between baseKm and topKm, 0 elsewhere
    Gaussian,      // exp(-0.5 ((h - baseKm) / scaleKm)^2): peak at baseKm, sigma scaleKm
};

struct Profile
{
    ProfileKind kind = ProfileKind::Exponential;
    double scaleKm = 8.0;
    double baseKm = 0.0;
    double topKm = 0.0;
};

enum class PhaseKind { Rayleigh, HenyeyGreenstein, CornetteShanks };

// One species: extinction = (sigmaS + sigmaA) x profile(h).
struct Component
{
    std::string name;
    Profile profile;
    std::vector<double> sigmaS;   // scattering per bin at profile value 1 [1/km]
    std::vector<double> sigmaA;   // absorption per bin at profile value 1 [1/km]
    PhaseKind phase = PhaseKind::Rayleigh;
    double depol = 0.0;           // Rayleigh depolarisation
    std::vector<double> g;        // asymmetry per bin (Henyey-Greenstein, Cornette-Shanks)
};

struct AtmoMedium
{
    double radiusKm = 6371.0;
    double topKm = 100.0;                  // the shell ends here (altitude)
    std::vector<double> wavelengthNm;      // one per bin
    std::vector<double> groundAlbedo;      // Lambert, per bin
    // ln(N(h) / N(0)) of the gas at gasDhKm spacing from 0 to topKm (log-linear in between).
    std::vector<double> gasLnRatio;
    double gasDhKm = 0.0;
    std::vector<Component> components;

    size_t Bins() const { return wavelengthNm.size(); }
    double GasRatio(double h) const;                        // N(h) / N(0)
    double ProfileValue(const Profile& p, double h) const;
    // The coefficients at altitude h, per bin (out has Bins() entries).
    void Extinction(double h, double* out) const;
    double ExtinctionBin(double h, size_t bin) const;
    double ScatteringBin(double h, size_t bin) const;
    // Altitudes where a profile has a kink or a jump (Layer edges), for splitting rays.
    std::vector<double> KinkAltitudes() const;
};

// The vertical optical depth of one component per bin: sigma x integral of its profile
// from 0 to the shell top (adaptive Gauss-Legendre in altitude).
std::vector<double> VerticalDepth(const AtmoMedium& m, const Component& c);
std::vector<double> VerticalDepthTotal(const AtmoMedium& m);

// Integral of a profile over [0, top] (km).
double ProfileColumn(const AtmoMedium& m, const Profile& p);

} // namespace bhr::atmo
