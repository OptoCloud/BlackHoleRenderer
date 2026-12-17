// Atmosphere spectral reference (Source/Atmosphere): optical depth against closed forms and an
// independent Chapman integral, phase normalisation, convergence order of the single scattering,
// Monte Carlo against the quadrature, the furnace identity and the photon budget. Tolerances
// come from the quadrature order or the Monte Carlo standard error, never tuned.

#include "Atmosphere/AtmoMath.h"
#include "Atmosphere/AtmoMonteCarlo.h"
#include "Atmosphere/AtmoReference.h"

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <limits>
#include <stdexcept>

using namespace bhr::atmo;

namespace {

constexpr double kR = 6371.0;

// One-bin medium (550 nm): a Rayleigh-like exponential layer of scale height H.
AtmoMedium ExpMedium(double H, double beta, double top, double ssa = 1.0, double albedo = 0.0)
{
    AtmoMedium m;
    m.radiusKm = kR;
    m.topKm = top;
    m.wavelengthNm = {550.0};
    m.groundAlbedo = {albedo};
    Component c;
    c.name = "gas";
    c.profile = {ProfileKind::Exponential, H, 0.0, 0.0};
    c.sigmaS = {beta * ssa};
    c.sigmaA = {beta * (1.0 - ssa)};
    c.phase = PhaseKind::Rayleigh;
    m.components.push_back(c);
    return m;
}

// Independent composite Gauss-Legendre (written here, 16 nodes from the library's rule is
// only math; the integrands are the test's own).
double Quad(const std::function<double(double)>& f, double a, double b, int panels)
{
    const GaussLegendre& gl = GaussLegendreRule(16);
    double sum = 0.0;
    const double w = (b - a) / panels;
    for (int p = 0; p < panels; ++p)
    {
        const double mid = a + (p + 0.5) * w;
        for (int i = 0; i < gl.n; ++i)
            sum += gl.w[static_cast<size_t>(i)] * f(mid + 0.5 * w * gl.x[static_cast<size_t>(i)]) * 0.5 * w;
    }
    return sum;
}

// Chapman function by its defining integral, x = (R + h) / H, zenith angle z (radians).
double Chapman(double x, double z)
{
    // The integrand is below exp(-45) once the radius is 45 scale heights up.
    const double c = std::cos(z), uMax = std::sqrt((x + 45.0) * (x + 45.0) - x * x * (1.0 - c * c)) - x * c;
    return Quad([&](double u) { return std::exp(-(std::sqrt(x * x + u * u + 2.0 * x * u * c) - x)); },
                0.0, uMax, 1500);
}

} // namespace

TEST(AtmoMath, GaussLegendreExactForPolynomials)
{
    // An n-point rule integrates degree 2n - 1 exactly: x^14 over [-1, 1] is 2/15 for n = 8.
    const GaussLegendre& gl = GaussLegendreRule(8);
    double s = 0.0, w = 0.0;
    for (int i = 0; i < gl.n; ++i)
    {
        s += gl.w[static_cast<size_t>(i)] * std::pow(gl.x[static_cast<size_t>(i)], 14);
        w += gl.w[static_cast<size_t>(i)];
    }
    EXPECT_NEAR(s, 2.0 / 15.0, 1e-14);
    EXPECT_NEAR(w, 2.0, 1e-14);
}

TEST(AtmoMath, QuadratureMapsShiftedAndReversedIntervals)
{
    // t = (h - 3) / 4 maps [3, 7] to [0, 1]. The highest exact degree
    // for n nodes is 2n - 1, so the integral is 4 / (2n).
    for (int n : {1, 8, 16, 64})
    {
        const auto& gl = GaussLegendreRule(n);
        auto f = [n](double h) { return std::pow((h - 3.0) / 4.0, 2 * n - 1); };
        // Allow roundoff from mapping, powers and summing up to 64 terms.
        const double tol = 8.0 * n * std::numeric_limits<double>::epsilon();
        EXPECT_NEAR(gl.Integrate(3.0, 7.0, f), 2.0 / n, tol);
        EXPECT_NEAR(gl.Integrate(7.0, 3.0, f), -2.0 / n, tol);
        EXPECT_EQ(gl.Integrate(3.0, 3.0, f), 0.0);
    }
}

