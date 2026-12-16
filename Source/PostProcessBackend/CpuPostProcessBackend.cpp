#include "PostProcessBackend/CpuPostProcessBackend.h"
#include "PostProcessCore/PostKernels.h"

#include <algorithm>
#include <cmath>

#include "PostProcessCore/LensBloom.h"
#include "PostProcessCore/Vhs.h"
#include "Utils/ThreadPool.h"

namespace bhr::post {

// Every loop below writes only its own output slot per index, so the blocks the
// shared pool hands out are disjoint and need no synchronization.
using bhr::ParallelFor;

bool CpuPostProcessBackend::Init(uint32_t frameWidth, uint32_t frameHeight)
{
    Resize(frameWidth, frameHeight);
    return true;
}

void CpuPostProcessBackend::Resize(uint32_t frameWidth, uint32_t frameHeight)
{
    m_width  = frameWidth;
    m_height = frameHeight;

    const size_t n = static_cast<size_t>(frameWidth) * frameHeight;
    m_input.assign(n, Half4{});
    m_output.assign(n, Half4{});

    for (int i = 0; i < kBloomLevels; ++i)
    {
        m_bloomW[i] = BloomMipDim(frameWidth,  i);
        m_bloomH[i] = BloomMipDim(frameHeight, i);
        m_bloom[i].assign(static_cast<size_t>(m_bloomW[i]) * m_bloomH[i], Half4{});
    }

    // Flare layer is half-res (mip0 size); emitters are a fixed-capacity scratch.
    m_flareW = m_bloomW[0];
    m_flareH = m_bloomH[0];
    m_flare.assign(static_cast<size_t>(m_flareW) * m_flareH, Half4{});
    m_emitters.assign(kMaxFlareEmitters, FlareEmitter{});
    m_hitSource.clear();
    m_hitSourceValid = false;
    m_opticsValid = m_smearValid = false;
}

void CpuPostProcessBackend::Shutdown()
{
    m_width = m_height = 0;
    m_input.clear();
    m_output.clear();
    for (auto& b : m_bloom) b.clear();
    m_flare.clear();
    m_flareW = m_flareH = 0;
    m_emitters.clear();
    m_hitSource.clear();
    m_hitSourceValid = false;
    m_opticsValid = m_smearValid = false;
}

void CpuPostProcessBackend::StageBloom(const PostProcessSettings& s)
{
    if (!s.bloomEnable)
        return; // pyramid is only consumed by the bloom add now (flare extracts
                // its emitters straight from the HDR input, not the pyramid)

    const float exposure = std::exp2(s.exposureEV);
    const int   w = static_cast<int>(m_width);
    const int   h = static_cast<int>(m_height);

    // Camera stress: bloom the radiation hits too (private copy, see StageSensorHits).
    const bool   hits = m_hitSourceValid && s.stressRadiation > 0.0f;
    const Half4* src  = hits ? m_hitSource.data() : StressSource();
    m_hitSourceValid  = false;

    if (s.bloomMode == PostProcessSettings::BloomMode::Lens)
    {
        StageLensBloom(s, src);
        return;
    }

    // Level 0: bright-pass + Karis downsample of the (exposed) HDR.
    {
        const int mw = static_cast<int>(m_bloomW[0]);
        const int mh = static_cast<int>(m_bloomH[0]);
        Half4* dst = m_bloom[0].data();
        ParallelFor(static_cast<size_t>(mw) * mh, [&](size_t i)
        {
            int x = static_cast<int>(i % mw), y = static_cast<int>(i / mw);
            Vec3 v = BloomBrightDownsamplePixel(src, w, h, x, y, exposure, s.bloomThreshold, s.bloomKnee);
            dst[i] = geo::ToHalf4(v, 1.0f);
        });
    }

    // Levels 1..N-1: plain box downsample of the previous level.
    for (int lvl = 1; lvl < kBloomLevels; ++lvl)
    {
        const int mw = static_cast<int>(m_bloomW[lvl]);
        const int mh = static_cast<int>(m_bloomH[lvl]);
        const int sw = static_cast<int>(m_bloomW[lvl - 1]);
        const int sh = static_cast<int>(m_bloomH[lvl - 1]);
        const Half4* src = m_bloom[lvl - 1].data();
        Half4* dst = m_bloom[lvl].data();
        ParallelFor(static_cast<size_t>(mw) * mh, [&](size_t i)
        {
            int x = static_cast<int>(i % mw), y = static_cast<int>(i / mw);
            Vec3 v = BloomDownsamplePixel(src, sw, sh, x, y);
            dst[i] = geo::ToHalf4(v, 1.0f);
        });
    }

    // Upsample chain: accumulate coarse levels into finer ones (mipN -> ... -> mip0).
    for (int coarse = kBloomLevels - 1; coarse >= 1; --coarse)
    {
        const int fine  = coarse - 1;
        const int fw = static_cast<int>(m_bloomW[fine]);
        const int fh = static_cast<int>(m_bloomH[fine]);
        const int cw = static_cast<int>(m_bloomW[coarse]);
        const int ch = static_cast<int>(m_bloomH[coarse]);
        const Half4* coarseBuf = m_bloom[coarse].data();
        Half4* fineBuf = m_bloom[fine].data();
        ParallelFor(static_cast<size_t>(fw) * fh, [&](size_t i)
        {
            int x = static_cast<int>(i % fw), y = static_cast<int>(i / fw);
            Vec3 existing = Vec3(LoadHalf4(fineBuf, x, y, fw));
            Vec3 v = BloomUpsamplePixel(coarseBuf, cw, ch, existing, fw, fh, x, y, s.bloomScatter);
            fineBuf[i] = geo::ToHalf4(v, 1.0f);
        });
    }
}

void CpuPostProcessBackend::StageLensBloom(const PostProcessSettings& s, const Half4* src)
{
    const int   w = static_cast<int>(m_width), h = static_cast<int>(m_height);
    const int   mw = static_cast<int>(m_bloomW[0]), mh = static_cast<int>(m_bloomH[0]);
    const float expo = std::exp2(s.exposureEV);

    const LensBloomGrid grid = LensBloomGridSize(s, mw, mh);
    const size_t nx = grid.nx, ny = grid.ny;
    if (nx != m_lensNx || ny != m_lensNy)
    {
        m_lensNx = nx; m_lensNy = ny;
        m_lensKernelHash = 0;
    }
    const uint64_t kh = LensKernelHash(s, nx, ny, mh);
    if (kh != m_lensKernelHash)
    {
        BuildLensKernel(s, nx, ny, mh, m_flareModel, m_lensKernel);
        m_lensKernelHash = kh;
    }

    // Half-res exposed image (2x2 box), one channel at a time through the grid.
    const float invN = 1.0f / static_cast<float>(nx * ny);
    std::vector<Vec3> out(static_cast<size_t>(mw) * mh, Vec3(0.0f));
    auto pf = [](size_t n, auto&& fn) { ParallelFor(n, fn); };
    for (int ch = 0; ch < 3; ++ch)
    {
        m_lensGrid.assign(nx * ny, Cplx(0.0f, 0.0f));
        ParallelFor(static_cast<size_t>(mh), [&](size_t yy)
        {
            const int y = static_cast<int>(yy);
            for (int x = 0; x < mw; ++x)
            {
                m_lensGrid[yy * nx + static_cast<size_t>(x)] = Cplx(LensBloomSourceTexel(src, w, h, x, y, ch, expo), 0.0f);
            }
        });
        Fft2D(m_lensGrid, nx, ny, -1, pf);
        const std::vector<Cplx>& k = m_lensKernel[ch];
        ParallelFor(nx * ny, [&](size_t i) { m_lensGrid[i] *= k[i]; });
        Fft2D(m_lensGrid, nx, ny, +1, pf);
        ParallelFor(static_cast<size_t>(mh), [&](size_t yy)
        {
            for (int x = 0; x < mw; ++x)
                out[yy * mw + static_cast<size_t>(x)][ch] = std::max(m_lensGrid[yy * nx + static_cast<size_t>(x)].real() * invN, 0.0f);
        });
    }
    Half4* dst = m_bloom[0].data();
    ParallelFor(out.size(), [&](size_t i) { dst[i] = geo::ToHalf4(out[i], 1.0f); });
}

// Whole-image ghosts. A ghost is the light of two internal reflections: each source
// point lands at centre + m * (source - centre) (m = 1 - axial; m < 0 flips it
// through the centre) spread over the ghost's iris. For an image that is
//     ghost(p) = k / m^2 * (image scaled by m about the centre) (*) iris(p)
// (the 1/m^2 keeps the energy: a shrunk copy is brighter). Done per ghost on a
// quarter-res grid by FFT, all ghosts summed in frequency space, one inverse.
void CpuPostProcessBackend::StageImageGhosts(const PostProcessSettings& s)
{
    const FlareGhost* ghosts = m_flareModel.ghosts.data();
    const int         numG   = static_cast<int>(m_flareModel.ghosts.size());
    if (numG == 0) return;

    const int   w = static_cast<int>(m_width), h = static_cast<int>(m_height);
    const int   qw = (w + 3) / 4, qh = (h + 3) / 4;
    const float expo   = std::exp2(s.exposureEV);
    const float aspect = static_cast<float>(w) / static_cast<float>(h);
    auto pf = [](size_t n, auto&& fn) { ParallelFor(n, fn); };

    // 1. Source: exposed, quarter res, times the entrance-pupil vignetting of its
    //    position (the same far-off-axis falloff the point ghosts use), plus a
    //    box mip chain so a strongly shrunk ghost (|m| << 1) does not alias.
    std::vector<std::vector<Vec3>> mip(1, std::vector<Vec3>(static_cast<size_t>(qw) * qh));
    std::vector<int> mw(1, qw), mh(1, qh);
    ParallelFor(static_cast<size_t>(qh), [&](size_t yy)
    {
        const int y = static_cast<int>(yy);
        for (int x = 0; x < qw; ++x)
        {
            Vec3 acc(0.0f);
            for (int j = 0; j < 4; ++j)
                for (int i = 0; i < 4; ++i)
                {
                    const Vec3 v = Vec3(LoadHalf4Clamped(m_input.data(), 4 * x + i, 4 * y + j, w, h));
                    if (std::isfinite(v.x + v.y + v.z)) acc += glm::max(v, Vec3(0.0f));
                }
            Vec2 axis = Vec2(0.5f) - (Vec2(x, y) + 0.5f) / Vec2(qw, qh);
            axis.x *= aspect;
            const float tv   = std::clamp((1.7f - glm::length(axis)) / 1.3f, 0.0f, 1.0f);
            const float vign = tv * tv * (3.0f - 2.0f * tv);
            mip[0][yy * qw + static_cast<size_t>(x)] = acc * (expo * vign / 16.0f);
        }
    });
    while (mw.back() > 8 && mh.back() > 8 && mip.size() < 6)
    {
        const int pw = mw.back(), ph = mh.back(), cw = (pw + 1) / 2, ch = (ph + 1) / 2;
        std::vector<Vec3> next(static_cast<size_t>(cw) * ch);
        const std::vector<Vec3>& prev = mip.back();
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x)
            {
                Vec3 a(0.0f);
                for (int j = 0; j < 2; ++j)
                    for (int i = 0; i < 2; ++i)
                        a += prev[static_cast<size_t>(std::min(2 * y + j, ph - 1)) * pw + std::min(2 * x + i, pw - 1)];
                next[static_cast<size_t>(y) * cw + x] = 0.25f * a;
            }
        mip.push_back(std::move(next));
        mw.push_back(cw);
        mh.push_back(ch);
    }
    auto sampleMip = [&](int lvl, float fx, float fy) -> Vec3 {     // fx, fy in level-0 pixels
        const float sc = 1.0f / static_cast<float>(1 << lvl);
        const float x = fx * sc - 0.5f, y = fy * sc - 0.5f;
        const int   x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
        const float tx = x - x0, ty = y - y0;
        const int   lw = mw[lvl], lh = mh[lvl];
        auto at = [&](int xi, int yi) {
            return (xi < 0 || yi < 0 || xi >= lw || yi >= lh) ? Vec3(0.0f) : mip[lvl][static_cast<size_t>(yi) * lw + xi];
        };
        return glm::mix(glm::mix(at(x0, y0), at(x0 + 1, y0), tx), glm::mix(at(x0, y0 + 1), at(x0 + 1, y0 + 1), tx), ty);
    };

