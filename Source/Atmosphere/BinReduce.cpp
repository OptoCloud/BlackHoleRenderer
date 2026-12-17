#include "Atmosphere/BinReduce.h"

#include "Atmosphere/AtmoMath.h"
#include "Atmosphere/SpectralData.h"

#include <algorithm>
#include <cmath>

namespace bhr::atmo {

namespace {

constexpr std::array<double, kReducedBins> kBinLambda{680.0, 550.0, 440.0};

// Positive part of the linear sRGB colour-matching function of channel c.
double Cmf(int c, double l)
{
    return std::max(0.0, XyzToLinearSrgb(CieObserver(l))[static_cast<size_t>(c)]);
}

Mat3 Invert(const Mat3& m, bool& ok)
{
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                       m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                       m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    ok = std::abs(det) > 1e-300;
    Mat3 r{};
    if (!ok) return r;
    r[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) / det;
    r[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / det;
    r[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / det;
    r[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) / det;
    r[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / det;
    r[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / det;
    r[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) / det;
    r[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / det;
    r[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / det;
    return r;
}

} // namespace

std::array<std::vector<double>, kReducedBins> BinWeights()
{
    std::array<std::vector<double>, kReducedBins> w;
    for (int c = 0; c < kReducedBins; ++c)
    {
        w[static_cast<size_t>(c)].resize(kSpectralBins);
        double sum = 0.0;
        for (int i = 0; i < kSpectralBins; ++i)
        {
            const double v = Cmf(c, LambdaNm(i)) * SolarIrradiance(LambdaNm(i));
            w[static_cast<size_t>(c)][static_cast<size_t>(i)] = v;
            sum += v;
        }
        for (double& v : w[static_cast<size_t>(c)]) v /= sum;
    }
    return w;
}

std::vector<double> ReducedIrradiance()
{
    std::vector<double> e(kReducedBins, 0.0);
    for (int c = 0; c < kReducedBins; ++c)
    {
        double num = 0.0, den = 0.0;
        for (int i = 0; i < kSpectralBins; ++i)
        {
            const double cm = Cmf(c, LambdaNm(i));
            num += cm * SolarIrradiance(LambdaNm(i));
            den += cm;
        }
        e[static_cast<size_t>(c)] = num / den;
    }
    return e;
}

AtmoMedium ReduceToBins(const AtmoMedium& s)
{
    const auto w = BinWeights();
    AtmoMedium r;
    r.radiusKm = s.radiusKm;
    r.topKm = s.topKm;
    r.gasLnRatio = s.gasLnRatio;
    r.gasDhKm = s.gasDhKm;
    r.wavelengthNm.assign(kBinLambda.begin(), kBinLambda.end());
    r.groundAlbedo.assign(kReducedBins, 0.0);
    for (int c = 0; c < kReducedBins; ++c)
        for (int i = 0; i < kSpectralBins; ++i)
            r.groundAlbedo[static_cast<size_t>(c)] += w[static_cast<size_t>(c)][static_cast<size_t>(i)] * s.groundAlbedo[static_cast<size_t>(i)];
    for (const Component& comp : s.components)
    {
        Component rc;
        rc.name = comp.name;
        rc.profile = comp.profile;
        rc.phase = comp.phase;
        rc.depol = comp.depol;
        rc.sigmaS.assign(kReducedBins, 0.0);
        rc.sigmaA.assign(kReducedBins, 0.0);
        if (!comp.g.empty()) rc.g.assign(kReducedBins, 0.0);
        const double col = std::max(ProfileColumn(s, comp.profile), 1e-30);
        for (int c = 0; c < kReducedBins; ++c)
        {
            double tmean = 0.0, sNum = 0.0, eNum = 0.0, gNum = 0.0, gDen = 0.0;
            for (int i = 0; i < kSpectralBins; ++i)
            {
                const size_t k = static_cast<size_t>(i);
                const double wt = w[static_cast<size_t>(c)][k];
                const double ext = comp.sigmaS[k] + comp.sigmaA[k];
                const double t = std::exp(-ext * col);
                tmean += wt * t;
                sNum += wt * t * comp.sigmaS[k];
                eNum += wt * t * ext;
                if (!comp.g.empty()) { gNum += wt * comp.sigmaS[k] * comp.g[k]; gDen += wt * comp.sigmaS[k]; }
            }
            const size_t cb = static_cast<size_t>(c);
            double sigmaExt = -std::log(std::max(tmean, 1e-300)) / col;
            // Optically thin columns: the mean of sigma itself (no log of a number near 1).
            if (sigmaExt * col < 1e-6)
            {
                sigmaExt = 0.0;
                for (int i = 0; i < kSpectralBins; ++i)
                    sigmaExt += w[cb][static_cast<size_t>(i)] * (comp.sigmaS[static_cast<size_t>(i)] + comp.sigmaA[static_cast<size_t>(i)]);
            }
            const double ssa = eNum > 0.0 ? sNum / eNum : 0.0;
            rc.sigmaS[cb] = sigmaExt * ssa;
            rc.sigmaA[cb] = sigmaExt * (1.0 - ssa);
            if (!comp.g.empty()) rc.g[cb] = gDen > 0.0 ? gNum / gDen : 0.0;
        }
        r.components.push_back(std::move(rc));
    }
    return r;
}

std::array<double, 3> SpectralToLinearSrgb(const std::vector<double>& radiance)
{
    Xyz t{0.0, 0.0, 0.0};
    for (int i = 0; i < kSpectralBins; ++i)
    {
        const Xyz c = CieObserver(LambdaNm(i));
        const double l = radiance[static_cast<size_t>(i)] * kLambdaStepNm;
        t.x += c.x * l;
        t.y += c.y * l;
        t.z += c.z * l;
    }
    return XyzToLinearSrgb(t);
}

ReductionReport EvaluateReduction(const AtmoMedium& spectral)
{
    const AtmoMedium reduced = ReduceToBins(spectral);
    const std::vector<double> eSpec = [] {
        std::vector<double> e(kSpectralBins);
        for (int i = 0; i < kSpectralBins; ++i) e[static_cast<size_t>(i)] = SolarIrradiance(LambdaNm(i));
        return e;
    }();
    const std::vector<double> eRed = ReducedIrradiance();

    static constexpr std::array<double, 5> sunDeg = {60.0, 10.0, 0.0, -3.0, -6.0};
    static constexpr std::array<double, 5> viewZen = {0.0, 45.0, 70.0, 85.0, 85.0};
    static constexpr std::array<double, 5> viewAz = {0.0, 0.0, 90.0, 0.0, 180.0};
    constexpr double deg = kPi / 180.0;

    ReductionReport rep;
    std::vector<std::array<double, 3>> ref, bins;
    for (double sd : sunDeg)
    {
        Scene sa{&spectral, sd * deg, eSpec};
        Scene sb{&reduced, sd * deg, eRed};
        for (size_t v = 0; v < 5; ++v)
        {
            ReductionSample smp;
            smp.sunElevationDeg = sd;
            smp.view = {0.0, viewZen[v] * deg, viewAz[v] * deg};
            const ViewResult ra = SingleScatter(sa, smp.view);
            const ViewResult rb = SingleScatter(sb, smp.view);
            ref.push_back(SpectralToLinearSrgb(ra.scattered));
            bins.push_back({rb.scattered[0], rb.scattered[1], rb.scattered[2]});
            rep.samples.push_back(smp);
        }
    }
    // Least squares for M with each sample weighted by 1 / reference luminance (relative
    // error, so twilight samples count): normal equations (B^T W B) m_c = B^T W ref_c.
    Mat3 a{};
    std::array<std::array<double, 3>, 3> rhs{};
    for (size_t i = 0; i < ref.size(); ++i)
    {
        const double y = LinearSrgbToXyz(ref[i]).y;
        const double wgt = y > 0.0 ? 1.0 / (y * y) : 0.0;
        for (size_t p = 0; p < 3; ++p)
        {
            for (size_t q = 0; q < 3; ++q) a[p][q] += wgt * bins[i][p] * bins[i][q];
            for (size_t c = 0; c < 3; ++c) rhs[c][p] += wgt * bins[i][p] * ref[i][c];
        }
    }
    bool ok = false;
    const Mat3 inv = Invert(a, ok);
    if (ok)
        for (size_t c = 0; c < 3; ++c)
            for (size_t p = 0; p < 3; ++p)
                for (size_t q = 0; q < 3; ++q) rep.binToRgb[c][p] += inv[p][q] * rhs[c][q];

    for (size_t i = 0; i < ref.size(); ++i)
    {
        std::array<double, 3> fit{};
        for (size_t c = 0; c < 3; ++c)
            for (size_t p = 0; p < 3; ++p) fit[c] += rep.binToRgb[c][p] * bins[i][p];
        const Xyz xr = LinearSrgbToXyz(ref[i]), xf = LinearSrgbToXyz(fit);
        ReductionSample& s = rep.samples[i];
        s.yRef = xr.y;
        s.lumRelError = xr.y > 0.0 ? (xf.y - xr.y) / xr.y : 0.0;
        const auto ur = UvPrime(xr), uf = UvPrime(xf);
        s.uvError = std::hypot(ur[0] - uf[0], ur[1] - uf[1]);
        const bool day = s.sunElevationDeg >= 10.0;
        double& lum = day ? rep.maxLumErrDay : rep.maxLumErrTwilight;
        double& uv = day ? rep.maxUvErrDay : rep.maxUvErrTwilight;
        lum = std::max(lum, std::abs(s.lumRelError));
        uv = std::max(uv, s.uvError);
    }
    return rep;
}

} // namespace bhr::atmo
