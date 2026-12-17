#pragma once

// Shared CPU quantities. Distances in orbital elements use kilometres,
// while the renderer and display conversions use metres.
namespace bhr::physical {

inline constexpr double kLightSpeed = 299792458.0; // m/s
inline constexpr double kMetersPerAu = 1.495978707e11;
inline constexpr double kMetersPerPc = 3.0856775814913673e16;
inline constexpr double kSolarRadiusKm = 695700.0;
inline constexpr double kSolarMassKg = 1.98847e30;
inline constexpr double kSolarMassMetres = 1476.6250; // GM_sun/c^2
inline constexpr double kGravitySI = 6.67430e-11; // m^3/(kg s^2)
inline constexpr double kGravityKm = kGravitySI / 1e9;

} // namespace bhr::physical