    // 2. Grid: the frame plus a margin of the largest iris on every side (so a
    //    ghost just outside the frame still blurs into it), padded to a power of
    //    two with >= that margin again, so the circular convolution stays linear.
    float rMaxH = 0.0f;
    for (int g = 0; g < numG; ++g)
        rMaxH = std::max(rMaxH, ghosts[g].radius * (1.0f + ghosts[g].chroma) * 1.02f);
    const int    R  = static_cast<int>(std::ceil(rMaxH * qh)) + 1;     // iris reach, grid texels
    const int    gw = qw + 2 * R, gh = qh + 2 * R;                     // gathered region
    const size_t nx = NextPow2(static_cast<size_t>(gw + R)), ny = NextPow2(static_cast<size_t>(gh + R));
    const float  texelArea = 1.0f / (static_cast<float>(qh) * qh);     // frame-height^2

    std::array<std::vector<Cplx>, 3> acc;
    for (auto& a : acc) a.assign(nx * ny, Cplx(0.0f, 0.0f));
    std::vector<Cplx> img(nx * ny), ker(nx * ny);
    const Vec2 c(0.5f * qw, 0.5f * qh);

    for (int g = 0; g < numG; ++g)
    {
        const FlareGhost& gh0 = ghosts[g];
        float m = 1.0f - gh0.axial;
        if (std::fabs(m) < 0.02f) m = std::copysign(0.02f, m);
        const float k = gh0.intensity * s.ghostStrength * kImageGhostGain / (m * m);
        if (!(k > 0.0f) || gh0.radius <= 0.0f) continue;
        const int lvl = std::clamp(static_cast<int>(std::floor(std::log2(1.0f / std::fabs(m)))), 0,
                                   static_cast<int>(mip.size()) - 1);
        const float chromaScale[3] = {1.0f + gh0.chroma, 1.0f, 1.0f - gh0.chroma};
        const float norm = texelArea / (3.14159265f * gh0.radius * gh0.radius);
        const int   rg   = std::min(R, static_cast<int>(std::ceil(gh0.radius * (1.0f + gh0.chroma) * 1.02f * qh)) + 1);

        for (int ch = 0; ch < 3; ++ch)
        {
            // The image this ghost sees: grid texel (gx, gy) is frame texel (gx-R, gy-R).
            std::fill(img.begin(), img.end(), Cplx(0.0f, 0.0f));
            ParallelFor(static_cast<size_t>(gh), [&](size_t yy)
            {
                for (int gx = 0; gx < gw; ++gx)
                {
                    const Vec2 q(gx - R + 0.5f, static_cast<float>(yy) - R + 0.5f);
                    const Vec2 src = c + (q - c) / m;
                    img[yy * nx + static_cast<size_t>(gx)] = Cplx(k * gh0.tint[ch] * sampleMip(lvl, src.x, src.y)[ch], 0.0f);
                }
            });
            Fft2D(img, nx, ny, -1, pf);

            // This ghost's iris, the same profile the point ghosts draw.
            std::fill(ker.begin(), ker.end(), Cplx(0.0f, 0.0f));
            for (int dy = -rg; dy <= rg; ++dy)
                for (int dx = -rg; dx <= rg; ++dx)
                {
                    const Vec2  d(static_cast<float>(dx) / qh, static_cast<float>(dy) / qh);
                    const float q = ApertureCoord(d, gh0.radius, s.apertureBlades, s.apertureRotation,
                                                  s.apertureRoundness, s.apertureCurvature);
                    const float v = GhostProfile(q / chromaScale[ch], gh0.softness, gh0.ring) * norm;
                    if (v <= 0.0f) continue;
                    const size_t x = static_cast<size_t>((dx + static_cast<int>(nx)) % static_cast<int>(nx));
                    const size_t y = static_cast<size_t>((dy + static_cast<int>(ny)) % static_cast<int>(ny));
                    ker[y * nx + x] = Cplx(v, 0.0f);
                }
            Fft2D(ker, nx, ny, -1, pf);
            std::vector<Cplx>& a = acc[ch];
            ParallelFor(nx * ny, [&](size_t i) { a[i] += img[i] * ker[i]; });
        }
    }

