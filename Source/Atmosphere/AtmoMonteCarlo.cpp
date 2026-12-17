#include "Atmosphere/AtmoMonteCarlo.h"

#include "Atmosphere/AtmoMath.h"
#include "Utils/ThreadPool.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace bhr::atmo {

namespace {

constexpr uint64_t kBatch = 4096;   // paths per work item: fixes the random streams

struct Basis { DVec3 t, b; };

Basis MakeBasis(const DVec3& n)
{
    const DVec3 a = std::abs(n.x) > 0.9 ? DVec3(0.0, 1.0, 0.0) : DVec3(1.0, 0.0, 0.0);
    const DVec3 t = glm::normalize(glm::cross(n, a));
    return {t, glm::cross(n, t)};
}

DVec3 Rotate(const DVec3& axis, double cosT, double phi)
{
    const double sinT = std::sqrt(std::max(0.0, 1.0 - cosT * cosT));
    const Basis bs = MakeBasis(axis);
    return axis * cosT + (bs.t * std::cos(phi) + bs.b * std::sin(phi)) * sinT;
}

// Henyey-Greenstein by inversion.
double SampleHG(double g, double u)
{
    if (std::abs(g) < 1e-6) return 1.0 - 2.0 * u;
    const double s = (1.0 - g * g) / (1.0 - g + 2.0 * g * u);
    return (1.0 + g * g - s * s) / (2.0 * g);
}

struct Majorant
{
    double sigma = 0.0;
};

Majorant MakeMajorant(const AtmoMedium& m, size_t bin)
{
    double mx = 0.0;
    const int n = 4096;
    for (int i = 0; i <= n; ++i) mx = std::max(mx, m.ExtinctionBin(m.topKm * i / n, bin));
    for (double k : m.KinkAltitudes())
    {
        mx = std::max(mx, m.ExtinctionBin(std::max(k - 1e-9, 0.0), bin));
        mx = std::max(mx, m.ExtinctionBin(k + 1e-9, bin));
    }
    return {mx * 1.05 + 1e-30};
}

// Picks the scattering component at altitude h and returns its index (or -1 for none).
int PickComponent(const AtmoMedium& m, double h, size_t bin, double u)
{
    double total = 0.0;
    for (const Component& c : m.components) total += c.sigmaS[bin] * m.ProfileValue(c.profile, h);
    if (total <= 0.0) return -1;
    double acc = 0.0;
    int last = -1;
    for (size_t i = 0; i < m.components.size(); ++i)
    {
        const Component& c = m.components[i];
        const double v = c.sigmaS[bin] * m.ProfileValue(c.profile, h);
        if (v <= 0.0) continue;
        acc += v / total;
        last = static_cast<int>(i);
        if (u <= acc) return last;
    }
    return last;
}

double PhaseValue(const Component& c, size_t bin, double mu)
{
    switch (c.phase)
    {
    case PhaseKind::Rayleigh: return PhaseRayleigh(mu, c.depol);
    case PhaseKind::HenyeyGreenstein: return PhaseHG(mu, c.g[bin]);
    case PhaseKind::CornetteShanks: return PhaseCornetteShanks(mu, c.g[bin]);
    }
    return 0.0;
}

// Phase weighted over scatterers at h: sum_c sigmaS_c p_c / sum_c sigmaS_c.
double MixedPhase(const AtmoMedium& m, double h, size_t bin, double mu)
{
    double num = 0.0, den = 0.0;
    for (const Component& c : m.components)
    {
        const double v = c.sigmaS[bin] * m.ProfileValue(c.profile, h);
        num += v * PhaseValue(c, bin, mu);
        den += v;
    }
    return den > 0.0 ? num / den : 0.0;
}

double SunTransAt(const AtmoMedium& m, const DVec3& p, const DVec3& sun, size_t bin)
{
    std::array<double, kMaxBins> tau{};
    if (!SunDepth(m, p, sun, 1e-8, tau.data())) return 0.0;
    return std::exp(-tau[bin]);
}

struct PathSum { double sum = 0.0, sum2 = 0.0; };

// One camera path: radiance of the contributions up to maxEvents events.
double CameraPath(const Scene& scene, const RayGeom& first, size_t bin, int maxEvents,
                  const Majorant& maj, Pcg32& rng)
{
    const AtmoMedium& m = *scene.medium;
    const DVec3 sun = scene.SunDir();
    const double E = scene.irradiance[bin], albedo = m.groundAlbedo[bin];
    DVec3 o = first.o, d = first.d;
    RayGeom g = first;
    double w = 1.0, L = 0.0;
    int events = 0;
    while (true)
    {
        if (!g.inside || g.s1 <= g.s0) break;
        double s = g.s0;
        bool collided = false;
        while (true)
        {
            s += -std::log(1.0 - rng.Uniform()) / maj.sigma;
            if (s >= g.s1) break;
            const DVec3 p = o + d * s;
            const double h = AltitudeAt(m, p);
            if (rng.Uniform() * maj.sigma < m.ExtinctionBin(h, bin)) { collided = true; break; }
        }
        if (collided)
        {
            const DVec3 p = o + d * s;
            const double h = AltitudeAt(m, p);
            const double ext = m.ExtinctionBin(h, bin), sca = m.ScatteringBin(h, bin);
            w *= sca / ext;   // survival weighting of absorption
            const int ci = PickComponent(m, h, bin, rng.Uniform());
            if (ci < 0) break;
            const Component& c = m.components[static_cast<size_t>(ci)];
            if (events + 1 <= maxEvents)
            {
                const double mu = glm::dot(d, sun);   // scattering angle toward the next vertex
                const double ph = MixedPhase(m, h, bin, mu);
                L += w * ph * E * SunTransAt(m, p, sun, bin);
            }
            if (++events >= maxEvents) break;
            const double cosT = SamplePhaseCosine(c.phase, c.depol, c.g.empty() ? 0.0 : c.g[bin], rng);
            d = Rotate(d, cosT, kTwoPi * rng.Uniform());
            o = p;
            g = MakeRay(m, o, d);
            g.s0 = 0.0;
            continue;
        }
        if (!g.hitsGround) break;   // escaped through the top
        // Ground: Lambert reflection.
        const DVec3 p = o + d * g.s1;
        const DVec3 n = glm::normalize(p);
        if (events + 1 <= maxEvents)
        {
            const double cosS = glm::dot(n, sun);
            if (cosS > 0.0) L += w * albedo / kPi * E * cosS * SunTransAt(m, p + n * 1e-9, sun, bin);
        }
        if (++events >= maxEvents) break;
        w *= albedo;
        if (w <= 0.0) break;
        // Cosine-weighted hemisphere direction.
        const double u1 = rng.Uniform(), u2 = rng.Uniform();
        d = Rotate(n, std::sqrt(u1), kTwoPi * u2);
        o = p + n * 1e-9;
        g = MakeRay(m, o, d);
    }
    return L;
}

} // namespace

