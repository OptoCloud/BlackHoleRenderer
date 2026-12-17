#include "Assets/GoldenCompare.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fmt/format.h>

namespace bhr::golden {

const Channel* Image::Find(std::string_view name) const
{
    for (const Channel& c : channels)
        if (c.name == name)
            return &c;
    return nullptr;
}

const ChannelTolerance* ToleranceSet::Find(std::string_view name) const
{
    for (const ChannelTolerance& c : channels)
        if (c.name == name)
            return &c;
    return nullptr;
}

ChannelKind KindForChannel(std::string_view name, bool storedAsUint, bool storedAsFloat32)
{
    // The step count is a diagnostic that a 1e-4 change of a ray moves by a step: compared
    // statistically. Ids, flags and other counts are compared as equal or not, whatever type
    // stores them (docs/Image-Export.md: the data part keeps them in float32).
    constexpr std::array<std::string_view, 2> kStatistics = {"steps.count", "stepCount.Y"};
    constexpr std::array<std::string_view, 3> kCounts = {"hit.id", "hit.maxed", "samples.count"};
    if (std::find(kStatistics.begin(), kStatistics.end(), name) != kStatistics.end())
        return ChannelKind::Statistic;
    if (storedAsUint || std::find(kCounts.begin(), kCounts.end(), name) != kCounts.end())
        return ChannelKind::Count;
    return storedAsFloat32 ? ChannelKind::Float : ChannelKind::Hdr;
}

namespace {

constexpr double kHalfStep  = 1.0 / 1024.0;  // relative spacing of neighbouring half values
constexpr double kFloatStep = 1.0 / 4194304.0;  // 2^-22: a few float32 roundings

bool SameNonFinite(float a, float b)
{
    if (std::isnan(a) && std::isnan(b))
        return true;
    return a == b;  // equal infinities
}

double TilePixels(int width, int height)
{
    return static_cast<double>(std::min(kTile, std::max(width, 1))) *
           static_cast<double>(std::min(kTile, std::max(height, 1)));
}

// Statistic channels: kTile x kTile tile means, each difference divided by the tile's noise
// bound (every ray may move by kStepNoise steps, kEdgePixels rays by their whole count).
Metrics CompareTileMeans(std::span<const float> a, std::span<const float> b, int width, int height)
{
    Metrics m;
    const int tilesX = (width + kTile - 1) / kTile;
    const int tilesY = (height + kTile - 1) / kTile;
    double l1 = 0.0, l2 = 0.0;
    for (int ty = 0; ty < tilesY; ++ty)
        for (int tx = 0; tx < tilesX; ++tx)
        {
            double sa = 0.0, sb = 0.0, peak = 0.0, count = 0.0;
            for (int y = ty * kTile; y < std::min(height, ty * kTile + kTile); ++y)
                for (int x = tx * kTile; x < std::min(width, tx * kTile + kTile); ++x)
                {
                    const std::size_t i = static_cast<std::size_t>(y) * width + x;
                    const float va = a[i], vb = b[i];
                    if (!std::isfinite(va) || !std::isfinite(vb))
                    {
                        if (!SameNonFinite(va, vb)) ++m.nonFinite;
                        continue;
                    }
                    sa += va;
                    sb += vb;
                    peak = std::max({peak, std::fabs(static_cast<double>(va)), std::fabs(static_cast<double>(vb))});
                    count += 1.0;
                }
            if (count == 0.0)
                continue;
            const double bound = kStepNoise + static_cast<double>(kEdgePixels) * peak / count;
            const double e = std::fabs(sa - sb) / count / bound;
            l1 += e;
            l2 += e * e;
            if (e > m.maxErr || m.worstTileX < 0)
            {
                m.maxErr = e;
                m.worstTileX = tx;
                m.worstTileY = ty;
            }
        }
    const double tiles = static_cast<double>(tilesX) * tilesY;
    m.l1 = l1 / tiles;
    m.l2 = std::sqrt(l2 / tiles);
    m.p999 = m.tileMean = m.maxErr;
    return m;
}

} // namespace

Metrics NoiseFloor(ChannelKind kind, int width, int height)
{
    const double n = std::max(1.0, static_cast<double>(width) * static_cast<double>(height));
    const double tilePx = TilePixels(width, height);
    const double edgeImage = std::min(1.0, kEdgePixels / n);
    const double edgeTile = std::min(1.0, kEdgePixels / tilePx);
    // Pixels above the 99.9th percentile: when the edge flips fit there, p999 does not see them.
    const bool flipsInTail = n - std::ceil(0.999 * n) >= kEdgePixels;
    Metrics m;
    if (kind == ChannelKind::Statistic)
    {
        m.l1 = m.l2 = m.p999 = m.maxErr = m.tileMean = 1.0;  // e is already in units of the noise bound
        return m;
    }
    if (kind == ChannelKind::Count)
    {
        m.l1 = edgeImage;
        m.l2 = std::sqrt(edgeImage);
        m.p999 = flipsInTail ? 0.0 : 1.0;
        m.maxErr = 1.0;
        m.tileMean = edgeTile;
    }
    else
    {
        const double step = kind == ChannelKind::Hdr ? kHalfStep : kFloatStep;
        const double r = std::max(step, kNoiseMargin * kUnitNoise);
        m.l1 = r + kMaxPixelError * edgeImage;
        m.l2 = std::sqrt(r * r + kMaxPixelError * kMaxPixelError * edgeImage);
        m.p999 = flipsInTail ? r : kMaxPixelError;
        m.maxErr = kMaxPixelError;
        m.tileMean = r;  // edge flips are gross pixels: tileGross counts them, tileMean leaves them out
    }
    m.grossFrac = edgeImage;
    m.tileGross = edgeTile;
    return m;
}

Metrics CompareChannel(std::span<const float> a, std::span<const float> b, int width, int height,
                       ChannelKind kind)
{
    Metrics m;
    const std::size_t n = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (n == 0 || a.size() < n || b.size() < n)
        return m;  // CompareImages reports a short channel as a failure before it gets here
    if (kind == ChannelKind::Statistic)
        return CompareTileMeans(a, b, width, height);

    // Floor from the mean magnitude of both images, so the error is symmetric in a and b.
    double sum = 0.0;
    std::size_t finite = 0;
    for (std::size_t i = 0; i < n; ++i)
    {
        if (std::isfinite(a[i])) { sum += std::fabs(a[i]); ++finite; }
        if (std::isfinite(b[i])) { sum += std::fabs(b[i]); ++finite; }
    }
    const double floorV = kFloorFraction * (finite ? sum / static_cast<double>(finite) : 0.0) + 1e-30;

    std::vector<float> err(n);
    const int tilesX = (width + kTile - 1) / kTile;
    const int tilesY = (height + kTile - 1) / kTile;
    // tileFine: e of the pixels that are not gross (Hdr and Float); a gross pixel (an edge
    // flip) is counted by tileGross instead, so the tile mean sees subtle regions only.
    std::vector<double> tileSum(static_cast<std::size_t>(tilesX) * tilesY, 0.0), tileFine(tileSum.size(), 0.0);
    std::vector<std::uint32_t> tileGross(tileSum.size(), 0), tileCount(tileSum.size(), 0);
    const bool fineOnly = kind != ChannelKind::Count;

    double l1 = 0.0, l2 = 0.0;
    std::size_t gross = 0;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
            const std::size_t i = static_cast<std::size_t>(y) * width + x;
            const float va = a[i], vb = b[i];
            double e;
            if (!std::isfinite(va) || !std::isfinite(vb))
            {
                if (SameNonFinite(va, vb)) e = 0.0;
                else { ++m.nonFinite; e = 1.0; }
            }
            else if (kind == ChannelKind::Count)
                e = (va != vb) ? 1.0 : 0.0;
            else
                e = std::fabs(static_cast<double>(va) - vb) /
                    (std::max(std::fabs(static_cast<double>(va)), std::fabs(static_cast<double>(vb))) + floorV);
            err[i] = static_cast<float>(e);
            l1 += e;
            l2 += e * e;
            const bool isGross = e > kGrossError;
            gross += isGross ? 1u : 0u;
            m.maxErr = std::max(m.maxErr, e);
            const std::size_t t = static_cast<std::size_t>(y / kTile) * tilesX + static_cast<std::size_t>(x / kTile);
            tileSum[t] += e;
            tileFine[t] += (fineOnly && isGross) ? 0.0 : e;
            tileGross[t] += isGross ? 1u : 0u;
            tileCount[t] += 1u;
        }

