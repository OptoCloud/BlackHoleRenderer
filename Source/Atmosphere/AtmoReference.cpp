#include "Atmosphere/AtmoReference.h"

#include "Atmosphere/AtmoMath.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace bhr::atmo {

namespace {

using Bins = std::array<double, kMaxBins>;

// Roots of |o + s d| = r.
bool SphereRoots(const DVec3& o, const DVec3& d, double r, double& t0, double& t1)
{
    const double b = glm::dot(o, d);
    const double disc = b * b - glm::dot(o, o) + r * r;
    if (disc < 0.0) return false;
    const double q = std::sqrt(disc);
    t0 = -b - q;
    t1 = -b + q;
    return true;
}

void AddBreaks(const AtmoMedium& m, const DVec3& o, const DVec3& d, double a, double b,
               std::vector<double>& cuts)
{
    auto add = [&](double s) { if (s > a && s < b) cuts.push_back(s); };
    add(-glm::dot(o, d));
    for (double h : m.KinkAltitudes())
    {
        double t0, t1;
        if (SphereRoots(o, d, m.radiusKm + h, t0, t1)) { add(t0); add(t1); }
    }
}

// Adaptive GL16 of the extinction over [a, b], all bins together.
void AdaptiveDepth(const AtmoMedium& m, const DVec3& o, const DVec3& d, double a, double b,
                   const Bins& whole, double rtol, int depth, Bins& out)
{
    const GaussLegendre& gl = GaussLegendreRule(16);
    const size_t nb = m.Bins();
    auto rule = [&](double lo, double hi, Bins& r)
    {
        const double mid = 0.5 * (lo + hi), half = 0.5 * (hi - lo);
        for (size_t k = 0; k < nb; ++k) r[k] = 0.0;
        Bins e{};
        for (int i = 0; i < gl.n; ++i)
        {
            const double s = mid + half * gl.x[static_cast<size_t>(i)];
            m.Extinction(AltitudeAt(m, o + d * s), e.data());
            for (size_t k = 0; k < nb; ++k) r[k] += gl.w[static_cast<size_t>(i)] * e[k];
        }
        for (size_t k = 0; k < nb; ++k) r[k] *= half;
    };
    Bins l{}, r{};
    const double mid = 0.5 * (a + b);
    rule(a, mid, l);
    rule(mid, b, r);
    bool ok = depth <= 0;
    if (!ok)
    {
        ok = true;
        for (size_t k = 0; k < nb; ++k)
        {
            const double sum = l[k] + r[k];
            if (std::abs(sum - whole[k]) > rtol * std::abs(sum) + 1e-300) { ok = false; break; }
        }
    }
    if (ok)
    {
        for (size_t k = 0; k < nb; ++k) out[k] += l[k] + r[k];
        return;
    }
    AdaptiveDepth(m, o, d, a, mid, l, rtol, depth - 1, out);
    AdaptiveDepth(m, o, d, mid, b, r, rtol, depth - 1, out);
}

void DepthSegment(const AtmoMedium& m, const DVec3& o, const DVec3& d, double a, double b,
                  double rtol, Bins& out)
{
    if (b <= a) return;
    const GaussLegendre& gl = GaussLegendreRule(16);
    const size_t nb = m.Bins();
    Bins whole{}, e{};
    const double mid = 0.5 * (a + b), half = 0.5 * (b - a);
    for (int i = 0; i < gl.n; ++i)
    {
        m.Extinction(AltitudeAt(m, o + d * (mid + half * gl.x[static_cast<size_t>(i)])), e.data());
        for (size_t k = 0; k < nb; ++k) whole[k] += gl.w[static_cast<size_t>(i)] * e[k] * half;
    }
    AdaptiveDepth(m, o, d, a, b, whole, rtol, 28, out);
}

// Fixed 8-node depth over a short panel (the source integral's inner depths).
void DepthShort(const AtmoMedium& m, const DVec3& o, const DVec3& d, double a, double b, Bins& out)
{
    const GaussLegendre& gl = GaussLegendreRule(8);
    const size_t nb = m.Bins();
    const double mid = 0.5 * (a + b), half = 0.5 * (b - a);
    Bins e{};
    for (size_t k = 0; k < nb; ++k) out[k] = 0.0;
    for (int i = 0; i < gl.n; ++i)
    {
        m.Extinction(AltitudeAt(m, o + d * (mid + half * gl.x[static_cast<size_t>(i)])), e.data());
        for (size_t k = 0; k < nb; ++k) out[k] += gl.w[static_cast<size_t>(i)] * e[k] * half;
    }
}

} // namespace