    // 3. Back to space, crop the frame, add onto the half-res flare layer.
    std::vector<Vec3> layer(static_cast<size_t>(qw) * qh, Vec3(0.0f));
    const float invN = 1.0f / static_cast<float>(nx * ny);
    for (int ch = 0; ch < 3; ++ch)
    {
        Fft2D(acc[ch], nx, ny, +1, pf);
        for (int y = 0; y < qh; ++y)
            for (int x = 0; x < qw; ++x)
                layer[static_cast<size_t>(y) * qw + x][ch] =
                    std::max(acc[ch][static_cast<size_t>(y + R) * nx + static_cast<size_t>(x + R)].real() * invN, 0.0f);
    }
    const int fw = static_cast<int>(m_flareW), fh = static_cast<int>(m_flareH);
    Half4*    dst = m_flare.data();
    ParallelFor(static_cast<size_t>(fw) * fh, [&](size_t i)
    {
        const int   x = static_cast<int>(i % fw), y = static_cast<int>(i / fw);
        const float lx = (x + 0.5f) * qw / fw - 0.5f, ly = (y + 0.5f) * qh / fh - 0.5f;
        const int   x0 = std::clamp(static_cast<int>(std::floor(lx)), 0, qw - 1), y0 = std::clamp(static_cast<int>(std::floor(ly)), 0, qh - 1);
        const int   x1 = std::min(x0 + 1, qw - 1), y1 = std::min(y0 + 1, qh - 1);
        const float tx = std::clamp(lx - x0, 0.0f, 1.0f), ty = std::clamp(ly - y0, 0.0f, 1.0f);
        auto at = [&](int xi, int yi) { return layer[static_cast<size_t>(yi) * qw + xi]; };
        const Vec3 v = glm::mix(glm::mix(at(x0, y0), at(x1, y0), tx), glm::mix(at(x0, y1), at(x1, y1), tx), ty);
        dst[i] = geo::ToHalf4(Vec3(LoadHalf4(dst, x, y, fw)) + v, 1.0f);
    });
}