double SamplePhaseCosine(PhaseKind kind, double depol, double g, Pcg32& rng)
{
    switch (kind)
    {
    case PhaseKind::HenyeyGreenstein: return SampleHG(g, rng.Uniform());
    case PhaseKind::CornetteShanks:
    {
        // Thinning of Henyey-Greenstein by (1 + mu^2) / 2 <= 1 (exact, acceptance >= 1/2).
        while (true)
        {
            const double mu = SampleHG(g, rng.Uniform());
            if (rng.Uniform() <= 0.5 * (1.0 + mu * mu)) return mu;
        }
    }
    case PhaseKind::Rayleigh:
    {
        // p(mu) ~ A + B mu^2 on [-1, 1]: invert the cubic CDF by Newton.
        const double gam = depol / (2.0 - depol);
        const double A = 1.0 + 3.0 * gam, B = 1.0 - gam;
        const double u = rng.Uniform();
        const double target = u * (2.0 * A + 2.0 * B / 3.0);
        double mu = 2.0 * u - 1.0;
        for (int i = 0; i < 40; ++i)
        {
            const double f = A * (mu + 1.0) + B * (mu * mu * mu + 1.0) / 3.0 - target;
            const double step = f / (A + B * mu * mu);
            mu = std::clamp(mu - step, -1.0, 1.0);
            if (std::abs(step) < 1e-15) break;
        }
        return mu;
    }
    }
    return 0.0;
}

McEstimate MonteCarloRadiance(const Scene& scene, const View& view, size_t bin, int maxEvents,
                              uint64_t paths, uint64_t seed)
{
    const AtmoMedium& m = *scene.medium;
    const RayGeom ray = MakeRay(m, ObserverPos(m, view), ViewDir(view));
    const Majorant maj = MakeMajorant(m, bin);
    const uint64_t batches = (paths + kBatch - 1) / kBatch;
    std::vector<PathSum> sums(batches);
    ParallelFor(static_cast<size_t>(batches), [&](size_t bi)
    {
        Pcg32 rng(seed, bi + 1);
        const uint64_t n = std::min<uint64_t>(kBatch, paths - bi * kBatch);
        PathSum ps;
        for (uint64_t i = 0; i < n; ++i)
        {
            const double v = CameraPath(scene, ray, bin, maxEvents, maj, rng);
            ps.sum += v;
            ps.sum2 += v * v;
        }
        sums[bi] = ps;
    }, 1);
    double s = 0.0, s2 = 0.0;
    for (const PathSum& p : sums) { s += p.sum; s2 += p.sum2; }
    McEstimate e;
    e.paths = paths;
    e.mean = s / static_cast<double>(paths);
    const double var = std::max(0.0, s2 / static_cast<double>(paths) - e.mean * e.mean);
    e.stderr_ = std::sqrt(var / static_cast<double>(paths));
    return e;
}