DVec3 Scene::SunDir() const
{
    return {std::cos(sunElevationRad), 0.0, std::sin(sunElevationRad)};
}

DVec3 ObserverPos(const AtmoMedium& m, const View& v)
{
    return {0.0, 0.0, m.radiusKm + v.altitudeKm};
}

DVec3 ViewDir(const View& v)
{
    const double st = std::sin(v.zenithRad);
    return {st * std::cos(v.azimuthRad), st * std::sin(v.azimuthRad), std::cos(v.zenithRad)};
}

double AltitudeAt(const AtmoMedium& m, const DVec3& p)
{
    // |p| - R without cancellation at planet scale: (|p|^2 - R^2) / (|p| + R).
    const double r = glm::length(p);
    return (r * r - m.radiusKm * m.radiusKm) / (r + m.radiusKm);
}

RayGeom MakeRay(const AtmoMedium& m, const DVec3& o, const DVec3& d)
{
    RayGeom g;
    g.o = o;
    g.d = d;
    double t0, t1;
    if (!SphereRoots(o, d, m.radiusKm + m.topKm, t0, t1) || t1 <= 0.0) return g;
    g.inside = true;
    g.s0 = std::max(t0, 0.0);
    g.s1 = t1;
    double p0, p1;
    if (SphereRoots(o, d, m.radiusKm, p0, p1) && p0 > g.s0)
    {
        g.s1 = p0;
        g.hitsGround = true;
    }
    return g;
}

void OpticalDepth(const AtmoMedium& m, const DVec3& o, const DVec3& d, double a, double b,
                  double rtol, double* out)
{
    const size_t nb = m.Bins();
    std::vector<double> cuts{a, b};
    AddBreaks(m, o, d, a, b, cuts);
    std::sort(cuts.begin(), cuts.end());
    Bins sum{};
    for (size_t i = 0; i + 1 < cuts.size(); ++i) DepthSegment(m, o, d, cuts[i], cuts[i + 1], rtol, sum);
    for (size_t k = 0; k < nb; ++k) out[k] = sum[k];
}

bool SunDepth(const AtmoMedium& m, const DVec3& p, const DVec3& sun, double rtol, double* out)
{
    double t0, t1;
    if (SphereRoots(p, sun, m.radiusKm, t0, t1) && t1 > 0.0 && t0 > 0.0) return false;
    // A point on or just under the ground sees t0 <= 0 < t1: inside the planet is blocked too.
    if (SphereRoots(p, sun, m.radiusKm, t0, t1) && t0 <= 0.0 && t1 > 0.0 && AltitudeAt(m, p) < 0.0) return false;
    double q0, q1;
    if (!SphereRoots(p, sun, m.radiusKm + m.topKm, q0, q1)) { for (size_t k = 0; k < m.Bins(); ++k) out[k] = 0.0; return true; }
    OpticalDepth(m, p, sun, 0.0, std::max(q1, 0.0), rtol, out);
    return true;
}