TEST(AtmoMath, QuadratureRejectsOrdersOutsideStorage)
{
    EXPECT_THROW(GaussLegendreRule(0), std::invalid_argument);
    EXPECT_THROW(GaussLegendreRule(65), std::invalid_argument);
}

TEST(AtmoMath, PhaseFunctionsNormalisedAndFirstMoment)
{
    auto integrate = [](const std::function<double(double)>& p, double moment)
    {
        // 2 pi integral over mu with panels fine enough for the g = 0.9 forward peak.
        return 2.0 * kPi * Quad([&](double mu) { return p(mu) * std::pow(mu, moment); }, -1.0, 1.0, 2000);
    };
    for (double rho : {0.0, 0.028, 0.1})
    {
        EXPECT_NEAR(integrate([&](double mu) { return PhaseRayleigh(mu, rho); }, 0), 1.0, 1e-12);
        EXPECT_NEAR(integrate([&](double mu) { return PhaseRayleigh(mu, rho); }, 1), 0.0, 1e-12);
    }
    for (double g : {0.0, 0.3, 0.7, 0.9})
    {
        EXPECT_NEAR(integrate([&](double mu) { return PhaseHG(mu, g); }, 0), 1.0, 1e-9);
        EXPECT_NEAR(integrate([&](double mu) { return PhaseHG(mu, g); }, 1), g, 1e-9);
        EXPECT_NEAR(integrate([&](double mu) { return PhaseCornetteShanks(mu, g); }, 0), 1.0, 1e-9);
    }
    // King factor and depolarisation are inverse maps; air: F = 1.049 -> rho about 0.028.
    EXPECT_NEAR(KingFromDepol(DepolFromKing(1.049)), 1.049, 1e-14);
    EXPECT_NEAR(DepolFromKing(1.049), 0.0286, 5e-4);
}

TEST(AtmoMath, SampledPhaseMatchesTheFirstTwoMoments)
{
    // Monte Carlo of the sampler: mean cosine g, mean cosine^2 from the density (3 sigma).
    Pcg32 rng(7);
    const int n = 400000;
    for (PhaseKind k : {PhaseKind::HenyeyGreenstein, PhaseKind::CornetteShanks, PhaseKind::Rayleigh})
    {
        const double g = k == PhaseKind::Rayleigh ? 0.0 : 0.7, rho = 0.03;
        double s1 = 0.0, s2 = 0.0, q1 = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double mu = SamplePhaseCosine(k, rho, g, rng);
            s1 += mu;
            s2 += mu * mu;
            q1 += mu * mu * mu * mu;
        }
        auto moment = [&](double p) {
            return 2.0 * kPi * Quad([&](double mu)
            {
                const double ph = k == PhaseKind::HenyeyGreenstein ? PhaseHG(mu, g)
                                : k == PhaseKind::CornetteShanks ? PhaseCornetteShanks(mu, g)
                                                                 : PhaseRayleigh(mu, rho);
                return ph * std::pow(mu, p);
            }, -1.0, 1.0, 2000);
        };
        const double e1 = moment(1), e2 = moment(2), e4 = moment(4);
        const double sd1 = std::sqrt((e2 - e1 * e1) / n), sd2 = std::sqrt((e4 - e2 * e2) / n);
        EXPECT_NEAR(s1 / n, e1, 3.0 * sd1) << static_cast<int>(k);
        EXPECT_NEAR(s2 / n, e2, 3.0 * sd2) << static_cast<int>(k);
    }
}

