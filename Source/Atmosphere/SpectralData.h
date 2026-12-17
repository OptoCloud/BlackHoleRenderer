#pragma once
// Atmosphere/SpectralData.h - the physical data behind the parameter model: gas
// refractivities, King factors and Rayleigh cross-sections (Bodhaine et al. 1999), the
// ozone and NO2 cross-sections, a blackbody solar spectrum, the CIE observer (Wyman
// et al. 2013 multi-lobe fit) and the XYZ to linear sRGB conversion. Double, host only.

#include <array>
#include <string_view>

namespace bhr::atmo {

enum class Gas { N2, O2, Ar, CO2, H2, He, CH4, H2O };
constexpr int kGasCount = 8;

std::string_view GasName(Gas g);
double GasMolarMass(Gas g);                  // kg / mol

// Air, 15 C and 1013.25 hPa, Peck and Reeder 1972 (the dispersion of every gas below is
// scaled from it): n - 1 at the wavelength.
double AirRefractivity15C(double lambdaNm);
// (n - 1) of the gas at 0 C and 101325 Pa.
double GasRefractivity(Gas g, double lambdaNm);
// King correction factor (Bates 1984 / Bodhaine 1999), wavelength in nm.
double GasKing(Gas g, double lambdaNm);
// Rayleigh cross-section per molecule [m^2]: 24 pi^3 / (lambda^4 N_s^2) ((n^2 - 1) / (n^2 + 2))^2 F.
double RayleighCrossSection(Gas g, double lambdaNm);

constexpr double kLoschmidt = 2.686780111798444e25;   // molecules / m^3 at 0 C and 101325 Pa
constexpr double kBoltzmann = 1.380649e-23;
constexpr double kAvogadro = 6.02214076e23;
constexpr double kDobson = 2.686780e16;               // molecules / cm^2 per Dobson unit

double OzoneCrossSection(double lambdaNm);   // cm^2 (Chappuis band)
double No2CrossSection(double lambdaNm);     // cm^2

// Solar irradiance at the top of the atmosphere [W / m^2 / nm]: a 5772 K blackbody scaled
// to the total solar irradiance 1361 W / m^2.
double SolarIrradiance(double lambdaNm);

struct Xyz { double x, y, z; };
Xyz CieObserver(double lambdaNm);            // x-bar, y-bar, z-bar (Wyman, Sloan, Shirley 2013)
std::array<double, 3> XyzToLinearSrgb(const Xyz& c);
Xyz LinearSrgbToXyz(const std::array<double, 3>& rgb);
std::array<double, 2> UvPrime(const Xyz& c); // CIE 1976 u', v'

} // namespace bhr::atmo