bool SunScatterSource(const Scene& scene, const DVec3& p, const DVec3& viewDir, double* q, double depthRtol)
{
    const AtmoMedium& m = *scene.medium;
    const size_t nb = m.Bins();
    const DVec3 sun = scene.SunDir();
    Bins tau{};
    if (!SunDepth(m, p, sun, depthRtol, tau.data())) return false;
    const double h = AltitudeAt(m, p);
    const double mu = glm::dot(viewDir, sun);   // scattering angle between the sun ray and the view
    for (size_t b = 0; b < nb; ++b) q[b] = 0.0;
    for (const Component& c : m.components)
    {
        const double v = m.ProfileValue(c.profile, h);
        if (v == 0.0) continue;
        for (size_t b = 0; b < nb; ++b)
        {
            double ph = 0.0;
            switch (c.phase)
            {
            case PhaseKind::Rayleigh: ph = PhaseRayleigh(mu, c.depol); break;
            case PhaseKind::HenyeyGreenstein: ph = PhaseHG(mu, c.g[b]); break;
            case PhaseKind::CornetteShanks: ph = PhaseCornetteShanks(mu, c.g[b]); break;
            }
            q[b] += c.sigmaS[b] * v * ph * scene.irradiance[b] * std::exp(-tau[b]);
        }
    }
    return true;
}

ViewResult IntegrateView(const AtmoMedium& m, const RayGeom& ray, const SourceFn& q,
                         const IntegrateOptions& opt)
{
    const size_t nb = m.Bins();
    ViewResult res;
    res.transmittance.assign(nb, 1.0);
    res.scattered.assign(nb, 0.0);
    res.ground.assign(nb, 0.0);
    res.hitsGround = ray.hitsGround;
    if (!ray.inside || ray.s1 <= ray.s0) return res;
    res.pathKm = ray.s1 - ray.s0;

    Bins tauTotal{};
    if (opt.midpointSteps > 0)
    {
        const int n = opt.midpointSteps;
        const double ds = (ray.s1 - ray.s0) / n;
        Bins qv{}, tau{};
        for (int i = 0; i < n; ++i)
        {
            const double s = ray.s0 + (i + 0.5) * ds;
            const DVec3 p = ray.o + ray.d * s;
            for (size_t k = 0; k < nb; ++k) qv[k] = 0.0;
            q(p, AltitudeAt(m, p), qv.data());
            OpticalDepth(m, ray.o, ray.d, ray.s0, s, opt.rtol * 1e-2, tau.data());
            for (size_t k = 0; k < nb; ++k) res.scattered[k] += std::exp(-tau[k]) * qv[k] * ds;
        }
        OpticalDepth(m, ray.o, ray.d, ray.s0, ray.s1, opt.rtol * 1e-2, tauTotal.data());
    }
    else
    {
        std::vector<double> cuts{ray.s0, ray.s1};
        AddBreaks(m, ray.o, ray.d, ray.s0, ray.s1, cuts);
        for (double s : opt.extraBreaks)
            if (s > ray.s0 && s < ray.s1) cuts.push_back(s);
        std::sort(cuts.begin(), cuts.end());
        const GaussLegendre& gl = GaussLegendreRule(8);
        Bins tauStart{};
        for (size_t seg = 0; seg + 1 < cuts.size(); ++seg)
        {
            const double a = cuts[seg], b = cuts[seg + 1];
            if (b - a < 1e-12) continue;
            std::vector<double> prev;
            Bins segTau{};
            for (int panels = 4; panels <= 512; panels *= 2)
            {
                std::vector<double> sum(nb, 0.0);
                Bins tauPanel = tauStart, d{}, qv{}, tauNode{};
                const double w = (b - a) / panels;
                for (int p = 0; p < panels; ++p)
                {
                    const double pa = a + p * w, pb = pa + w, mid = 0.5 * (pa + pb), half = 0.5 * w;
                    for (int i = 0; i < gl.n; ++i)
                    {
                        const double s = mid + half * gl.x[static_cast<size_t>(i)];
                        DepthShort(m, ray.o, ray.d, pa, s, d);
                        for (size_t k = 0; k < nb; ++k) tauNode[k] = tauPanel[k] + d[k];
                        const DVec3 pt = ray.o + ray.d * s;
                        for (size_t k = 0; k < nb; ++k) qv[k] = 0.0;
                        q(pt, AltitudeAt(m, pt), qv.data());
                        for (size_t k = 0; k < nb; ++k)
                            sum[k] += gl.w[static_cast<size_t>(i)] * half * std::exp(-tauNode[k]) * qv[k];
                    }
                    DepthShort(m, ray.o, ray.d, pa, pb, d);
                    for (size_t k = 0; k < nb; ++k) tauPanel[k] += d[k];
                }
                segTau = tauPanel;
                bool ok = !prev.empty();
                double scale = 0.0;
                for (size_t k = 0; k < nb; ++k) scale = std::max(scale, std::abs(sum[k]));
                for (size_t k = 0; ok && k < nb; ++k)
                    ok = std::abs(sum[k] - prev[k]) <= opt.rtol * std::abs(sum[k]) + 1e-12 * scale;
                prev = sum;
                if (ok || panels == 512) break;
            }
            for (size_t k = 0; k < nb; ++k) res.scattered[k] += prev[k];
            for (size_t k = 0; k < nb; ++k) tauStart[k] = segTau[k];
        }
        tauTotal = tauStart;
    }
    for (size_t k = 0; k < nb; ++k) res.transmittance[k] = std::exp(-tauTotal[k]);
    return res;
}