TEST(AtmoReference, VerticalDepthOfAnExponentialLayer)
{
    // tau = beta H (1 - exp(-Htop / H)); exact for the integrand, quadrature error only.
    for (double H : {1.2, 8.0, 40.0})
    {
        const double beta = 0.05, top = 100.0;
        const AtmoMedium m = ExpMedium(H, beta, top);
        double tau = 0.0;
        OpticalDepth(m, {0.0, 0.0, kR}, {0.0, 0.0, 1.0}, 0.0, top, 1e-12, &tau);
        EXPECT_NEAR(tau / (beta * H * (1.0 - std::exp(-top / H))), 1.0, 1e-10) << "H=" << H;
        EXPECT_NEAR(VerticalDepth(m, m.components[0])[0], beta * H * (1.0 - std::exp(-top / H)), 1e-10);
    }
}

TEST(AtmoReference, SlantDepthAgainstTheChapmanIntegral)
{
    // tau(z) = beta H ch(x, z) for an exponential atmosphere with x = R / H, ray to infinity
    // (the shell top at 40 H: the cut-off is exp(-40)).
    for (double x : {300.0, 1500.0, 6000.0})
    {
        const double H = kR / x, beta = 0.01;
        const AtmoMedium m = ExpMedium(H, beta, 40.0 * H);
        for (double zDeg : {0.0, 30.0, 60.0, 80.0, 88.0, 90.0})
        {
            const double z = zDeg * kPi / 180.0;
            const DVec3 o{0.0, 0.0, kR}, d{std::sin(z), 0.0, std::cos(z)};
            const RayGeom g = MakeRay(m, o, d);
            ASSERT_TRUE(g.inside);
            double tau = 0.0;
            OpticalDepth(m, o, d, g.s0, g.s1, 1e-12, &tau);
            const double ref = beta * H * Chapman(x, z);
            EXPECT_NEAR(tau / ref, 1.0, 2e-8) << "x=" << x << " z=" << zDeg;
        }
    }
}

TEST(AtmoReference, HorizonDepthApproachesTheChapmanAsymptote)
{
    // ch(x, 90 deg) = x exp(x) K1(x) = sqrt(pi x / 2) (1 + 3 / (8 x) - 15 / (128 x^2) + O(x^-3)):
    // the leading term is within 0.5 / x, and three terms within 0.11 / x^3.
    for (double x : {300.0, 1500.0, 6000.0})
    {
        const double H = kR / x, beta = 0.01;
        const AtmoMedium m = ExpMedium(H, beta, 40.0 * H);
        const DVec3 o{0.0, 0.0, kR}, d{1.0, 0.0, 0.0};
        const RayGeom g = MakeRay(m, o, d);
        double tau = 0.0;
        OpticalDepth(m, o, d, g.s0, g.s1, 1e-12, &tau);
        const double ch = tau / (beta * H), lead = std::sqrt(kPi * x / 2.0);
        EXPECT_LT(std::abs(ch / lead - 1.0), 0.5 / x) << x;
        const double series = lead * (1.0 + 3.0 / (8.0 * x) - 15.0 / (128.0 * x * x));
        EXPECT_LT(std::abs(ch / series - 1.0), 0.11 / (x * x * x) + 2e-8) << x;
    }
}

namespace {

AtmoMedium SkyMedium(double ssaAerosol, double albedo, double betaR = 0.012, double betaA = 0.02)
{
    AtmoMedium m = ExpMedium(8.0, betaR, 100.0, 1.0, albedo);
    Component a;
    a.name = "haze";
    a.profile = {ProfileKind::Exponential, 1.5, 0.0, 0.0};
    a.sigmaS = {betaA * ssaAerosol};
    a.sigmaA = {betaA * (1.0 - ssaAerosol)};
    a.phase = PhaseKind::CornetteShanks;
    a.g = {0.7};
    m.components.push_back(a);
    return m;
}

Scene MakeScene(const AtmoMedium& m, double sunDeg)
{
    Scene s;
    s.medium = &m;
    s.sunElevationRad = sunDeg * kPi / 180.0;
    s.irradiance = {1.0};
    return s;
}

} // namespace

