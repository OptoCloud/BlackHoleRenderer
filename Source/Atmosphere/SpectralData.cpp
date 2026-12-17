#include "Utils/PhysicalConstants.h"
#include "Atmosphere/SpectralData.h"

#include "Atmosphere/AtmoMath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace bhr::atmo {

namespace {

struct GasRow
{
    std::string_view name;
    double molarMass;       // kg / mol
    double refractivity550; // (n - 1) at 0 C, 101325 Pa, 550 nm
};

// Refractivities: polyanskiy refractiveindex.info dispersion formulas (N2, Ar, CO2, H2, He,
// O2 about), methane from the literature value 4.44e-4 (Kaye and Laby, 589 nm), water
// vapour 2.5e-4 (about 0.85 of air).
constexpr std::array<GasRow, kGasCount> kGases{{
    {"N2", 0.0280134, 2.991e-4},
    {"O2", 0.0319988, 2.70e-4},
    {"Ar", 0.039948, 2.824e-4},
    {"CO2", 0.0440095, 4.502e-4},
    {"H2", 0.00201588, 1.393e-4},
    {"He", 0.0040026, 3.495e-5},
    {"CH4", 0.01604246, 4.44e-4},
    {"H2O", 0.01801528, 2.5e-4},
}};

double Interp(const std::pair<double, double>* tab, size_t n, double x)
{
    if (x <= tab[0].first) return tab[0].second;
    if (x >= tab[n - 1].first) return tab[n - 1].second;
    size_t i = 1;
    while (tab[i].first < x) ++i;
    const double t = (x - tab[i - 1].first) / (tab[i].first - tab[i - 1].first);
    return tab[i - 1].second * (1.0 - t) + tab[i].second * t;
}

double Lobe(double l, double mu, double s1, double s2)
{
    const double z = (l - mu) / (l < mu ? s1 : s2);
    return GaussianPeak(z);
}

} // namespace

std::string_view GasName(Gas g) { return kGases[static_cast<size_t>(g)].name; }
double GasMolarMass(Gas g) { return kGases[static_cast<size_t>(g)].molarMass; }

double AirRefractivity15C(double lambdaNm)
{
    const double s2 = 1.0e6 / (lambdaNm * lambdaNm);   // (1 / lambda in um)^2
    return (8060.51 + 2480990.0 / (132.274 - s2) + 17455.7 / (39.32957 - s2)) * 1e-8;
}

double GasRefractivity(Gas g, double lambdaNm)
{
    // Dispersion shape of air, normalised at 550 nm; the 0 C value of air is 288.15 / 273.15
    // times the 15 C one (n - 1 is proportional to the density).
    return kGases[static_cast<size_t>(g)].refractivity550 * AirRefractivity15C(lambdaNm) /
           AirRefractivity15C(550.0);
}

double GasKing(Gas g, double lambdaNm)
{
    const double l = lambdaNm * 1e-3, l2 = l * l;
    switch (g)
    {
    case Gas::N2: return 1.034 + 3.17e-4 / l2;
    case Gas::O2: return 1.096 + 1.385e-3 / l2 + 1.448e-4 / (l2 * l2);
    case Gas::Ar: return 1.0;
    case Gas::CO2: return 1.15;
    case Gas::H2O: return 1.06;
    default: return 1.0;
    }
}

double RayleighCrossSection(Gas g, double lambdaNm)
{
    const double n = 1.0 + GasRefractivity(g, lambdaNm);
    const double n2 = n * n;
    const double lam = lambdaNm * 1e-9;
    const double f = (n2 - 1.0) / (n2 + 2.0);
    return 24.0 * kPi * kPi * kPi * f * f / (lam * lam * lam * lam * kLoschmidt * kLoschmidt) * GasKing(g, lambdaNm);
}

double OzoneCrossSection(double l)
{
    // Chappuis band anchors (cm^2): peaks 5.23e-21 at 603 nm and 4.83e-21 at 575 nm
    // (Chappuis absorption), and the 300 DU optical depths of the design report at 440,
    // 550, 600 and 680 nm; the shoulders between are interpolated (about +-10 %).
    static constexpr std::array<std::pair<double, double>, 15> tab = {{
        {380, 0.2e-22}, {400, 0.8e-22}, {440, 1.6e-22}, {480, 6.0e-22}, {500, 1.4e-21},
        {525, 2.4e-21}, {550, 3.5e-21}, {575, 4.83e-21}, {603, 5.23e-21}, {625, 4.0e-21},
        {650, 2.6e-21}, {680, 1.2e-21}, {700, 6.0e-22}, {740, 1.5e-22}, {780, 0.6e-22}}};
    return Interp(tab.data(), tab.size(), l);
}

double No2CrossSection(double l)
{
    // Broad band peaking near 400 to 415 nm (about 7e-19 cm^2) falling to the red; anchors
    // from the published spectrum, about +-15 %.
    static constexpr std::array<std::pair<double, double>, 11> tab = {{
        {380, 4.8e-19}, {400, 6.5e-19}, {413, 7.0e-19}, {440, 5.3e-19}, {480, 3.2e-19},
        {520, 1.9e-19}, {560, 1.3e-19}, {600, 0.9e-19}, {650, 0.4e-19}, {700, 0.15e-19},
        {780, 0.02e-19}}};
    return Interp(tab.data(), tab.size(), l);
}

double SolarIrradiance(double lambdaNm)
{
    const double T = 5772.0, h = 6.62607015e-34, c = physical::kLightSpeed, k = kBoltzmann, sigma = 5.670374419e-8;
    const double lam = lambdaNm * 1e-9;
    const double B = 2.0 * h * c * c / (std::pow(lam, 5) * (std::exp(h * c / (lam * k * T)) - 1.0));   // W / sr / m^2 / m
    return 1361.0 * kPi * B / (sigma * T * T * T * T) * 1e-9;
}

Xyz CieObserver(double l)
{
    return {1.056 * Lobe(l, 599.8, 37.9, 31.0) + 0.362 * Lobe(l, 442.0, 16.0, 26.7) - 0.065 * Lobe(l, 501.1, 20.4, 26.2),
            0.821 * Lobe(l, 568.8, 46.9, 40.5) + 0.286 * Lobe(l, 530.9, 16.3, 31.1),
            1.217 * Lobe(l, 437.0, 11.8, 36.0) + 0.681 * Lobe(l, 459.0, 26.0, 13.8)};
}

std::array<double, 3> XyzToLinearSrgb(const Xyz& c)
{
    return {3.2404542 * c.x - 1.5371385 * c.y - 0.4985314 * c.z,
            -0.9692660 * c.x + 1.8760108 * c.y + 0.0415560 * c.z,
            0.0556434 * c.x - 0.2040259 * c.y + 1.0572252 * c.z};
}

Xyz LinearSrgbToXyz(const std::array<double, 3>& c)
{
    return {0.4124564 * c[0] + 0.3575761 * c[1] + 0.1804375 * c[2],
            0.2126729 * c[0] + 0.7151522 * c[1] + 0.0721750 * c[2],
            0.0193339 * c[0] + 0.1191920 * c[1] + 0.9503041 * c[2]};
}

std::array<double, 2> UvPrime(const Xyz& c)
{
    const double d = c.x + 15.0 * c.y + 3.0 * c.z;
    if (d <= 0.0) return {0.0, 0.0};
    return {4.0 * c.x / d, 9.0 * c.y / d};
}

} // namespace bhr::atmo