    const double dn = static_cast<double>(n);
    m.l1 = l1 / dn;
    m.l2 = std::sqrt(l2 / dn);
    m.grossFrac = static_cast<double>(gross) / dn;
    const std::size_t k = static_cast<std::size_t>(std::ceil(0.999 * dn)) - 1;
    std::nth_element(err.begin(), err.begin() + static_cast<std::ptrdiff_t>(k), err.end());
    m.p999 = err[k];
    double worstMean = 0.0;
    for (int ty = 0; ty < tilesY; ++ty)
        for (int tx = 0; tx < tilesX; ++tx)
        {
            const std::size_t t = static_cast<std::size_t>(ty) * tilesX + tx;
            const double mean = tileSum[t] / tileCount[t];
            if (mean > worstMean || m.worstTileX < 0)
            {
                worstMean = mean;  // the report points at the tile with the largest error of any kind
                m.worstTileX = tx;
                m.worstTileY = ty;
            }
            m.tileMean = std::max(m.tileMean, tileFine[t] / tileCount[t]);
            m.tileGross = std::max(m.tileGross, static_cast<double>(tileGross[t]) / tileCount[t]);
        }
    return m;
}

namespace {

struct NamedMetric
{
    const char* name;
    double Metrics::* member;
};
constexpr std::array<NamedMetric, 7> kMetricList = {{
    {"l1", &Metrics::l1}, {"l2", &Metrics::l2}, {"p999", &Metrics::p999},
    {"maxErr", &Metrics::maxErr}, {"grossFrac", &Metrics::grossFrac},
    {"tileMean", &Metrics::tileMean}, {"tileGross", &Metrics::tileGross},
}};

} // namespace