TEST(AtmoReference, SingleScatteringConvergesSecondOrderInTheStepCount)
{
    // The midpoint rule's error is c / N^2: halving the step must cut it 4x. The reference is
    // the adaptive quadrature at rtol 1e-9, far below the midpoint errors.
    const AtmoMedium m = SkyMedium(0.9, 0.0);
    const Scene sc = MakeScene(m, 60.0);
    const View v{0.0, 30.0 * kPi / 180.0, 80.0 * kPi / 180.0};
    IntegrateOptions tight;
    tight.rtol = 1e-9;
    const double ref = SingleScatter(sc, v, tight).scattered[0];
    ASSERT_GT(ref, 0.0);
    double err[3];
    int i = 0;
    for (int n : {64, 128, 256})
    {
        IntegrateOptions opt;
        opt.midpointSteps = n;
        err[i++] = std::abs(SingleScatter(sc, v, opt).scattered[0] - ref);
    }
    EXPECT_NEAR(err[0] / err[1], 4.0, 0.25);
    EXPECT_NEAR(err[1] / err[2], 4.0, 0.15);
    EXPECT_LT(err[2] / ref, 1e-3);
}

TEST(AtmoReference, MonteCarloOneEventReproducesSingleScattering)
{
    // All views are for the same medium; the quadrature includes the planet's shadow and the
    // lit ground, the Monte Carlo has neither built in (3 sigma).
    const AtmoMedium thin = SkyMedium(0.9, 0.3);
    struct Case { double sun, zen, az; };
    const Case cases[] = {{20.0, 60.0, 40.0}, {5.0, 85.0, 170.0}, {-2.0, 80.0, 180.0}, {35.0, 120.0, 90.0}, {0.0, 89.0, 0.0}};
    uint64_t seed = 11;
    for (const Case& c : cases)
    {
        const Scene sc = MakeScene(thin, c.sun);
        const View v{0.0, c.zen * kPi / 180.0, c.az * kPi / 180.0};
        const ViewResult q = SingleScatter(sc, v);
        const double ref = q.scattered[0] + q.transmittance[0] * q.ground[0];
        const McEstimate e = MonteCarloRadiance(sc, v, 0, 1, 600000, seed++);
        EXPECT_NEAR(e.mean, ref, 3.0 * e.stderr_) << "sun " << c.sun << " zen " << c.zen;
        EXPECT_LT(e.stderr_, 0.05 * ref + 1e-12) << "estimate too noisy to mean anything";
    }
}

TEST(AtmoReference, FurnaceIdentityTransmittanceTimesRadiancePlusSourceIsRadiance)
{
    // A uniform field L: the source function equals L at every order, so with no absorption
    // q = sigma_s L and T L + S = L for escaping rays (background L) and ground rays (ground L).
    const AtmoMedium m = SkyMedium(1.0, 0.0);
    const double L = 3.7;
    const SourceFn q = [&](const DVec3&, double h, double* out) { out[0] = m.ScatteringBin(h, 0) * L; };
    struct Case { double alt, zen; };
    for (const Case& c : {Case{0.0, 20.0}, Case{0.0, 89.5}, Case{0.0, 120.0}, Case{5.0, 95.0}, Case{50.0, 60.0}, Case{50.0, 150.0}})
    {
        const View v{c.alt, c.zen * kPi / 180.0, 0.0};
        const RayGeom g = MakeRay(m, ObserverPos(m, v), ViewDir(v));
        const ViewResult r = IntegrateView(m, g, q, {});
        EXPECT_NEAR(r.transmittance[0] * L + r.scattered[0], L, 2e-8 * L) << c.alt << " " << c.zen;
    }
}

TEST(AtmoReference, PhotonBudgetConservesEnergy)
{
    const uint64_t n = 300000;
    {   // Conservative medium over a black ground: nothing absorbed in the air, no leaks.
        const AtmoMedium m = SkyMedium(1.0, 0.0, 0.02, 0.0);
        const Scene sc = MakeScene(m, 30.0);
        const PhotonBudget b = TraceSunPhotons(sc, 0, n, 5);
        EXPECT_EQ(b.lost, 0.0);
        EXPECT_EQ(b.mediumAbsorbed, 0.0);
        EXPECT_NEAR(b.escaped + b.groundAbsorbed, 1.0, 1e-12);
        EXPECT_GT(b.groundAbsorbed, 0.5);   // most of the disc hits the planet
    }
    {   // A white Lambert ground and a conservative medium: every photon leaves again.
        const AtmoMedium m = SkyMedium(1.0, 1.0, 0.02, 0.0);
        const Scene sc = MakeScene(m, 30.0);
        const PhotonBudget b = TraceSunPhotons(sc, 0, 100000, 6);
        EXPECT_EQ(b.lost, 0.0);
        EXPECT_EQ(b.groundAbsorbed, 0.0);
        EXPECT_EQ(b.escaped, 1.0);
    }
}

