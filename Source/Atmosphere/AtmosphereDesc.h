#pragma once
// Atmosphere/AtmosphereDesc.h - what the user edits: planet, gas mix, temperature layers,
// humidity, absorbers and aerosols in physical units. DeriveAtmosphere (Derive.h) turns it
// into the spectral medium of AtmoReference.h; Presets.h fills it for Earth and others.

#include <array>
#include <string_view>

namespace bhr::atmo {

// Piecewise-linear temperature: the layer starting at baseKm has the lapse rate up to the
// next layer's base. The first layer starts at 0.
struct TemperatureLayer
{
    double baseKm = 0.0;
    double lapseKPerKm = 0.0;   // dT/dh (negative: cooling with height)
};

struct GasMix   // mole fractions of the dry gas; normalised on use
{
    double n2 = 0.0, o2 = 0.0, co2 = 0.0, ar = 0.0, h2 = 0.0, he = 0.0, ch4 = 0.0;
};

// Column in Dobson units with a Gaussian profile (peak, sigma) or, with peakKm = 0, an
// exponential one of scale widthKm from the ground (NO2 in the boundary layer).
struct AbsorberLayer
{
    double columnDU = 0.0;
    double peakKm = 0.0;
    double widthKm = 0.0;
};

enum class AerosolKind
{
    None, ContinentalClean, ContinentalAverage, ContinentalPolluted, Urban, Maritime, DesertDust,
    Smoke, VolcanicSulfate, MarsDust, TholinHaze, WaterDroplets, Custom,
};
constexpr int kAerosolKindCount = 13;

// Physical data of a kind: single-scattering albedo at 440 / 550 / 680 nm, asymmetry at
// the same, Angstrom exponent, hygroscopic growth exponent, default scale height.
struct AerosolKindData
{
    std::string_view name;
    std::array<double, 3> ssa;
    std::array<double, 3> g;
    double angstrom;
    double hygroscopicGamma;
    double scaleHeightKm;
};
const AerosolKindData& AerosolKindInfo(AerosolKind k);

struct AerosolLayer
{
    AerosolKind kind = AerosolKind::None;
    double aod550 = 0.0;          // vertical optical depth of the dry aerosol at 550 nm
    double scaleHeightKm = 0.0;   // 0: the kind's default
    double baseKm = 0.0;          // base and top of an elevated layer (uniform); 0, 0 = exponential
    double topKm = 0.0;
    double angstrom = -1.0;       // < 0: the kind's value
    // Custom kind (or an override when overrideOptics): per-band ssa and g at 440 / 550 / 680 nm.
    bool overrideOptics = false;
    std::array<double, 3> ssa{1.0, 1.0, 1.0};
    std::array<double, 3> g{0.7, 0.7, 0.7};
};

struct AtmosphereDesc
{
    // Planet.
    double radiusKm = 6371.0;
    double surfaceGravity = 9.80665;   // m / s^2
    std::array<double, 3> groundAlbedoRgb{0.3, 0.3, 0.3};   // at 680, 550, 440 nm
    // Gas.
    double surfacePressurePa = 101325.0;
    double surfaceTempK = 288.15;
    std::array<TemperatureLayer, 8> temperature{};
    int temperatureLayers = 1;
    GasMix gas;
    double relativeHumidity = 0.0;      // 0..1 at the surface
    double vapourScaleHeightKm = 2.0;
    // Absorbers.
    AbsorberLayer ozone;
    AbsorberLayer no2;
    std::array<double, 3> extraDepthRgb{0.0, 0.0, 0.0};   // vertical optical depth at 680 / 550 / 440 nm
    double extraScaleHeightKm = 8.0;                      // (methane bands, tholin, artistic)
    // Aerosols: one low haze, one free layer.
    std::array<AerosolLayer, 2> aerosol{};
    // Top of the tables (0: 12 gas scale heights at the surface).
    double topKm = 0.0;
};

} // namespace bhr::atmo
