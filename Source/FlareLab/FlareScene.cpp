#include "FlareLab/FlareScene.h"

#include <cmath>
#include <vector>

namespace bhr::flarelab {

const char* SceneName(SceneType type)
{
    switch (type)
    {
        case SceneType::PointGrid:    return "Point grid";
        case SceneType::OffscreenSun: return "Offscreen sun";
        case SceneType::ExtendedDisk: return "Extended disk";
        case SceneType::Plume:        return "Rocket plume";
        case SceneType::MultiLight:   return "Multi light";
        case SceneType::Ramp:         return "Exposure ramp";
        default:                      return "?";
    }
}

namespace {

// Accumulate into a float RGB scratch buffer, then pack to Half4 at the end. The
// scenes are small and built only when a parameter changes, so clarity over speed.
struct Canvas
{
    int w, h;
    std::vector<Vec3> px;
    Canvas(int W, int H, const Vec3& bg) : w(W), h(H), px(static_cast<size_t>(W) * H, bg) {}

    // uv (0..1, y down) of a pixel center.
    Vec2 UV(int x, int y) const { return Vec2((x + 0.5f) / w, (y + 0.5f) / h); }

    void Add(int x, int y, const Vec3& c)
    {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        px[static_cast<size_t>(y) * w + x] += c;
    }

    // Round (aspect-corrected) Gaussian splat of peak radiance `peak` and 1-sigma
    // `sigma` (in frame-height units) centered at uv `c`. Drawn over the whole
    // frame but cheap: only meaningful within ~3 sigma.
    void Splat(Vec2 c, float sigma, const Vec3& peak)
    {
        const float aspect = static_cast<float>(w) / static_cast<float>(h);
        const float rUV    = 3.5f * sigma;                  // cutoff radius (uv-y units)
        const int   x0 = static_cast<int>((c.x - rUV / aspect) * w);
        const int   x1 = static_cast<int>((c.x + rUV / aspect) * w);
        const int   y0 = static_cast<int>((c.y - rUV) * h);
        const int   y1 = static_cast<int>((c.y + rUV) * h);
        const float inv2s2 = 1.0f / (2.0f * sigma * sigma);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
            {
                Vec2 d = UV(x, y) - c;
                d.x *= aspect;                               // make the falloff round on screen
                float g = std::exp(-(d.x * d.x + d.y * d.y) * inv2s2);
                if (g > 1e-3f) Add(x, y, peak * g);
            }
    }
};

void Pack(const Canvas& cv, geo::Half4* out)
{
    for (size_t i = 0; i < cv.px.size(); ++i)
        out[i] = geo::ToHalf4(cv.px[i], 1.0f);
}

} // namespace

void GenerateScene(SceneType type, const SceneParams& p, int w, int h,
                   geo::Half4* out, std::vector<SceneLight>& lights)
{
    lights.clear();
    Canvas cv(w, h, Vec3(p.bgLevel));
    const float I = p.intensity;

    switch (type)
    {
        case SceneType::PointGrid:
        {
            // 5x3 compact dots; brightness ramps left->right so ghost intensity
            // across the train is easy to read. Each is also an explicit emitter.
            const int cols = 5, rows = 3;
            for (int r = 0; r < rows; ++r)
                for (int c = 0; c < cols; ++c)
                {
                    Vec2 uv((c + 0.5f) / cols, (r + 0.5f) / rows);
                    float scale = 0.3f + 0.7f * (c / float(cols - 1));
                    Vec3 col = Vec3(I * scale);
                    cv.Splat(uv, 0.004f, col);
                    lights.push_back({uv, col});
                }
            break;
        }
        case SceneType::OffscreenSun:
        {
            // Center is off the right edge (uv.x > 1): nothing of the disk is in
            // frame except a bright wash at the edge, yet it must still drive
            // ghosts + glare. The visible edge gradient
            // comes from the splat tail; the explicit emitter carries the rest.
            Vec2 sun(1.12f, 0.32f);
            cv.Splat(sun, 0.14f, Vec3(I * 4.0f));
            lights.push_back({sun, Vec3(I * 4.0f)});
            break;
        }
        case SceneType::ExtendedDisk:
        {
            // A lensed-disk-like crescent: a ring brightened strongly on one side
            // (Doppler beaming). Extended + structured -> soft shape ghosts + glare,
            // weak starburst. No explicit emitter; auto-extraction handles it.
            const float aspect = static_cast<float>(w) / static_cast<float>(h);
            Vec2  ctr   = p.sourceUV;
            float rad   = 0.16f;     // ring radius (uv-y units)
            float thick = 0.018f;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                {
                    Vec2 d = cv.UV(x, y) - ctr;
                    d.x *= aspect;
                    float r   = std::sqrt(d.x * d.x + d.y * d.y);
                    float ang = std::atan2(d.y, d.x);
                    float band = std::exp(-((r - rad) * (r - rad)) / (2.0f * thick * thick));
                    // Approaching side (left, ang~pi) bright; receding side dim.
                    float doppler = 0.15f + 0.85f * (0.5f * (1.0f - std::cos(ang)));
                    Vec3 col = Vec3(1.0f, 0.85f, 0.7f) * (I * band * doppler);
                    if (col.x > 1e-3f) cv.Add(x, y, col);
                }
            break;
        }
        case SceneType::Plume:
        {
            // Vertical elongated emitter (anisotropic Gaussian): bright core,
            // long along y, short along x. Extended along one axis -> exercises
            // angular-extent blur and (with an anamorphic profile) streaks.
            const float aspect = static_cast<float>(w) / static_cast<float>(h);
            Vec2  ctr = p.sourceUV;
            float sx = 0.012f, sy = 0.10f;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                {
                    Vec2 d = cv.UV(x, y) - ctr;
                    d.x *= aspect;
                    float g = std::exp(-(d.x * d.x) / (2 * sx * sx) - (d.y * d.y) / (2 * sy * sy));
                    Vec3 col = Vec3(0.7f, 0.8f, 1.0f) * (I * g);
                    if (col.x > 1e-3f) cv.Add(x, y, col);
                }
            break;
        }
        case SceneType::MultiLight:
        {
            // A few saturated colored sources at fixed spots — check per-source
            // color preservation and multi-emitter compositing.
            struct L { Vec2 uv; Vec3 c; };
            const L set[] = {
                {Vec2(0.25f, 0.30f), Vec3(1.0f, 0.3f, 0.2f)},
                {Vec2(0.70f, 0.25f), Vec3(0.3f, 1.0f, 0.4f)},
                {Vec2(0.50f, 0.65f), Vec3(0.4f, 0.5f, 1.0f)},
                {Vec2(0.82f, 0.70f), Vec3(1.0f, 1.0f, 0.6f)},
            };
            for (const L& s : set)
            {
                Vec3 col = s.c * I;
                cv.Splat(s.uv, 0.0045f, col);
                lights.push_back({s.uv, col});
            }
            break;
        }
        case SceneType::Ramp:
        {
            // Horizontal radiance ramp from near-black to several stops over white.
            // No discrete source — tests bright-pass threshold + veiling response.
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                {
                    float t = x / float(w - 1);
                    float v = p.bgLevel + I * t * t;     // quadratic so highlights cluster right
                    cv.px[static_cast<size_t>(y) * w + x] = Vec3(v);
                }
            break;
        }
        default: break;
    }

    Pack(cv, out);
}

} // namespace bhr::flarelab
