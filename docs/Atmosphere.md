# Atmosphere

A planet's atmosphere is modelled as a separate layer over the traced radiance:
`L = T * L_background + S`, per wavelength bin. The geodesic trace gives `L_background`;
`T` (transmittance) and `S` (in-scattered sunlight) depend only on the ray's geometry inside the
air and on the atmosphere's parameters. This page describes the CPU part, the `Atmosphere`
library (`Source/Atmosphere`): the parameter model and the double-precision spectral reference
that the GPU tables are checked against.

## Parameter model

`AtmosphereDesc` holds physical inputs (kilometres, pascals, kelvins):

- planet radius and surface gravity, ground albedo;
- surface pressure and temperature, a piecewise-linear temperature profile (layers of lapse
  rate), the dry gas mole fractions (N2, O2, CO2, Ar, H2, He, CH4) and the relative humidity;
- ozone and NO2 columns in Dobson units (Gaussian layer, or exponential for NO2) and an
  artistic extra absorber (optical depth at 680 / 550 / 440 nm);
- two aerosol layers (`AerosolKind`, vertical optical depth at 550 nm, scale height or an
  elevated layer, Angstrom exponent).

`DeriveAtmosphere` turns it into an `AtmoMedium`: 40 wavelengths from 380 to 770 nm (10 nm),
each species as per-wavelength coefficients (1/km) times an altitude profile.

- **Density.** Hydrostatic balance `dP/dh = -rho g(h)`, ideal gas, `g(h) = g0 (R / (R + h))^2`,
  integrated over the temperature layers (Gauss-Legendre, split at layer bases). The table holds
  `ln(N(h) / N(0))`; water vapour from the humidity enters the mean molar mass.
- **Rayleigh.** Per gas `sigma = 24 pi^3 / (lambda^4 N_s^2) ((n^2 - 1) / (n^2 + 2))^2 F_King`
  (Bodhaine et al. 1999), mixed by mole fraction: CO2 scatters about 2.6 times air per molecule,
  H2 about 0.23, He 0.014. The mixture's depolarisation sets the phase function.
- **Absorbers.** Chappuis ozone and NO2 cross-sections (approximate anchor tables, about 10 to
  15 percent) times the column over a profile whose integral is the column exactly.
- **Aerosols.** `tau(lambda) = aod550 (lambda / 550)^-angstrom`, single-scattering albedo and
  asymmetry by kind and wavelength (Cornette-Shanks phase). Humidity swells the scattering by
  `(1 - RH)^-gamma` while the dry core's absorption stays; `gamma` per kind is derived from
  kappa-Koehler growth at 80 percent. Visibility is Koschmieder, `3.912 / sigma_ext(550 nm)`.

Presets: Earth (clear, summer haze, after an eruption, wildfire smoke; the US Standard
Atmosphere 1976 layers), Mars, Titan, Venus above the clouds, an ice giant, thin cold CO2.
Thick atmospheres (Titan, Venus) are beyond what the planned isotropic multiple-scattering
estimate handles well.

## Spectral reference

`AtmoReference.h`: `OpticalDepth` (adaptive Gauss-Legendre in double, split at kinks),
`IntegrateView` (`S = integral T(0, s) q(s) ds` for any source `q`), `SingleScatter` (sunlight
with the planet's shadow and a Lambert ground), `SunTransmittance`. `AtmoMonteCarlo.h`:
`MonteCarloRadiance` (all orders by delta tracking with next-event estimation) and
`TraceSunPhotons` (where the incident sunlight ends up: escaped, ground, medium). Both run on
the thread pool and depend only on seed and path count.

`BinReduce.h` reduces the 40-bin medium to three bins (680, 550, 440 nm) with effective
coefficients that keep each band's mean column transmittance, fits a bin-to-sRGB matrix and
reports the luminance and u'v' error against the spectral reference. See the tests
(`Tests/TestAtmosphereReference.cpp`, `Tests/TestAtmosphereDerive.cpp`) for the checks. The
reduction error per preset (`AtmoReduction.ThreeBinErrorPerPreset`) takes many minutes on the
CPU, so it runs only with `BHR_ATMO_V12=1` and prints its numbers; no limit is asserted yet.
