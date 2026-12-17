#pragma once
// Atmosphere/AtmoMonteCarlo.h - Monte Carlo path tracing of the spherical shell for all
// scattering orders, one wavelength bin per run (double, delta tracking with next-event
// estimation of the sun, Lambert ground). It shares the medium and the sun depth with the
// quadrature reference, so a one-event run must reproduce SingleScatter. Runs on the
// thread pool; the result depends only on (seed, paths), not on the thread count.

#include "Atmosphere/AtmoMath.h"
#include "Atmosphere/AtmoReference.h"

#include <cstdint>

namespace bhr::atmo {

struct McEstimate
{
    double mean = 0.0;
    double stderr_ = 0.0;   // standard error of the mean
    uint64_t paths = 0;
};

// Radiance of a view ray in the bin, summed over at most `maxEvents` events (each medium
// scattering and each ground reflection counts one). The background beyond the shell is
// not included: this is S, plus the ground's lit radiance times T for a ground ray.
McEstimate MonteCarloRadiance(const Scene& scene, const View& view, size_t bin, int maxEvents,
                              uint64_t paths, uint64_t seed);

// Where the sunlight entering the shell goes (fractions of the incident power, sum 1).
struct PhotonBudget
{
    double escaped = 0.0;         // left through the top again
    double groundAbsorbed = 0.0;
    double mediumAbsorbed = 0.0;
    double lost = 0.0;            // paths cut at the event limit (should be 0)
    double stderrEscaped = 0.0;
    double stderrGround = 0.0;
    double stderrMedium = 0.0;
    uint64_t paths = 0;
};

// Analog forward tracing of photons entering the shell from the sun over the whole
// cross-section disc of the shell (one wavelength bin).
PhotonBudget TraceSunPhotons(const Scene& scene, size_t bin, uint64_t photons, uint64_t seed);

// Samples the scattering angle cosine of a phase function (exact inversion or rejection).
double SamplePhaseCosine(PhaseKind kind, double depol, double g, Pcg32& rng);

} // namespace bhr::atmo