void CpuPostProcessBackend::StageFlare(const PostProcessSettings& s)
{
    if (!s.flareEnable)
        return;

    // Rebuild the host model only when the aperture/lens settings change.
    if (!m_flareModel.valid || m_flareModel.hash != LensFlareModelHash(s))
        BuildLensFlareModel(s, m_flareModel);

    // Per-frame emitters from the HDR light texture + explicit point lights.
    const int numEmitters = ExtractFlareEmitters(m_input.data(),
                                                 static_cast<int>(m_width), static_cast<int>(m_height),
                                                 s, m_emitters.data(), kMaxFlareEmitters);

    const int   fw     = static_cast<int>(m_flareW);
    const int   fh     = static_cast<int>(m_flareH);
    const float aspect = (m_height > 0) ? static_cast<float>(m_width) / static_cast<float>(m_height) : 1.0f;
    const Half4*       psf     = m_flareModel.psf.empty() ? nullptr : m_flareModel.psf.data();
    const int          psfDim  = m_flareModel.psfDim;
    const FlareGhost*  ghosts  = m_flareModel.ghosts.empty() ? nullptr : m_flareModel.ghosts.data();
    const int          numG    = static_cast<int>(m_flareModel.ghosts.size());
    const FlareEmitter* emit   = m_emitters.data();
    Half4*             dst     = m_flare.data();
    const PostParams   p       = MakePostParams(s);

    ParallelFor(static_cast<size_t>(fw) * fh, [&](size_t i)
    {
        int  x  = static_cast<int>(i % fw), y = static_cast<int>(i / fw);
        Vec2 uv = (Vec2(x, y) + 0.5f) / Vec2(fw, fh);
        Vec3 v  = FlareRenderPixel(uv, aspect, psf, psfDim, psf != nullptr ? 1u : 0u, emit, numEmitters, ghosts, numG, p);
        dst[i]  = geo::ToHalf4(v, 1.0f);
    });

    if (s.ghostsEnable && s.ghostSource == PostProcessSettings::GhostSource::Image)
        StageImageGhosts(s);
}