ViewResult SingleScatter(const Scene& scene, const View& view, const IntegrateOptions& optIn)
{
    const AtmoMedium& m = *scene.medium;
    const DVec3 o = ObserverPos(m, view), d = ViewDir(view), sun = scene.SunDir();
    const RayGeom ray = MakeRay(m, o, d);
    IntegrateOptions opt = optIn;

    // Shadow cylinder edges: |p_perp| = R where p . sun < 0.
    {
        const double a = glm::dot(o, sun), b = glm::dot(d, sun), od = glm::dot(o, d);
        const double c0 = glm::dot(o, o) - a * a - m.radiusKm * m.radiusKm;
        const double c1 = 2.0 * (od - a * b), c2 = 1.0 - b * b;
        const double disc = c1 * c1 - 4.0 * c2 * c0;
        if (c2 > 1e-14 && disc >= 0.0)
        {
            const double sq = std::sqrt(disc);
            for (double s : {(-c1 - sq) / (2.0 * c2), (-c1 + sq) / (2.0 * c2)})
                if (a + b * s < 0.0) opt.extraBreaks.push_back(s);
        }
    }
    const double depthRtol = opt.rtol * 1e-2;
    const SourceFn q = [&](const DVec3& p, double, double* out) { SunScatterSource(scene, p, d, out, depthRtol); };
    ViewResult r = IntegrateView(m, ray, q, opt);

    if (ray.hitsGround)
    {
        const DVec3 p = o + d * ray.s1;
        const DVec3 n = glm::normalize(p);
        const double cosS = glm::dot(n, sun);
        Bins tau{};
        if (cosS > 0.0 && SunDepth(m, p + n * 1e-9, sun, 1e-10, tau.data()))
            for (size_t k = 0; k < m.Bins(); ++k)
                r.ground[k] = m.groundAlbedo[k] / kPi * scene.irradiance[k] * cosS * std::exp(-tau[k]);
    }
    return r;
}

std::vector<double> Radiance(const ViewResult& r, const std::vector<double>& background)
{
    std::vector<double> out(r.scattered.size());
    for (size_t k = 0; k < out.size(); ++k)
        out[k] = r.transmittance[k] * (background.empty() ? r.ground[k] : background[k]) + r.scattered[k];
    return out;
}

std::vector<double> SunTransmittance(const Scene& scene, double altitudeKm)
{
    const AtmoMedium& m = *scene.medium;
    std::vector<double> t(m.Bins(), 0.0);
    Bins tau{};
    if (!SunDepth(m, {0.0, 0.0, m.radiusKm + altitudeKm}, scene.SunDir(), 1e-11, tau.data())) return t;
    for (size_t k = 0; k < t.size(); ++k) t[k] = std::exp(-tau[k]);
    return t;
}

} // namespace bhr::atmo
