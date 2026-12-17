#pragma once
// Atmosphere/BinReduce.h - the spectral medium reduced to three bins (680, 550, 440 nm,
// the GPU default), and the measurement of what that costs against the spectral
// reference: sky luminance and u'v' chromaticity per preset, sun elevation and view.

#include "Atmosphere/AtmoReference.h"

#include <array>
#include <vector>

namespace bhr::atmo {

constexpr int kReducedBins = 3;   // red, green, blue

// Per-bin weights: the positive part of the linear sRGB colour-matching functions times the
// solar spectrum, over the 40 spectral bins. weights[b][i].
std::array<std::vector<double>, kReducedBins> BinWeights();

// Irradiance per reduced bin (the weighted mean of the solar spectrum).
std::vector<double> ReducedIrradiance();

// Effective coefficients per bin so that exp(-sigma_eff x column) equals the band's
// weighted mean transmittance over the component's vertical column.
AtmoMedium ReduceToBins(const AtmoMedium& spectral);

using Mat3 = std::array<std::array<double, 3>, 3>;

struct ReductionSample
{
    double sunElevationDeg = 0.0;
    View view;
    double yRef = 0.0;          // reference luminance [W / m^2 / sr, in the Y of the CIE observer]
    double lumRelError = 0.0;   // (Y_bins - Y_ref) / Y_ref
    double uvError = 0.0;       // distance in the u'v' plane
};

struct ReductionReport
{
    Mat3 binToRgb{};
    std::vector<ReductionSample> samples;
    double maxLumErrDay = 0.0, maxUvErrDay = 0.0;           // sun elevation >= 10 deg
    double maxLumErrTwilight = 0.0, maxUvErrTwilight = 0.0; // below
};

// Fits the bin-to-sRGB matrix on the samples and returns the residual errors.
ReductionReport EvaluateReduction(const AtmoMedium& spectral);

// Spectral radiance (40 bins) to linear sRGB (Y of the CIE observer for luminance).
std::array<double, 3> SpectralToLinearSrgb(const std::vector<double>& radiance);

} // namespace bhr::atmo
