#pragma once
// Atmosphere/AtmoReference.h - the double-precision spectral reference of the atmosphere:
// ray geometry in the spherical shell, optical depth by adaptive quadrature, the view
// integral L = T L_background + S with a caller-supplied source, and single scattering
// with the planet's shadow. This is the ground truth the GPU tables and the three-bin
// reduction are compared with (AtmoMonteCarlo.h adds all scattering orders).
//
// Planet frame: the centre is the origin, the observer is on +z at radius R + altitude.
// A view direction is (sin zenith cos az, sin zenith sin az, cos zenith); the sun is in
// the x-z plane at elevation e above the observer's horizon: (cos e, 0, sin e); the
// azimuth of a view is measured from the sun's. Sunlight is parallel at the planet.

#include "Atmosphere/AtmoProfile.h"

#include <functional>
#include <vector>

#include <glm/glm.hpp>

namespace bhr::atmo {

using DVec3 = glm::dvec3;

constexpr size_t kMaxBins = 64;

struct View
{
    double altitudeKm = 0.0;
    double zenithRad = 0.0;
    double azimuthRad = 0.0;
};

struct Scene
{
    const AtmoMedium* medium = nullptr;
    double sunElevationRad = 0.0;
    std::vector<double> irradiance;   // top of the atmosphere, per bin [W / m^2 / nm]
    DVec3 SunDir() const;
};

// A ray inside the shell: o + s d, s in [s0, s1]; hitsGround when s1 is on the planet.
struct RayGeom
{
    DVec3 o{0.0}, d{0.0, 0.0, 1.0};
    double s0 = 0.0, s1 = 0.0;
    bool hitsGround = false;
    bool inside = false;   // the ray meets the shell at all
};

DVec3 ObserverPos(const AtmoMedium& m, const View& v);
DVec3 ViewDir(const View& v);
double AltitudeAt(const AtmoMedium& m, const DVec3& p);
RayGeom MakeRay(const AtmoMedium& m, const DVec3& o, const DVec3& d);

// Optical depth per bin along o + s d from a to b (out has Bins() entries). Adaptive
// Gauss-Legendre, split at the ray's kinks; relative tolerance rtol on every bin.
void OpticalDepth(const AtmoMedium& m, const DVec3& o, const DVec3& d, double a, double b,
                  double rtol, double* out);

// Optical depth from p along the sun direction to the top of the shell. False when the
// planet blocks the ray (out is then left unset).
bool SunDepth(const AtmoMedium& m, const DVec3& p, const DVec3& sun, double rtol, double* out);

struct IntegrateOptions
{
    double rtol = 1e-6;       // relative tolerance of the source integral; the depths use rtol / 100
    int midpointSteps = 0;    // > 0: plain midpoint rule with this many steps over the whole path
    std::vector<double> extraBreaks;   // more ray parameters to split at (shadow edges)
};

struct ViewResult
{
    std::vector<double> transmittance;   // T(0, s1) per bin
    std::vector<double> scattered;       // S = integral T(0, s) q(s) ds
    std::vector<double> ground;          // radiance leaving the ground point (single scatter only)
    bool hitsGround = false;
    double pathKm = 0.0;
};

// q(p, h, out): source radiance per km at the point, per bin.
using SourceFn = std::function<void(const DVec3& p, double h, double* out)>;
ViewResult IntegrateView(const AtmoMedium& m, const RayGeom& ray, const SourceFn& q,
                         const IntegrateOptions& opt);

// Single scattering of the sun along a view, the planet's shadow included. For a ray that
// hits the ground, `ground` is the directly lit Lambert radiance there (before T).
ViewResult SingleScatter(const Scene& scene, const View& view, const IntegrateOptions& opt = {});

// Radiance of the view: T L_background + S (L_background = ground for a ground ray).
std::vector<double> Radiance(const ViewResult& r, const std::vector<double>& background);

// Sun disc transmittance at the observer (0 when below the horizon of a blocked sun).
std::vector<double> SunTransmittance(const Scene& scene, double altitudeKm);

// The scattering source of sunlight per km at p, per bin (phase function, sun depth and
// the planet's shadow); false when the point is in shadow. Used by SingleScatter and the
// Monte Carlo's first-order check.
bool SunScatterSource(const Scene& scene, const DVec3& p, const DVec3& viewDir, double* q,
                      double depthRtol = 1e-10);

} // namespace bhr::atmo