void CpuPostProcessBackend::StageComposite(const PostProcessSettings& s)
{
    const int w = static_cast<int>(m_width);
    const int h = static_cast<int>(m_height);

    const Half4* mip0  = s.bloomEnable ? m_bloom[0].data() : nullptr;
    const int    mip0W = static_cast<int>(m_bloomW[0]);
    const int    mip0H = static_cast<int>(m_bloomH[0]);

    const Half4* flare  = s.flareEnable ? m_flare.data() : nullptr;
    const int    flareW = static_cast<int>(m_flareW);
    const int    flareH = static_cast<int>(m_flareH);

    const Half4* in = StressSource();
    Half4* out = m_output.data();
    const PostParams p = MakePostParams(s);
    if (CameraStressActive(s))
    {
        CamFrame frame = BuildCamFrame(s, w, h);
        frame.hasSmear = m_smearValid ? 1u : 0u;
        const Half4* smear = m_smearValid ? m_smear.data() : in;
        ParallelFor(static_cast<size_t>(w) * h, [&](size_t i)
        {
            int x = static_cast<int>(i % w), y = static_cast<int>(i / w);
            Vec3 c = CameraCompositePixel(in, w, h, x, y, mip0, mip0W, mip0H, flare, flareW, flareH, smear, p, frame);
            out[i] = geo::ToHalf4(c, 1.0f);
        });
        m_opticsValid = m_smearValid = false;
        return;
    }
    m_opticsValid = m_smearValid = false;
    const SensorUpset upset = SensorUpsetAt(s);   // the camera's register state this frame
    ParallelFor(static_cast<size_t>(w) * h, [&](size_t i)
    {
        int x = static_cast<int>(i % w), y = static_cast<int>(i / w);
        Vec3 c = CompositeTonemapPixel(in, w, h, x, y, mip0, mip0W, mip0H, flare, flareW, flareH, p, upset);
        out[i] = geo::ToHalf4(c, 1.0f);
    });
}