TEST(AtmoReference, PhotonBudgetOfAPureAbsorberMatchesTheImpactParameterIntegral)
{
    // No scattering: a photon with impact parameter b (distance from the planet's axis through
    // the sun direction) is absorbed in the air with probability 1 - exp(-tau(b)), reaches the
    // ground when b < R, and leaves when b >= R. The reference integrates tau(b) and the disc
    // average on its own (Gauss-Legendre in s and b).
    const double H = 8.0, beta = 0.04, top = 100.0, rTop = kR + top;
    AtmoMedium m = ExpMedium(H, beta, top, 0.0, 0.0);   // ssa 0: sigmaA = beta
    const Scene sc = MakeScene(m, 50.0);
    auto tau = [&](double b)
    {
        const double sOut = std::sqrt(rTop * rTop - b * b);
        const double sEnd = b < kR ? std::sqrt(kR * kR - b * b) : 0.0;   // distance to the ground point on the way in
        // Path from s = -sOut to -sEnd (b < R, ends on the ground) or to +sOut (b >= R).
        const double a = -sOut, e = b < kR ? -sEnd : sOut;
        return Quad([&](double s) { return beta * std::exp(-(std::sqrt(b * b + s * s) - kR) / H); }, a, e, 300);
    };
    double ground = 0.0, escaped = 0.0;
    {
        // b < R: weight 2 b db / rTop^2, integrand exp(-tau).
        ground = Quad([&](double b) { return 2.0 * b / (rTop * rTop) * std::exp(-tau(b)); }, 0.0, kR, 120);
        escaped = Quad([&](double b) { return 2.0 * b / (rTop * rTop) * std::exp(-tau(b)); }, kR, rTop, 120);
    }
    const PhotonBudget b = TraceSunPhotons(sc, 0, 2000000, 21);
    EXPECT_EQ(b.lost, 0.0);
    EXPECT_NEAR(b.groundAbsorbed, ground, 3.0 * b.stderrGround);
    EXPECT_NEAR(b.escaped, escaped, 3.0 * b.stderrEscaped);
    EXPECT_NEAR(b.mediumAbsorbed, 1.0 - ground - escaped, 3.0 * b.stderrMedium);
}

TEST(AtmoReference, SunTransmittanceIsBeerLambertAlongTheSunRay)
{
    // The sun at the zenith over the pole: T = exp(-vertical depth); below the horizon of a
    // ground observer the planet blocks the sun (T = 0).
    const double H = 8.0, beta = 0.02, top = 100.0;
    const AtmoMedium m = ExpMedium(H, beta, top);
    Scene s = MakeScene(m, 90.0);
    EXPECT_NEAR(SunTransmittance(s, 0.0)[0], std::exp(-beta * H * (1.0 - std::exp(-top / H))), 1e-10);
    s = MakeScene(m, -1.0);
    EXPECT_EQ(SunTransmittance(s, 0.0)[0], 0.0);
    // From 30 km up the geometric horizon dips by acos(R / (R + h)): the sun just below the
    // local horizon but above the dip is still visible.
    const double dip = std::acos(kR / (kR + 30.0));
    s = MakeScene(m, -0.5 * dip * 180.0 / kPi);
    EXPECT_GT(SunTransmittance(s, 30.0)[0], 0.0);
    s = MakeScene(m, -1.5 * dip * 180.0 / kPi);
    EXPECT_EQ(SunTransmittance(s, 30.0)[0], 0.0);
}
