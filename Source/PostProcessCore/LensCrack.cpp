#include "PostProcessCore/LensCrack.h"
#include "PostProcessCore/PostKernels.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "Utils/ThreadPool.h"

namespace bhr::post {

namespace {

constexpr float kPi = 3.14159265358979f;

struct Rng
{
    uint32_t h;
    float operator()() { h = StressHash(h); return StressU01(h); }
};

// Segment-segment intersection: parameter t along p->q, or -1.
float Intersect(Vec2 p, Vec2 q, Vec2 a, Vec2 b)
{
    const Vec2  r = q - p, e = b - a;
    const float den = r.x * e.y - r.y * e.x;
    if (std::fabs(den) < 1e-9f) return -1.0f;
    const Vec2  d = a - p;
    const float t = (d.x * e.y - d.y * e.x) / den;
    const float u = (d.x * r.y - d.y * r.x) / den;
    return (t >= 0.0f && t <= 1.0f && u >= 0.0f && u <= 1.0f) ? t : -1.0f;
}

// Run one fracture from p along heading th0 until it leaves the element (radius Rw
// about C), runs into an earlier crack, or reaches maxLen. Glass cracks run nearly
// straight: the heading bends gently with the stress field and kinks at flaws. With
// `rimNormal` (a lens in its cell) a crack nearing the free rim turns to meet it at a
// right angle. With `spawn`, the tip sometimes branches (crack branching at high
// stress), recorded for later.
float WrapPi(float a)
{
    while (a >  kPi) a -= 2.0f * kPi;
    while (a < -kPi) a += 2.0f * kPi;
    return a;
}

void March(Vec2 p, float th0, float maxLen, float ds, Vec2 C, float Rw, bool rimNormal, Rng& r,
           std::vector<CrackSeg>& segs, std::vector<std::pair<Vec2, float>>* spawn)
{
    const size_t own0 = segs.size();
    float th = th0, drift = 0.0f, len = 0.0f;
    for (int step = 0; len < maxLen; ++step)
    {
        drift = 0.95f * drift + (r() - 0.5f) * 0.012f;
        th   += drift + 0.04f * WrapPi(th0 - th);
        if (r() < 0.012f)
        {
            const float side = r();
            const float kink = r();
            th += (side < 0.5f ? -1.0f : 1.0f) * (0.12f + 0.3f * kink);
        }
        if (rimNormal)
        {
            const Vec2  rp = p - C;
            const float rl = glm::length(rp);
            const float out = std::cos(th) * rp.x + std::sin(th) * rp.y;
            if (rl > 0.7f * Rw && out > 0.0f)
            {
                const float k = 0.25f * (rl / Rw - 0.7f) / 0.3f;
                th += k * WrapPi(std::atan2(rp.y, rp.x) - th);
            }
        }
        Vec2 q = p + ds * Vec2(std::cos(th), std::sin(th));

        // Arrest on an earlier crack (or our own path, far enough back).
        float tHit = 2.0f;
        if (step >= 2)
            for (size_t i = 0; i < segs.size(); ++i)
            {
                if (i >= own0 && i + 3 >= segs.size()) continue;
                const float t = Intersect(p, q, segs[i].a, segs[i].b);
                if (t >= 0.0f && t < tHit) tHit = t;
            }
        if (tHit <= 1.0f)
        {
            segs.push_back({p, p + (q - p) * tHit});
            return;
        }
        // The rim of the element.
        const Vec2 dq = q - C;
        if (glm::dot(dq, dq) > Rw * Rw)
        {
            segs.push_back({p, C + dq * (Rw / glm::length(dq))});
            return;
        }
        segs.push_back({p, q});
        if (spawn && step > 4 && r() < 0.010f)
        {
            const float side = r();
            const float turn = r();
            spawn->push_back({q, th + (side < 0.5f ? -1.0f : 1.0f) * (0.35f + 0.3f * turn)});
        }
        p = q;
        len += ds;
    }
}

// Length of segment a-b inside the disk (c, rho).
float LengthInDisk(Vec2 a, Vec2 b, Vec2 c, float rho)
{
    const Vec2  d  = b - a, f = a - c;
    const float A  = glm::dot(d, d);
    if (A < 1e-12f) return 0.0f;
    const float B  = glm::dot(f, d);
    const float Cq = glm::dot(f, f) - rho * rho;
    const float disc = B * B - A * Cq;
    if (disc <= 0.0f) return 0.0f;
    const float sq = std::sqrt(disc);
    const float t0 = std::max((-B - sq) / A, 0.0f);
    const float t1 = std::min((-B + sq) / A, 1.0f);
    return t1 > t0 ? (t1 - t0) * std::sqrt(A) : 0.0f;
}

} // namespace

CrackGeom LensCrackGeometry(const PostProcessSettings& s, int w, int h)
{
    CrackGeom g;
    const float W = static_cast<float>(std::max(w, 1)), H = static_cast<float>(std::max(h, 1));
    const float halfDiag = 0.5f * std::sqrt(W * W + H * H);
    g.C = Vec2(0.5f * W, 0.5f * H);
    if (s.crackSite == PostProcessSettings::CrackSite::CoverGlass)
    {
        g.lens  = false;
        g.rho   = kCrackBlur * H;
        g.Re    = halfDiag + 2.0f * g.rho;
        g.kappa = 1.0f;
        g.width = kCrackWidth * H;
        g.glow  = g.rho;
        g.shiftA = 4.0f; g.shiftB = 6.0f;
    }
    else
    {
        // The element in units where its clear aperture spans one frame height; the stop
        // fills 85% of it, and from the centre to the frame corner the footprint drifts by
        // a quarter of the element (it sits a little in front of the stop).
        g.lens  = true;
        g.Re    = 0.5f * H;
        g.rho   = 0.85f * g.Re;
        g.kappa = 0.25f * g.Re / halfDiag;
        g.width = 0.04f * g.Re;      // the faces run through the thickness: a wide TIR band
        g.glow  = 0.05f * H;
        g.shiftA = 3.0f; g.shiftB = 5.0f;
    }
    return g;
}

LensCrackNet BuildLensCrackNet(const PostProcessSettings& s, int w, int h)
{
    LensCrackNet net;
    if (!CameraStressActive(s) || w <= 0 || h <= 0) return net;
    const float W = static_cast<float>(w), H = static_cast<float>(h), scale = H / 720.0f;
    const int   open = LensCracksOpen(s);
    net.geom = LensCrackGeometry(s, w, h);
    net.rho  = net.geom.rho;
    const Vec2  C  = net.geom.C;
    const float Rw = net.geom.Re;
    const float ds = 6.0f * scale * (net.geom.lens ? 0.6f : 1.0f);

    // Fracture thresholds (tidal strength), fixed and increasing, so the cracks open in
    // order and each one only ever meets the ones before it.
    for (int k = 0; k < kCrackCount; ++k)
    {
        Rng r{StressHash(s.stressSeed, static_cast<uint32_t>(k), 0xC7AC4u, 1u)};
        (void)r();                     // (was a per-seed threshold jitter; kept for the sequence)
        if (k >= open) break;
        // Tension along the tidal axis (as it was when this crack formed) opens a crack
        // perpendicular to it.
        const float hist = s.fractureAxis[k];
        const bool  unknown = !(hist > kFractureAxisUnknown + 1.0f);
        const bool  radial  = unknown ? !s.tidalAxisEnable : !(hist < kFractureAxisRadial - 1.0f);
        const float axis    = unknown ? s.tidalAxisAngle : hist;
        float heading;
        if (!radial)
        {
            const float flip = r();
            const float wobble = r();
            heading = -axis + 0.5f * kPi + (wobble - 0.5f) * 0.5f + (flip < 0.5f ? kPi : 0.0f);
        }
        else
            heading = r() * 2.0f * kPi;
        const Vec2 t(std::cos(heading), std::sin(heading));
        // Through a point in the middle of the glass, started at the rim behind it (a lens
        // breaks from an edge flaw).
        const float qx = r() - 0.5f, qy = r() - 0.5f;
        const Vec2  Q = net.geom.lens ? C + Vec2(qx, qy) * (0.8f * Rw) : C + Vec2(qx * 0.6f * W, qy * 0.6f * H);
        const Vec2  d = Q - C;
        const float b = glm::dot(d, t), c = glm::dot(d, d) - Rw * Rw;
        const Vec2  P0 = Q - t * (b + std::sqrt(std::max(b * b - c, 0.0f)) - 0.5f * ds);
        std::vector<std::pair<Vec2, float>> spawn;
        March(P0, heading, 4.0f * Rw, ds, C, Rw, net.geom.lens, r, net.segs, &spawn);
        for (const auto& [at, hb] : spawn)
            March(at, hb, (0.15f + 0.45f * r()) * Rw, ds, C, Rw, net.geom.lens, r, net.segs, nullptr);
        net.cracks = k + 1;
        net.crackEnd[k] = net.segs.size();
    }
    return net;
}

uint64_t LensCrackKey(const PostProcessSettings& s, int w, int h)
{
    if (!CameraStressActive(s) || w <= 0 || h <= 0) return 0;
    const int cracks = LensCracksOpen(s);
    if (cracks == 0) return 0;
    uint64_t hsh = 1469598103934665603ull;
    auto mix = [&](uint32_t v) { hsh = (hsh ^ v) * 1099511628211ull; };
    auto mixF = [&](float v) { uint32_t b; std::memcpy(&b, &v, 4); mix(b); };
    mix(static_cast<uint32_t>(cracks)); mix(s.stressSeed); mix(static_cast<uint32_t>(w)); mix(static_cast<uint32_t>(h));
    mix(static_cast<uint32_t>(s.crackSite));
    mixF(s.crackShear);
    for (int k = 0; k < cracks; ++k)
    {
        mixF(s.fractureAxis[k]);
        if (!(s.fractureAxis[k] > kFractureAxisUnknown + 1.0f))
        {   // the current axis decides this crack's heading
            mix(s.tidalAxisEnable ? 1u : 0u);
            mixF(s.tidalAxisAngle);
        }
    }
    return hsh;
}

void BuildLensCrackField(const LensCrackNet& net, const PostProcessSettings& s, int w, int h,
                         LensCrackField& out)
{
    out.nFrag = 0;
    out.weight.clear();
    out.scatter.clear();
    out.binTotal.fill(0.0f);
    if (net.segs.empty() || w <= 0 || h <= 0) return;

    const float W = static_cast<float>(w), H = static_cast<float>(h), scale = H / 720.0f;
    const CrackGeom& G = net.geom;
    const float rho = G.rho;
    // Footprint centre of pixel p on the glass.
    auto foot = [&](Vec2 p) { return G.C + G.kappa * (p - G.C); };

    // 1. Fragments: label the glass under every footprint by flood fill between cracks.
    const float cell = std::max(1.0f, std::min(rho / 10.0f, G.Re / 180.0f));
    const Vec2  lo   = foot(Vec2(0.0f)) - Vec2(rho + 2.0f * cell);
    const Vec2  hi   = foot(Vec2(W, H)) + Vec2(rho + 2.0f * cell);
    const int   gw   = static_cast<int>(std::ceil((hi.x - lo.x) / cell));
    const int   gh   = static_cast<int>(std::ceil((hi.y - lo.y) / cell));
    auto cellOf = [&](Vec2 p, int& cx, int& cy) {
        cx = static_cast<int>(std::floor((p.x - lo.x) / cell));
        cy = static_cast<int>(std::floor((p.y - lo.y) / cell));
        return cx >= 0 && cy >= 0 && cx < gw && cy < gh;
    };
    // Outside the glass (beyond its rim: the cell / the mount) passes no light.
    std::vector<uint8_t> outside(static_cast<size_t>(gw) * gh, 0);
    for (int y = 0; y < gh; ++y)
        for (int x = 0; x < gw; ++x)
        {
            const Vec2 c = lo + (Vec2(static_cast<float>(x), static_cast<float>(y)) + 0.5f) * cell - G.C;
            outside[static_cast<size_t>(y) * gw + x] = glm::dot(c, c) > G.Re * G.Re ? 1 : 0;
        }
    // One labelling per crack level (the segments of cracks 0..k): 0 open, -1 crack,
    // > 0 region id; area[id] in cells.
    auto labelLevel = [&](size_t nSeg, std::vector<int>& lab, std::vector<int>& area) {
        lab.assign(static_cast<size_t>(gw) * gh, 0);
        for (size_t c = 0; c < lab.size(); ++c) if (outside[c]) lab[c] = -2;
        for (size_t si = 0; si < nSeg; ++si)
        {
            const CrackSeg& sg = net.segs[si];
            const float L = glm::length(sg.b - sg.a);
            const int   n = std::max(1, static_cast<int>(std::ceil(L / (0.4f * cell))));
            for (int i = 0; i <= n; ++i)
            {
                int cx, cy;
                if (cellOf(sg.a + (sg.b - sg.a) * (static_cast<float>(i) / n), cx, cy))
                    lab[static_cast<size_t>(cy) * gw + cx] = -1;
            }
        }
        area.assign(1, 0);
        std::vector<int> stack;
        for (int y0 = 0; y0 < gh; ++y0)
            for (int x0 = 0; x0 < gw; ++x0)
            {
                if (lab[static_cast<size_t>(y0) * gw + x0] != 0) continue;
                const int id = static_cast<int>(area.size());
                area.push_back(0);
                stack.assign(1, y0 * gw + x0);
                lab[static_cast<size_t>(y0) * gw + x0] = id;
                while (!stack.empty())
                {
                    const int i = stack.back(); stack.pop_back();
                    ++area[id];
                    const int x = i % gw, y = i / gw;
                    const int nb[4] = {x > 0 ? i - 1 : -1, x + 1 < gw ? i + 1 : -1, y > 0 ? i - gw : -1, y + 1 < gh ? i + gw : -1};
                    for (int j : nb)
                        if (j >= 0 && lab[j] == 0) { lab[j] = id; stack.push_back(j); }
                }
            }
    };
    auto byArea = [](const std::vector<int>& area, std::vector<int> ids) {
        std::stable_sort(ids.begin(), ids.end(), [&](int a, int b) { return area[a] > area[b]; });
        return ids;
    };
    // A fragment settled at its own tilt: an image shift. Fixed once formed (the face
    // and the tilt do not follow the current stress), times crackShear. Directions are
    // spread around the circle (golden angle) so neighbours shear against each other.
    const float shear = std::max(s.crackShear, 0.0f);
    auto delta = [&](int level, int rank) {
        const uint32_t salt = level == 0 ? 0xF4A6u : (0xF4A6u ^ (static_cast<uint32_t>(level) << 20));
        Rng r0{StressHash(s.stressSeed, 0u, salt, 2u)};
        const float a0 = r0() * 2.0f * kPi;
        Rng r{StressHash(s.stressSeed, static_cast<uint32_t>(rank), salt, 2u)};
        const float a = a0 + static_cast<float>(rank) * 2.39996323f + (r() - 0.5f) * 0.6f;
        const float m = (G.shiftA + G.shiftB * r()) * scale * shear;
        return m * Vec2(std::cos(a), std::sin(a));
    };

    // 1. Fragments, level by level: the first crack's pieces (the largest is the
    //    reference), then each later crack splits pieces that already exist. Of the
    //    children of one parent the largest keeps the parent's shift exactly.
    std::vector<int>  lab, area, prevLab;
    std::vector<Vec2> regShift, prevShift;
    for (int lvl = 0; lvl < net.cracks; ++lvl)
    {
        labelLevel(net.crackEnd[lvl], lab, area);
        const int nReg = static_cast<int>(area.size()) - 1;
        regShift.assign(area.size(), Vec2(0.0f));
        if (lvl == 0)
        {
            std::vector<int> ids(nReg);
            for (int i = 0; i < nReg; ++i) ids[i] = i + 1;
            const std::vector<int> order = byArea(area, ids);
            for (int i = 1; i < nReg; ++i) regShift[order[i]] = delta(0, i);
        }
        else
        {
            // Parent: the majority label of the previous level over the region's cells.
            std::vector<std::vector<std::pair<int, int>>> votes(area.size());
            for (size_t c = 0; c < lab.size(); ++c)
            {
                const int l = lab[c], pl = prevLab[c];
                if (l <= 0 || pl <= 0) continue;
                auto& v = votes[l];
                auto it = std::find_if(v.begin(), v.end(), [&](const auto& e) { return e.first == pl; });
                if (it == v.end()) v.push_back({pl, 1}); else ++it->second;
            }
            std::vector<int> parent(area.size(), 0);
            std::vector<std::vector<int>> children(prevShift.size());
            for (int id = 1; id <= nReg; ++id)
            {
                int best = 0, cnt = -1;
                for (const auto& [pl, n] : votes[id]) if (n > cnt) { cnt = n; best = pl; }
                parent[id] = best;
                if (best > 0) children[best].push_back(id);
            }
            for (size_t pId = 1; pId < children.size(); ++pId)
            {
                const std::vector<int> order = byArea(area, children[pId]);
                for (size_t i = 0; i < order.size(); ++i)
                    regShift[order[i]] = prevShift[pId] + (i == 0 ? Vec2(0.0f) : delta(lvl, static_cast<int>(i)));
            }
        }
        prevLab.swap(lab);
        prevShift = regShift;
        lab = prevLab;    // the final level stays in `lab` after the loop
    }

    // The largest final pieces get their own image; an overflow piece rides with the
    // kept fragment whose shift is closest to its own.
    std::vector<int> ids(area.size() - 1);
    for (size_t i = 0; i < ids.size(); ++i) ids[i] = static_cast<int>(i) + 1;
    const std::vector<int> order = byArea(area, ids);
    std::vector<int> frag(area.size(), 0);
    out.nFrag = std::min<int>(static_cast<int>(order.size()), kCamMaxFrags);
    if (out.nFrag == 0) return;
    for (int i = 0; i < kCamMaxFrags; ++i) out.shift[i] = Vec2(0.0f);
    for (int i = 0; i < out.nFrag; ++i)
    {
        frag[order[i]] = i;
        out.shift[i] = regShift[order[i]];
    }
    for (size_t i = static_cast<size_t>(out.nFrag); i < order.size(); ++i)
    {
        int best = 0;
        float bd = 1e30f;
        for (int k = 0; k < out.nFrag; ++k)
        {
            const Vec2 dv = regShift[order[i]] - out.shift[k];
            if (glm::dot(dv, dv) < bd) { bd = glm::dot(dv, dv); best = k; }
        }
        frag[order[i]] = best;
    }

    // 2. Per texel: fragment shares in the footprint (Vogel disk on the label grid) and
    //    the light hitting crack faces, by orientation. Computed on a grid of `cs` px (the
    //    lens element's footprint is most of the stop, so its field is smooth: a coarse
    //    grid, bilinear up to the 2 px output grid).
    out.step = 2;
    out.qw = (w + out.step - 1) / out.step;
    out.qh = (h + out.step - 1) / out.step;
    out.glowTexels = G.glow / static_cast<float>(out.step);
    const int cs  = G.lens ? 16 : out.step;
    const int cw  = (w + cs - 1) / cs, ch = (h + cs - 1) / cs;
    std::vector<float> cWeight(static_cast<size_t>(cw) * ch * kCamMaxFrags, 0.0f);
    std::vector<float> cScatter(static_cast<size_t>(cw) * ch * kCrackBins, 0.0f);

    // Segment buckets (cells of rho over the label grid) for the footprint queries.
    const int bw = static_cast<int>(std::ceil((hi.x - lo.x) / rho)) + 1;
    const int bh = static_cast<int>(std::ceil((hi.y - lo.y) / rho)) + 1;
    auto bx = [&](float x) { return std::clamp(static_cast<int>(std::floor((x - lo.x) / rho)), 0, bw - 1); };
    auto by = [&](float y) { return std::clamp(static_cast<int>(std::floor((y - lo.y) / rho)), 0, bh - 1); };
    std::vector<std::vector<int>> bucket(static_cast<size_t>(bw) * bh);
    for (size_t i = 0; i < net.segs.size(); ++i)
    {
        const CrackSeg& sg = net.segs[i];
        for (int y = by(std::min(sg.a.y, sg.b.y)); y <= by(std::max(sg.a.y, sg.b.y)); ++y)
            for (int x = bx(std::min(sg.a.x, sg.b.x)); x <= bx(std::max(sg.a.x, sg.b.x)); ++x)
                bucket[static_cast<size_t>(y) * bw + x].push_back(static_cast<int>(i));
    }

    // Light on the crack faces: crack length in the footprint x the faces' width, over
    // the footprint's area. Fixed once formed.
    const float perLen = G.width / (kPi * rho * rho);

    const int kTaps = G.lens ? 256 : 64;
    bhr::ParallelFor(static_cast<size_t>(ch), [&](size_t cyi)
    {
        const int cy = static_cast<int>(cyi);
        std::vector<int> seen;
        for (int cx = 0; cx < cw; ++cx)
        {
            const Vec2 p((static_cast<float>(cx) + 0.5f) * cs - 0.5f, (static_cast<float>(cy) + 0.5f) * cs - 0.5f);
            const Vec2 fc = foot(p);
            const size_t q = static_cast<size_t>(cy) * cw + cx;
            float* wv = &cWeight[q * kCamMaxFrags];
            int    cnt = 0;
            for (int i = 0; i < kTaps; ++i)
            {
                const float rr = rho * std::sqrt((static_cast<float>(i) + 0.5f) / kTaps);
                const float th = static_cast<float>(i) * 2.39996323f;
                int gx, gy;
                if (!cellOf(fc + rr * Vec2(std::cos(th), std::sin(th)), gx, gy)) continue;
                const int l = lab[static_cast<size_t>(gy) * gw + gx];
                if (l <= 0) continue;
                wv[frag[l]] += 1.0f;
                ++cnt;
            }
            if (cnt > 0) for (int k = 0; k < kCamMaxFrags; ++k) wv[k] /= static_cast<float>(cnt);
            else wv[0] = 1.0f;

            // Crack faces in the footprint.
            float* sc = &cScatter[q * kCrackBins];
            seen.clear();
            for (int yy = by(fc.y - rho); yy <= by(fc.y + rho); ++yy)
                for (int xx = bx(fc.x - rho); xx <= bx(fc.x + rho); ++xx)
                    for (int si : bucket[static_cast<size_t>(yy) * bw + xx])
                    {
                        if (std::find(seen.begin(), seen.end(), si) != seen.end()) continue;
                        seen.push_back(si);
                        const CrackSeg& sg = net.segs[si];
                        const float L = LengthInDisk(sg.a, sg.b, fc, rho);
                        if (L <= 0.0f) continue;
                        // The streak runs along the crack's normal; orientation mod pi.
                        const Vec2 dv = sg.b - sg.a;
                        float ang = std::atan2(dv.y, dv.x) + 0.5f * kPi;
                        ang = std::fmod(ang + 2.0f * kPi, kPi);
                        const float fb = ang / kPi * kCrackBins;
                        const int   b0 = static_cast<int>(fb) % kCrackBins;
                        const float t  = fb - std::floor(fb);
                        sc[b0] += (1.0f - t) * L * perLen;
                        sc[(b0 + 1) % kCrackBins] += t * L * perLen;
                    }
            for (int b = 0; b < kCrackBins; ++b) sc[b] = std::min(sc[b], 0.5f);
        }
    });

    // Up to the output grid.
    const size_t nq = static_cast<size_t>(out.qw) * out.qh;
    out.weight.assign(nq * kCamMaxFrags, 0.0f);
    out.scatter.assign(nq * kCrackBins, 0.0f);
    if (cs == out.step)
    {
        out.weight  = std::move(cWeight);
        out.scatter = std::move(cScatter);
    }
    else
    {
        bhr::ParallelFor(static_cast<size_t>(out.qh), [&](size_t qy)
        {
            const float fy = std::clamp(((static_cast<float>(qy) + 0.5f) * out.step) / cs - 0.5f, 0.0f, static_cast<float>(ch - 1));
            const int   y0 = static_cast<int>(fy), y1 = std::min(y0 + 1, ch - 1);
            const float ty = fy - static_cast<float>(y0);
            for (int qx = 0; qx < out.qw; ++qx)
            {
                const float fx = std::clamp(((static_cast<float>(qx) + 0.5f) * out.step) / cs - 0.5f, 0.0f, static_cast<float>(cw - 1));
                const int   x0 = static_cast<int>(fx), x1 = std::min(x0 + 1, cw - 1);
                const float tx = fx - static_cast<float>(x0);
                const size_t c00 = static_cast<size_t>(y0) * cw + x0, c01 = static_cast<size_t>(y0) * cw + x1;
                const size_t c10 = static_cast<size_t>(y1) * cw + x0, c11 = static_cast<size_t>(y1) * cw + x1;
                const float w00 = (1 - tx) * (1 - ty), w01 = tx * (1 - ty), w10 = (1 - tx) * ty, w11 = tx * ty;
                const size_t q = qy * out.qw + static_cast<size_t>(qx);
                for (int k = 0; k < kCamMaxFrags; ++k)
                    out.weight[q * kCamMaxFrags + k] = w00 * cWeight[c00 * kCamMaxFrags + k] + w01 * cWeight[c01 * kCamMaxFrags + k]
                                                     + w10 * cWeight[c10 * kCamMaxFrags + k] + w11 * cWeight[c11 * kCamMaxFrags + k];
                for (int b = 0; b < kCrackBins; ++b)
                    out.scatter[q * kCrackBins + b] = w00 * cScatter[c00 * kCrackBins + b] + w01 * cScatter[c01 * kCrackBins + b]
                                                    + w10 * cScatter[c10 * kCrackBins + b] + w11 * cScatter[c11 * kCrackBins + b];
            }
        });
    }
    for (size_t q = 0; q < nq; ++q)
        for (int b = 0; b < kCrackBins; ++b) out.binTotal[b] += out.scatter[q * kCrackBins + b];
}

CamCrackSample SampleLensCrack(const LensCrackField& f, int px, int py)
{
    return SampleCrackField(f.weight.data(), f.scatter.data(), f.shift.data(), f.qw, f.qh, f.step,
                            f.Active() ? f.nFrag : 0, kCrackBins, px, py);
}

void BuildCrackKernel(int bin, int ch, size_t nx, size_t ny, int reach, float texelsPerHeight,
                      float glowTexels, std::vector<Cplx>& out)
{
    // Streak along the crack normal (bin centre angle), from slits of several widths:
    // the main crack gap and the hackle chips along its faces. A slit of width e puts
    // its light in sinc^2(x / R) with R ~ lambda / e: reach R_i (texels at 550 nm)
    // log-spaced, energy share ~ R^-0.5 (wide chips block more light, reach less).
    const float q = texelsPerHeight / 360.0f;
    const float R[6] = {5.0f * q, 12.0f * q, 28.0f * q, 64.0f * q, 150.0f * q, 340.0f * q};
    const float lamC[3] = {610.0f, 550.0f, 465.0f};
    const float ang = (static_cast<float>(bin) + 0.5f) / kCrackBins * kPi;
    const Vec2  U(std::cos(ang), std::sin(ang)), V(-U.y, U.x);

    const int span = 2 * reach + 1;
    std::vector<float> streak(static_cast<size_t>(span) * span, 0.0f), haze(streak.size(), 0.0f);
    double sumS = 0.0, sumH = 0.0;
    const float r0 = glowTexels;   // reflected glow
    for (int dy = -reach; dy <= reach; ++dy)
        for (int dx = -reach; dx <= reach; ++dx)
        {
            const Vec2  d(static_cast<float>(dx), static_cast<float>(dy));
            const float r2 = glm::dot(d, d);
            if (r2 > static_cast<float>(reach) * reach) continue;
            const float al = std::fabs(glm::dot(d, U)), ac = glm::dot(d, V);
            // Across: the crack's length in the footprint makes the streak thin; its
            // curvature fans it slightly.
            const float sg = 0.7f + 0.06f * al;
            const float g  = std::exp(-0.5f * ac * ac / (sg * sg)) / sg;
            float p = 0.0f;
            for (int l = -1; l <= 1; ++l)   // spectral spread within the channel
            {
                const float lam = lamC[ch] + 25.0f * static_cast<float>(l);
                for (int i = 0; i < 6; ++i)
                {
                    const float Ri = R[i] * lam / 550.0f;
                    const float x  = kPi * al / Ri;
                    const float sc = x < 1e-4f ? 1.0f : std::sin(x) / x;
                    p += sc * sc / Ri * std::pow(R[i], -0.5f);
                }
            }
            const size_t k = static_cast<size_t>(dy + reach) * span + (dx + reach);
            streak[k] = p * g;
            haze[k] = std::exp(-0.5f * r2 / (r0 * r0));
            sumS += streak[k];
            sumH += haze[k];
        }
    // Half reflected into the glow, half diffracted into the streaks.
    const float kS = sumS > 0.0 ? static_cast<float>(0.5 / sumS) : 0.0f;
    const float kH = sumH > 0.0 ? static_cast<float>(0.5 / sumH) : 0.0f;
    out.assign(nx * ny, Cplx(0.0f, 0.0f));
    for (int dy = -reach; dy <= reach; ++dy)
        for (int dx = -reach; dx <= reach; ++dx)
        {
            const size_t k = static_cast<size_t>(dy + reach) * span + (dx + reach);
            const size_t x = static_cast<size_t>((dx + static_cast<int>(nx)) % static_cast<int>(nx));
            const size_t y = static_cast<size_t>((dy + static_cast<int>(ny)) % static_cast<int>(ny));
            out[y * nx + x] = Cplx(kS * streak[k] + kH * haze[k], 0.0f);
        }
    Fft2D(out, nx, ny, -1, [](size_t n, auto&& fn) { bhr::ParallelFor(n, fn); });
}

} // namespace bhr::post