void CpuPostProcessBackend::StageGrain(const PostProcessSettings& s)
{
    if (!s.grainEnable)
        return;

    const int w = static_cast<int>(m_width);
    const int h = static_cast<int>(m_height);
    Half4* out = m_output.data();
    const PostParams p = MakePostParams(s);
    ParallelFor(static_cast<size_t>(w) * h, [&](size_t i)
    {
        int x = static_cast<int>(i % w), y = static_cast<int>(i / w);
        Vec3 ldr = Vec3(LoadHalf4(out, x, y, w));
        Vec3 g = FilmGrainPixel(ldr, x, y, p);
        out[i] = geo::ToHalf4(g, 1.0f);
    });
}

void CpuPostProcessBackend::StageOptics(const PostProcessSettings& s)
{
    m_opticsValid = m_smearValid = false;
    if (!CameraStressActive(s))
        return;
    const int w = static_cast<int>(m_width);
    const int h = static_cast<int>(m_height);
    const size_t n = static_cast<size_t>(w) * h;

    const CamOptics o = BuildCamOptics(s, w, h);
    BuildLensCrackField(BuildLensCrackNet(s, w, h), s, w, h, m_crackField);
    const bool cracked = m_crackField.Active();
    if (o.active || cracked)
    {
        m_optics.resize(n);
        const CamCrackSample noCrack{};
        const Half4* in  = m_input.data();
        Half4*       dst = m_optics.data();
        ParallelFor(n, [&](size_t i)
        {
            int x = static_cast<int>(i % w), y = static_cast<int>(i / w);
            if (cracked)
            {
                const CamCrackSample cs = SampleLensCrack(m_crackField, x, y);
                dst[i] = geo::ToHalf4(CamOpticsPixel(in, w, h, x, y, o, 1u, cs), 1.0f);
            }
            else
                dst[i] = geo::ToHalf4(CamOpticsPixel(in, w, h, x, y, o, 0u, noCrack), 1.0f);
        });
        m_opticsValid = true;
        if (cracked) StageCrackScatter(s);
    }

    // Blooming: charge above the (shrinking) full well spills up and down its column,
    // falling off exponentially. Two recursive passes per column.
    const CamFrame f = BuildCamFrame(s, w, h);
    if (!(f.sat < 1e3f) || f.reset)
        return;
    const Half4* src  = StressSource();
    const float  expo = f.expo, sat = f.sat;
    const float  a    = std::exp(-1.0f / std::max(f.bloomLen, 0.5f));
    m_smear.assign(n, Half4{});
    Half4* sm = m_smear.data();
    ParallelFor(static_cast<size_t>(w), [&](size_t xi)
    {
        const int x = static_cast<int>(xi);
        std::vector<Vec3> ex(static_cast<size_t>(h)), acc(static_cast<size_t>(h));
        for (int y = 0; y < h; ++y)
            ex[y] = glm::max(Vec3(LoadHalf4(src, x, y, w)) * expo - Vec3(sat), Vec3(0.0f));
        Vec3 run(0.0f);
        for (int y = 0; y < h; ++y) { run = run * a + ex[y]; acc[y] = run - ex[y]; }
        run = Vec3(0.0f);
        for (int y = h - 1; y >= 0; --y) { run = run * a + ex[y]; acc[y] += run - ex[y]; }
        // Half the excess each way (geometric weights sum to a / (1 - a) per side).
        const float k = 0.5f * (1.0f - a) / a;
        for (int y = 0; y < h; ++y)
            sm[static_cast<size_t>(y) * w + x] = geo::ToHalf4(glm::min(acc[y] * k, Vec3(60000.0f)), 1.0f);
    });
    m_smearValid = true;
}

