#include "Atmosphere/AtmoProfile.h"

#include "Atmosphere/AtmoMath.h"

#include <algorithm>
#include <cmath>

namespace bhr::atmo {

double AtmoMedium::GasRatio(double h) const
{
    if (gasLnRatio.size() < 2 || gasDhKm <= 0.0) return std::exp(-h / 8.0);
    const double t = std::clamp(h, 0.0, topKm) / gasDhKm;
    const size_t i = std::min(static_cast<size_t>(t), gasLnRatio.size() - 2);
    const double f = t - static_cast<double>(i);
    return std::exp(gasLnRatio[i] * (1.0 - f) + gasLnRatio[i + 1] * f);
}

double AtmoMedium::ProfileValue(const Profile& p, double h) const
{
    switch (p.kind)
    {
    case ProfileKind::Gas: return GasRatio(h);
    case ProfileKind::Exponential: return std::exp(-h / p.scaleKm);
    case ProfileKind::Layer: return (h >= p.baseKm && h <= p.topKm) ? 1.0 : 0.0;
    case ProfileKind::Gaussian:
    {
        const double z = (h - p.baseKm) / p.scaleKm;
        return std::exp(-0.5 * z * z);
    }
    }
    return 0.0;
}

void AtmoMedium::Extinction(double h, double* out) const
{
    const size_t nb = Bins();
    for (size_t b = 0; b < nb; ++b) out[b] = 0.0;
    for (const Component& c : components)
    {
        const double v = ProfileValue(c.profile, h);
        if (v == 0.0) continue;
        for (size_t b = 0; b < nb; ++b) out[b] += (c.sigmaS[b] + c.sigmaA[b]) * v;
    }
}

double AtmoMedium::ExtinctionBin(double h, size_t bin) const
{
    double sum = 0.0;
    for (const Component& c : components)
        sum += (c.sigmaS[bin] + c.sigmaA[bin]) * ProfileValue(c.profile, h);
    return sum;
}

double AtmoMedium::ScatteringBin(double h, size_t bin) const
{
    double sum = 0.0;
    for (const Component& c : components) sum += c.sigmaS[bin] * ProfileValue(c.profile, h);
    return sum;
}

std::vector<double> AtmoMedium::KinkAltitudes() const
{
    std::vector<double> k;
    for (const Component& c : components)
        if (c.profile.kind == ProfileKind::Layer)
        {
            k.push_back(c.profile.baseKm);
            k.push_back(c.profile.topKm);
        }
    return k;
}

namespace {

// Adaptive Gauss-Legendre of f over [a, b]: 16 nodes whole against two halves.
template<class F>
double Adaptive(F&& f, double a, double b, double whole, double rtol, int depth)
{
    const GaussLegendre& gl = GaussLegendreRule(16);
    auto rule = [&](double lo, double hi)
    {
        const double mid = 0.5 * (lo + hi), half = 0.5 * (hi - lo);
        double s = 0.0;
        for (int i = 0; i < gl.n; ++i) s += gl.w[static_cast<size_t>(i)] * f(mid + half * gl.x[static_cast<size_t>(i)]);
        return s * half;
    };
    const double m = 0.5 * (a + b);
    const double l = rule(a, m), r = rule(m, b);
    if (depth <= 0 || std::abs(l + r - whole) <= rtol * std::abs(l + r) + 1e-300) return l + r;
    return Adaptive(f, a, m, l, rtol, depth - 1) + Adaptive(f, m, b, r, rtol, depth - 1);
}

template<class F>
double IntegrateAltitude(const AtmoMedium& m, F&& f)
{
    std::vector<double> cuts{0.0, m.topKm};
    for (double k : m.KinkAltitudes())
        if (k > 0.0 && k < m.topKm) cuts.push_back(k);
    std::sort(cuts.begin(), cuts.end());
    double total = 0.0;
    for (size_t i = 0; i + 1 < cuts.size(); ++i)
    {
        const GaussLegendre& gl = GaussLegendreRule(16);
        const double a = cuts[i], b = cuts[i + 1], mid = 0.5 * (a + b), half = 0.5 * (b - a);
        double whole = 0.0;
        for (int j = 0; j < gl.n; ++j) whole += gl.w[static_cast<size_t>(j)] * f(mid + half * gl.x[static_cast<size_t>(j)]);
        total += Adaptive(f, a, b, whole * half, 1e-12, 24);
    }
    return total;
}

} // namespace

double ProfileColumn(const AtmoMedium& m, const Profile& p)
{
    return IntegrateAltitude(m, [&](double h) { return m.ProfileValue(p, h); });
}

std::vector<double> VerticalDepth(const AtmoMedium& m, const Component& c)
{
    const double col = ProfileColumn(m, c.profile);
    std::vector<double> tau(m.Bins());
    for (size_t b = 0; b < tau.size(); ++b) tau[b] = (c.sigmaS[b] + c.sigmaA[b]) * col;
    return tau;
}

std::vector<double> VerticalDepthTotal(const AtmoMedium& m)
{
    std::vector<double> tau(m.Bins(), 0.0);
    for (const Component& c : m.components)
    {
        const std::vector<double> t = VerticalDepth(m, c);
        for (size_t b = 0; b < tau.size(); ++b) tau[b] += t[b];
    }
    return tau;
}

} // namespace bhr::atmo
