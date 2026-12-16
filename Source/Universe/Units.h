#pragma once

// Universe/Units.h - display units for distances and speeds (HUD, status bar, readouts).
// No GUI and no GPU, so it is unit-tested (Tests/TestUnits.cpp).
//
// The scene works in geometric units: lengths in M = G M_bh / c^2 (world units are
// M / params.mass), speeds as fractions of c. A physical length needs the hole's mass in
// solar masses (BlackHoleParams::bhLog10SolarMass): 1 M = 1476.6 m x M_bh / M_sun.
// "M" (upper case) is that geometric unit; "m" is the metre.

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bhr::units {

enum class Dist : int { Auto = 0, Geometric, Metre, Kilometre, AU, LightYear, Parsec, Kiloparsec, Megaparsec,
                       Gigaparsec, Count };   // append only: saved settings store the index
enum class Speed : int { Auto = 0, C, KmPerS, MPerS, KmPerH, Count };

constexpr double kC          = 299792458.0;          // m/s
constexpr double kAU         = 1.495978707e11;       // m
constexpr double kLightYear  = kC * 86400.0 * 365.25;
constexpr double kParsec     = 3.0856775814913673e16;
constexpr double kGeomMetres = 1476.6250;            // G M_sun / c^2 in metres

// Labels for the settings combo boxes (index = enum value).
inline const char* const* DistNames()
{
    static const char* const n[] = {"Auto", "M (GM/c^2 of the hole)", "m", "km", "AU", "light-years", "parsecs",
                                     "kiloparsecs", "megaparsecs", "gigaparsecs"};
    static_assert(sizeof(n) / sizeof(n[0]) == static_cast<size_t>(Dist::Count), "one label per unit");
    return n;
}
inline const char* const* SpeedNames()
{
    static const char* const n[] = {"Auto", "c", "km/s", "m/s", "km/h"};
    static_assert(sizeof(n) / sizeof(n[0]) == static_cast<size_t>(Speed::Count), "one label per unit");
    return n;
}

// Metres in one M for a hole of 10^log10SolarMass solar masses.
inline double MetresPerM(double log10SolarMass) { return kGeomMetres * std::pow(10.0, log10SolarMass); }

struct Value
{
    double      v;      // in `unit`
    const char* unit;   // short label: "M", "m", "km", "AU", "LY", "pc", "kpc", "Mpc", "Gpc", "c", "km/s", "m/s", "km/h"
    double      scale;  // metres (or m/s) per unit; v = input / scale. 0 for geometric M
};

// A distance given in M, shown in `u`. Auto keeps M close to the hole (below 1000 M, where
// the physics reads in M) and otherwise picks the physical unit that gives a readable number:
// LY below 1 LY (about 0.3 pc), then pc, kpc, Mpc and Gpc in steps of 1000.
inline Value ToDist(double inM, double metresPerM, Dist u)
{
    const double m = inM * metresPerM;
    if (u == Dist::Auto)
    {
        const double a = std::abs(m);
        if (std::abs(inM) < 1000.0)      u = Dist::Geometric;
        else if (a < 1e3)                u = Dist::Metre;
        else if (a < 0.01 * kAU)         u = Dist::Kilometre;
        else if (a < 0.1 * kLightYear)   u = Dist::AU;
        else if (a < kLightYear)         u = Dist::LightYear;
        else if (a < 1e3 * kParsec)      u = Dist::Parsec;
        else if (a < 1e6 * kParsec)      u = Dist::Kiloparsec;
        else if (a < 1e9 * kParsec)      u = Dist::Megaparsec;
        else                             u = Dist::Gigaparsec;
    }
    switch (u)
    {
    case Dist::Metre:       return {m, "m", 1.0};
    case Dist::Kilometre:   return {m / 1e3, "km", 1e3};
    case Dist::AU:          return {m / kAU, "AU", kAU};
    case Dist::LightYear:   return {m / kLightYear, "LY", kLightYear};
    case Dist::Parsec:      return {m / kParsec, "pc", kParsec};
    case Dist::Kiloparsec:  return {m / (1e3 * kParsec), "kpc", 1e3 * kParsec};
    case Dist::Megaparsec:  return {m / (1e6 * kParsec), "Mpc", 1e6 * kParsec};
    case Dist::Gigaparsec:  return {m / (1e9 * kParsec), "Gpc", 1e9 * kParsec};
    default:                return {inM, "M", 0.0};
    }
}

// A speed given in c, shown in `u`. Auto: c from 1 % of light speed, then km/s, then m/s.
inline Value ToSpeed(double inC, Speed u)
{
    const double ms = inC * kC;
    if (u == Speed::Auto)
    {
        const double a = std::abs(inC);
        u = a >= 0.01 ? Speed::C : a * kC >= 1e3 ? Speed::KmPerS : Speed::MPerS;
    }
    switch (u)
    {
    case Speed::KmPerS: return {ms / 1e3, "km/s", 1e3};
    case Speed::MPerS:  return {ms, "m/s", 1.0};
    case Speed::KmPerH: return {ms / (1e3 / 3600.0), "km/h", 1e3 / 3600.0};
    default:            return {inC, "c", kC};
    }
}

// About four significant digits, without an exponent up to 10 million.
inline void Format(char* buf, size_t n, double v)
{
    const double a = std::abs(v);
    if (a == 0.0)          std::snprintf(buf, n, "0");
    else if (a >= 1e7 || a < 1e-4) std::snprintf(buf, n, "%.3e", v);
    else if (a >= 1000.0)  std::snprintf(buf, n, "%.0f", v);
    else if (a >= 100.0)   std::snprintf(buf, n, "%.1f", v);
    else if (a >= 10.0)    std::snprintf(buf, n, "%.2f", v);
    else if (a >= 1.0)     std::snprintf(buf, n, "%.3f", v);
    else                   std::snprintf(buf, n, "%.4f", v);
}

// A fraction of light speed v < 1, given with its deficit eps = 1 - v computed accurately
// (near c, 1 - v from v itself has no digits left). Shows every leading 9 plus two more
// digits, TRUNCATED, so it never rounds up to 1: 0.9996 -> "0.99960", 1 - 1.23e-7 ->
// "0.99999987". Past 13 nines: "1 - 3.2e-15". Below 0.9 it is the plain 4-decimal form.
inline void FormatFractionOfC(char* buf, size_t n, double v, double eps)
{
    if (!(eps < 0.1) || !(eps > 0.0))
    {
        std::snprintf(buf, n, "%.4f", std::floor(std::min(v, 1.0 - 1e-12) * 1e4) / 1e4);
        return;
    }
    const int nines = static_cast<int>(std::floor(-std::log10(eps)));
    if (nines > 13)
    {
        std::snprintf(buf, n, "1 - %.1e", eps);
        return;
    }
    // The two digits after the nines: v * 10^(nines+2) truncated is 10^(nines+2) - ceil(eps 10^(nines+2)).
    int m = static_cast<int>(std::ceil(eps * std::pow(10.0, nines + 2) - 1e-9));
    m = std::clamp(m, 10, 100);
    char nn[16];
    int i = 0;
    for (; i < nines && i < 15; ++i) nn[i] = '9';
    nn[i] = 0;
    std::snprintf(buf, n, "0.%s%02d", nn, 100 - m);
}

// 1 - v from the Lorentz factor, without cancellation: 1 / (gamma^2 (1 + v)).
inline double SpeedDeficitFromGamma(double gamma)
{
    if (!(gamma > 1.0)) return 1.0;
    const double v = std::sqrt(std::max(1.0 - 1.0 / (gamma * gamma), 0.0));
    return 1.0 / (gamma * gamma * (1.0 + v));
}

// "12.34 km" etc.
inline void FormatWithUnit(char* buf, size_t n, const Value& q)
{
    char num[48];
    Format(num, sizeof(num), q.v);
    std::snprintf(buf, n, "%s %s", num, q.unit);
}

} // namespace bhr::units