// The light the crack faces took out of the direct image (LensCrackField::scatter),
// diffracted into streaks along each crack's normal and scattered into a short haze:
// per orientation bin, (quarter-res image x that bin's share) (*) the bin's kernel,
// summed in frequency space, one inverse per channel, added to the optics image.
void CpuPostProcessBackend::StageCrackScatter(const PostProcessSettings&)
{
    const LensCrackField& f = m_crackField;
    const int w = static_cast<int>(m_width), h = static_cast<int>(m_height);
    const int qw = f.qw, qh = f.qh, st = f.step;
    const int reach = qh / 2;                               // half a frame height
    const size_t nx = NextPow2(static_cast<size_t>(qw + reach) + 2);
    const size_t ny = NextPow2(static_cast<size_t>(qh + reach) + 2);
    if (nx != m_crackNx || ny != m_crackNy || qh != m_crackKernelQh || f.glowTexels != m_crackKernelGlow)
    {
        m_crackNx = nx; m_crackNy = ny; m_crackKernelQh = qh; m_crackKernelGlow = f.glowTexels;
        m_crackKernel.assign(static_cast<size_t>(kCrackBins) * 3, {});
        for (int b = 0; b < kCrackBins; ++b)
            for (int ch = 0; ch < 3; ++ch)
                BuildCrackKernel(b, ch, nx, ny, reach, static_cast<float>(qh), f.glowTexels, m_crackKernel[static_cast<size_t>(b) * 3 + ch]);
    }

    // Quarter-res source (box average), pre-exposure units like the input.
    const size_t nq = static_cast<size_t>(qw) * qh;
    std::vector<Vec3> src(nq, Vec3(0.0f)), res(nq, Vec3(0.0f));
    const Half4* in = m_input.data();
    ParallelFor(static_cast<size_t>(qh), [&](size_t qy)
    {
        for (int qx = 0; qx < qw; ++qx)
        {
            Vec3 acc(0.0f);
            for (int j = 0; j < st; ++j)
                for (int i = 0; i < st; ++i)
                {
                    const Vec3 v = Vec3(LoadHalf4Clamped(in, qx * st + i, static_cast<int>(qy) * st + j, w, h));
                    if (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)) acc += glm::max(v, Vec3(0.0f));
                }
            src[qy * qw + static_cast<size_t>(qx)] = acc / static_cast<float>(st * st);
        }
    });

    auto pf = [](size_t n, auto&& fn) { ParallelFor(n, fn); };
    const float invN = 1.0f / static_cast<float>(nx * ny);
    for (int ch = 0; ch < 3; ++ch)
    {
        m_crackAcc.assign(nx * ny, Cplx(0.0f, 0.0f));
        for (int b = 0; b < kCrackBins; ++b)
        {
            if (!(f.binTotal[b] > 0.0f)) continue;
            m_crackGrid.assign(nx * ny, Cplx(0.0f, 0.0f));
            ParallelFor(static_cast<size_t>(qh), [&](size_t qy)
            {
                for (int qx = 0; qx < qw; ++qx)
                {
                    const size_t q = qy * qw + static_cast<size_t>(qx);
                    m_crackGrid[qy * nx + static_cast<size_t>(qx)] = Cplx(src[q][ch] * f.scatter[q * kCrackBins + b], 0.0f);
                }
            });
            Fft2D(m_crackGrid, nx, ny, -1, pf);
            const std::vector<Cplx>& k = m_crackKernel[static_cast<size_t>(b) * 3 + ch];
            ParallelFor(nx * ny, [&](size_t i) { m_crackAcc[i] += m_crackGrid[i] * k[i]; });
        }
        Fft2D(m_crackAcc, nx, ny, +1, pf);
        ParallelFor(static_cast<size_t>(qh), [&](size_t qy)
        {
            for (int qx = 0; qx < qw; ++qx)
                res[qy * qw + static_cast<size_t>(qx)][ch] = std::max(m_crackAcc[qy * nx + static_cast<size_t>(qx)].real() * invN, 0.0f);
        });
    }

    // Bilinear up to full res, added to the direct image.
    Half4* dst = m_optics.data();
    ParallelFor(static_cast<size_t>(h), [&](size_t yy)
    {
        const int   y  = static_cast<int>(yy);
        const float fy = std::clamp((static_cast<float>(y) + 0.5f) / st - 0.5f, 0.0f, static_cast<float>(qh - 1));
        const int   y0 = static_cast<int>(fy), y1 = std::min(y0 + 1, qh - 1);
        const float ty = fy - static_cast<float>(y0);
        for (int x = 0; x < w; ++x)
        {
            const float fx = std::clamp((static_cast<float>(x) + 0.5f) / st - 0.5f, 0.0f, static_cast<float>(qw - 1));
            const int   x0 = static_cast<int>(fx), x1 = std::min(x0 + 1, qw - 1);
            const float tx = fx - static_cast<float>(x0);
            const Vec3 v = glm::mix(glm::mix(res[static_cast<size_t>(y0) * qw + x0], res[static_cast<size_t>(y0) * qw + x1], tx),
                                    glm::mix(res[static_cast<size_t>(y1) * qw + x0], res[static_cast<size_t>(y1) * qw + x1], tx), ty);
            const size_t i = yy * w + static_cast<size_t>(x);
            dst[i] = geo::ToHalf4(Vec3(LoadHalf4(dst, x, y, w)) + v, 1.0f);
        }
    });
}