Report CompareImages(const Image& baseline, const Image& candidate, const ToleranceSet& tol)
{
    Report r;
    auto problem = [&](std::string s) { r.pass = false; r.problems.push_back(std::move(s)); };
    if (baseline.width != candidate.width || baseline.height != candidate.height)
    {
        problem("size " + std::to_string(candidate.width) + "x" + std::to_string(candidate.height) +
                " differs from baseline " + std::to_string(baseline.width) + "x" + std::to_string(baseline.height));
        return r;
    }
    for (const Channel& c : candidate.channels)
        if (!baseline.Find(c.name))
            problem("channel " + c.name + " is not in the baseline");
    for (const Channel& b : baseline.channels)
    {
        const Channel* c = candidate.Find(b.name);
        const ChannelTolerance* t = tol.Find(b.name);
        if (!c) { problem("channel " + b.name + " is missing from the candidate"); continue; }
        if (!t) { problem("channel " + b.name + " has no tolerance"); continue; }
        const std::size_t n = static_cast<std::size_t>(baseline.width) * static_cast<std::size_t>(baseline.height);
        if (b.data.size() != n || c->data.size() != n)
        {
            problem(fmt::format("channel {} has {} values in the baseline and {} in the candidate, expected {}",
                                b.name, b.data.size(), c->data.size(), n));
            continue;
        }
        // The documented noise floor applies to committed tolerances too (they may come from
        // bit-identical runs); a tolerance of another kind (an older file) contributes nothing.
        const Metrics floorM = NoiseFloor(b.kind, baseline.width, baseline.height);
        ChannelReport cr;
        cr.name = b.name;
        cr.metrics = CompareChannel(b.data, c->data, baseline.width, baseline.height, b.kind);
        for (const NamedMetric& nm : kMetricList)
        {
            const double v = cr.metrics.*nm.member;
            const double lim = std::max(floorM.*nm.member, t->kind == b.kind ? t->limit.*nm.member : 0.0);
            if (v > lim)
            {
                cr.failures.push_back(fmt::format("{} {:.3g} > {:.3g}", nm.name, v, lim));
            }
        }
        if (cr.metrics.nonFinite > 0)
            cr.failures.push_back("nonFinite " + std::to_string(cr.metrics.nonFinite) + " > 0");
        if (!cr.failures.empty())
            r.pass = false;
        r.channels.push_back(std::move(cr));
    }
    return r;
}