PhotonBudget TraceSunPhotons(const Scene& scene, size_t bin, uint64_t photons, uint64_t seed)
{
    const AtmoMedium& m = *scene.medium;
    const DVec3 sun = scene.SunDir();
    const Majorant maj = MakeMajorant(m, bin);
    const double rTop = m.radiusKm + m.topKm;
    const uint64_t batches = (photons + kBatch - 1) / kBatch;
    struct Counts { double esc = 0, gnd = 0, med = 0, lost = 0; };
    std::vector<Counts> counts(batches);
    const Basis bs = MakeBasis(sun);
    ParallelFor(static_cast<size_t>(batches), [&](size_t bi)
    {
        Pcg32 rng(seed, bi + 1);
        const uint64_t n = std::min<uint64_t>(kBatch, photons - bi * kBatch);
        Counts c;
        for (uint64_t i = 0; i < n; ++i)
        {
            // Entry point on the disc of the shell's cross-section, travelling along -sun.
            const double r = rTop * std::sqrt(rng.Uniform()), phi = kTwoPi * rng.Uniform();
            DVec3 d = -sun;
            DVec3 o = (bs.t * std::cos(phi) + bs.b * std::sin(phi)) * r + sun * (2.0 * rTop);
            RayGeom g = MakeRay(m, o, d);
            bool done = false;
            for (int ev = 0; ev < 100000 && !done; ++ev)
            {
                if (!g.inside) { c.esc += 1.0; done = true; break; }
                double s = g.s0;
                bool collided = false;
                while (true)
                {
                    s += -std::log(1.0 - rng.Uniform()) / maj.sigma;
                    if (s >= g.s1) break;
                    const double h = AltitudeAt(m, o + d * s);
                    if (rng.Uniform() * maj.sigma < m.ExtinctionBin(h, bin)) { collided = true; break; }
                }
                if (collided)
                {
                    const DVec3 p = o + d * s;
                    const double h = AltitudeAt(m, p);
                    const double ext = m.ExtinctionBin(h, bin), sca = m.ScatteringBin(h, bin);
                    if (rng.Uniform() * ext >= sca) { c.med += 1.0; done = true; break; }
                    const int ci = PickComponent(m, h, bin, rng.Uniform());
                    const Component& comp = m.components[static_cast<size_t>(ci)];
                    const double cosT = SamplePhaseCosine(comp.phase, comp.depol,
                                                          comp.g.empty() ? 0.0 : comp.g[bin], rng);
                    d = Rotate(d, cosT, kTwoPi * rng.Uniform());
                    o = p;
                    g = MakeRay(m, o, d);
                    g.s0 = 0.0;
                    continue;
                }
                if (!g.hitsGround) { c.esc += 1.0; done = true; break; }
                const DVec3 p = o + d * g.s1;
                const DVec3 nrm = glm::normalize(p);
                if (rng.Uniform() >= m.groundAlbedo[bin]) { c.gnd += 1.0; done = true; break; }
                d = Rotate(nrm, std::sqrt(rng.Uniform()), kTwoPi * rng.Uniform());
                o = p + nrm * 1e-9;
                g = MakeRay(m, o, d);
            }
            if (!done) c.lost += 1.0;
        }
        counts[bi] = c;
    }, 1);
    Counts t;
    for (const Counts& c : counts) { t.esc += c.esc; t.gnd += c.gnd; t.med += c.med; t.lost += c.lost; }
    const double N = static_cast<double>(photons);
    PhotonBudget b;
    b.paths = photons;
    b.escaped = t.esc / N;
    b.groundAbsorbed = t.gnd / N;
    b.mediumAbsorbed = t.med / N;
    b.lost = t.lost / N;
    b.stderrEscaped = std::sqrt(b.escaped * (1.0 - b.escaped) / N);
    b.stderrGround = std::sqrt(b.groundAbsorbed * (1.0 - b.groundAbsorbed) / N);
    b.stderrMedium = std::sqrt(b.mediumAbsorbed * (1.0 - b.mediumAbsorbed) / N);
    return b;
}

} // namespace bhr::atmo