void CpuPostProcessBackend::StageSensorHits(const PostProcessSettings& s)
{
    m_hitSourceValid = false;
    if (!(s.stressRadiation > 0.0f) || !s.bloomEnable)
        return;

    const int   w    = static_cast<int>(m_width);
    const int   h    = static_cast<int>(m_height);
    // Hits are in post-exposure units; the bloom source is pre-exposure.
    const float invE = 1.0f / std::exp2(s.exposureEV);
    m_hitSource.resize(static_cast<size_t>(w) * h);
    const Half4* in  = StressSource();
    Half4*       dst = m_hitSource.data();
    const PostParams p = MakePostParams(s);
    ParallelFor(static_cast<size_t>(w) * h, [&](size_t i)
    {
        int  x = static_cast<int>(i % w), y = static_cast<int>(i / w);
        Vec4 c = LoadHalf4(in, x, y, w);
        Vec3 v = Vec3(c) + RadiationHitsPixel(x, y, w, h, p) * invE;
        dst[i] = geo::ToHalf4(v, c.w);
    });
    m_hitSourceValid = true;
}

void CpuPostProcessBackend::StageSensorFailure(const PostProcessSettings& s)
{
    const int w = static_cast<int>(m_width);
    const int h = static_cast<int>(m_height);
    Half4* out = m_output.data();

    if (s.glitchStyle == PostProcessSettings::GlitchStyle::Classic)
    {
        if (!(s.stressThermal > 0.0f))
            return;
        const PostParams p = MakePostParams(s);
        ParallelFor(static_cast<size_t>(w) * h, [&](size_t i)
        {
            int x = static_cast<int>(i % w), y = static_cast<int>(i / w);
            Vec3 ldr = Vec3(LoadHalf4(out, x, y, w));
            out[i] = geo::ToHalf4(ClassicSensorFailurePixel(ldr, x, y, w, h, p), 1.0f);
        });
        return;
    }

    // Physical: the link moves pixels around, so it gathers from a copy.
    const LinkFrame frame = BuildLinkFrame(s, w, h);
    if (!frame.active)
        return;
    m_failSource.assign(m_output.begin(), m_output.end());
    const Half4* src = m_failSource.data();
    ParallelFor(static_cast<size_t>(w) * h, [&](size_t i)
    {
        int x = static_cast<int>(i % w), y = static_cast<int>(i / w);
        out[i] = geo::ToHalf4(LinkFailurePixel(src, x, y, w, h, frame), 1.0f);
    });
}

// The recording medium: the display image (sRGB-encoded, what a camera's video output
// carries) goes through the whole VHS record/playback chain, CPU reference of PostVhs.hlsli.
void CpuPostProcessBackend::StageVhs(const PostProcessSettings& s)
{
    if (!s.vhsEnable || s.vhsWear <= 0.0f || m_width == 0 || m_height == 0) return;
    const VhsFrame f = BuildVhsFrame(s, static_cast<int>(m_width), static_cast<int>(m_height));
    m_vhsIn = m_output;
    RunVhsCpu(f, m_vhsIn.data(), m_output.data(), m_vhsWork);
}

} // namespace bhr::post