ToleranceSet DeriveTolerances(std::span<const Image> runs, double margin)
{
    ToleranceSet set;
    set.margin = margin;
    set.runs = static_cast<int>(runs.size());
    if (runs.size() < 2)
        return set;
    set.width = runs[0].width;
    set.height = runs[0].height;
    for (const Image& im : runs)
        if (im.width != set.width || im.height != set.height || im.channels.size() != runs[0].channels.size())
        {
            set.channels.clear();
            return set;
        }
    for (const Channel& base : runs[0].channels)
    {
        ChannelTolerance ct;
        ct.name = base.name;
        ct.kind = base.kind;
        for (std::size_t i = 0; i < runs.size(); ++i)
            for (std::size_t j = i + 1; j < runs.size(); ++j)
            {
                const Channel* ci = runs[i].Find(base.name);
                const Channel* cj = runs[j].Find(base.name);
                if (!ci || !cj)
                    return ToleranceSet{.margin = margin, .runs = set.runs};
                const Metrics m = CompareChannel(ci->data, cj->data, set.width, set.height, base.kind);
                for (const NamedMetric& nm : kMetricList)
                    ct.observedWorst.*nm.member = std::max(ct.observedWorst.*nm.member, m.*nm.member);
            }
        const Metrics floorM = NoiseFloor(base.kind, set.width, set.height);
        for (const NamedMetric& nm : kMetricList)
            ct.limit.*nm.member = std::max(margin * (ct.observedWorst.*nm.member), floorM.*nm.member);
        set.channels.push_back(std::move(ct));
    }
    return set;
}

std::string DeviceMismatch(const ToleranceSet& tol, std::string_view candidateDevice)
{
    if (tol.device.empty() || candidateDevice.empty() || tol.device == candidateDevice)
        return {};
    return fmt::format("tolerances were measured on '{}', this render ran on '{}': re-bless on this GPU "
                       "(python tools/golden.py bless) to check it here", tol.device, candidateDevice);
}

std::string NonFiniteColour(const Image& image)
{
    for (const Channel& c : image.channels)
    {
        if (c.kind != ChannelKind::Hdr)
            continue;
        for (std::size_t i = 0; i < c.data.size(); ++i)
            if (!std::isfinite(c.data[i]))
                return fmt::format("channel {} pixel ({}, {}) is {}", c.name, i % static_cast<std::size_t>(std::max(image.width, 1)),
                                   i / static_cast<std::size_t>(std::max(image.width, 1)), c.data[i]);
    }
    return {};
}

std::string Report::Summary() const
{
    std::string s;
    for (const std::string& p : problems)
        s += "PROBLEM " + p + "\n";
    for (const ChannelReport& c : channels)
    {
        s += fmt::format("{:<4} {:<14} l1 {:.3g}  p999 {:.3g}  max {:.3g}  gross {:.3g}  tile {:.3g}",
                         c.failures.empty() ? "ok" : "FAIL", c.name, c.metrics.l1, c.metrics.p999,
                         c.metrics.maxErr, c.metrics.grossFrac, c.metrics.tileMean);
        if (c.metrics.worstTileX >= 0 && !c.failures.empty())
            s += "  worst tile (" + std::to_string(c.metrics.worstTileX * kTile) + "," +
                 std::to_string(c.metrics.worstTileY * kTile) + ")";
        s += "\n";
        for (const std::string& f : c.failures)
            s += "       " + f + "\n";
    }
    s += pass ? "PASS\n" : "FAIL\n";
    return s;
}

} // namespace bhr::golden
