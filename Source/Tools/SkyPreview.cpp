// SkyPreview - look-development tool for the procedural sky. Renders the shared sky
// model (Shaders/FlatSpace/SkyModel.hlsli, via Sky/SkyModel.h), procedural star
// field included, straight to PNG on the CPU: one perspective frame as the renderer's
// default camera would see it, and one all-sky equirect overview.
//
// Exists because the real sky needs a full app boot (which also bakes an 8192-per-face
// GPU cubemap, ~2.1 GB of VRAM with mips) to look at. This gives a few-second edit/look loop on the
// same code the GPU runs.
//
// Arguments: `SkyPreview --help` (all positional, all optional).

#include "Assets/ImageWriter.h"
#include "BlackHole/BlackHoleParams.h"
#include "Sky/SkyGenCore.h"
#include "Sky/SkyModel.h"
#include "Utils/Math.h"

#include <CLI/CLI.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>
#include "Utils/ThreadPool.h"

using namespace bhr;

namespace {

constexpr float kPi = 3.14159265358979f;

Vec3 Aces(const Vec3& x)
{
    const float a = 2.51f, b = 0.03f, c = 2.43f, d = 0.59f, e = 0.14f;
    return glm::clamp((x * (a * x + Vec3(b))) / (x * (c * x + Vec3(d)) + Vec3(e)), 0.0f, 1.0f);
}

template <typename Fn>
void ParallelRows(int rows, Fn&& fn)
{
    bhr::ParallelFor(static_cast<size_t>(std::max(rows, 0)),
                     [&](size_t y) { fn(static_cast<int>(y)); }, 1);
}

void WritePng(const std::string& path, const std::vector<Vec3>& img, int w, int h, float exposure)
{
    std::vector<unsigned char> rgb(static_cast<size_t>(w) * h * 3);
    for (size_t i = 0; i < img.size(); ++i)
    {
        Vec3 c = glm::pow(Aces(img[i] * exposure), Vec3(1.0f / 2.2f));
        for (int k = 0; k < 3; ++k)
            rgb[i * 3 + k] = static_cast<unsigned char>(c[k] * 255.0f + 0.5f);
    }
    if (WritePngRgb8(path, w, h, rgb.data()))
        std::printf("wrote %s\n", path.c_str());
    else
        std::fprintf(stderr, "failed to write %s\n", path.c_str());
}

} // namespace

int main(int argc, char** argv)
{
    std::string prefix = "sky_preview";
    float yawDeg = 0.0f, pitchDeg = 0.0f, vfovDeg = 60.0f, exposureEV = 0.0f, footprintPx = 0.5f;
    int allskyWidth = 16384;
    CLI::App cli{"SkyPreview - CPU look-dev renders of the procedural sky: <prefix>_view.png (+ raw float RGB "
                 "<prefix>_view.f32) as the default camera sees it, and the all-sky <prefix>_allsky.png. "
                 "SKYPREVIEW_SUN=\"azDeg,elDeg,diameterDeg[,tempK]\" adds the nearby sun.",
                 "SkyPreview"};
    cli.add_option("outPrefix", prefix, "Output file prefix")->capture_default_str();
    cli.add_option("yawDeg", yawDeg, "View yaw; 0/0 looks along -X (the default orbit view)")->capture_default_str();
    cli.add_option("pitchDeg", pitchDeg, "View pitch")->capture_default_str();
    cli.add_option("vfovDeg", vfovDeg, "Vertical field of view")->capture_default_str();
    cli.add_option("exposureEV", exposureEV, "Exposure, stops")->capture_default_str();
    cli.add_option("footprintPx", footprintPx,
        "Star footprint radius in pixels: 0.5 = one sample per pixel, 0.25 = one of the renderer's "
        "four baseline sub-samples")->capture_default_str();
    cli.add_option("allskyWidth", allskyWidth, "All-sky panorama width (height = width / 2; at least 64)")
        ->transform(CLI::Bound(64, std::numeric_limits<int>::max()))->capture_default_str();
    CLI11_PARSE(cli, argc, argv);

    const float yaw   = yawDeg * kPi / 180.0f;
    const float pitch = pitchDeg * kPi / 180.0f;
    const float vfov  = vfovDeg * kPi / 180.0f;
    const float expo  = std::exp2(exposureEV);

    // Optional nearby sun: SKYPREVIEW_SUN="azDeg,elDeg,diameterDeg[,tempK]". Packed by
    // the renderer's own ToGpu(), so this previews exactly what the shaders receive.
    BlackHoleParams sunParams;
    if (const char* su = std::getenv("SKYPREVIEW_SUN"))
    {
        sunParams.sunEnabled = true;
        std::sscanf(su, "%f,%f,%f,%f", &sunParams.sunAzimuthDeg, &sunParams.sunElevationDeg,
                    &sunParams.sunDiameterDeg, &sunParams.sunTempK);
    }
    const GpuBlackHole sunGpu = ToGpu(sunParams);
    const glm::vec4 kLook(1.0f, 1.0f, 1.0f, 1.0f);

    // ---- Perspective view (Z up; yaw 0 looks along -X like the default orbit cam) ----
    {
        const int w = 1920, h = 1080;
        const Vec3 fwd(-std::cos(pitch) * std::cos(yaw), -std::cos(pitch) * std::sin(yaw), std::sin(pitch));
        const Vec3 right = glm::normalize(glm::cross(fwd, Vec3(0, 0, 1)));
        const Vec3 up    = glm::cross(right, fwd);
        const float tanH = std::tan(vfov * 0.5f);
        const float focal = (h * 0.5f) / tanH;                       // pixels

        std::vector<Vec3> img(static_cast<size_t>(w) * h);
        // Footprint radius in pixels. 0.5 = one sample per pixel; 0.25 matches one of the
        // renderer's four baseline sub-samples, for reproducing its sampling exactly.
        const float footprint = footprintPx * (vfov / h);
        ParallelRows(h, [&](int y) {
            for (int x = 0; x < w; ++x)
            {
                const float sx = (x + 0.5f - w * 0.5f) / focal, sy = (h * 0.5f - y - 0.5f) / focal;
                // Fully procedural, exactly what the transport shaders evaluate per ray:
                // background + hashed star field, band-limited to this pixel's footprint.
                img[static_cast<size_t>(y) * w + x] =
                    sky::model::SkyColorFull(glm::normalize(fwd + right * sx + up * sy), footprint,
                                             kLook, sunGpu.sunDirSize, sunGpu.sunColor);
            }
        });
        WritePng(prefix + "_view.png", img, w, h, expo);
        // Raw linear float RGB too: an 8-bit PNG quantizes the dark sky to a handful of
        // code values, which hides exactly the percent-level artifacts worth measuring.
        if (FILE* f = std::fopen((prefix + "_view.f32").c_str(), "wb"))
        {
            std::fwrite(img.data(), sizeof(Vec3), img.size(), f);
            std::fclose(f);
        }
    }

    // ---- All-sky equirect (galactic frame: band horizontal, centre in the middle) ----
    // Fully procedural like the view above, at 16384x8192 by default (allskyWidth).
    // Rows are tone-mapped straight into the 8-bit buffer: a float copy of a 16k
    // panorama would be 1.6 GB for nothing.
    {
        const int w = allskyWidth;
        const int h = w / 2;
        std::vector<unsigned char> rgb(static_cast<size_t>(w) * h * 3);
        // Star footprint = the pixel's radius, but never below a fixed ANGULAR blur (the
        // radius of a 4096-wide panorama's pixel). A point star deposits a fixed flux
        // into its footprint, so at 16k (64x less sky per pixel than 2k) every star
        // peaks 64x brighter, and since this tool tone-maps and clips to 8 bit right
        // here, faint and bright stars alike clip to the same white dot: a uniform
        // carpet. Real optics have a finite PSF; past it, resolution buys sharper
        // discs with magnitude-true brightness, not hotter single pixels.
        const float kPsfFloor = 0.5f * (kPi / 2048.0f);
        const float footprint = std::max(0.5f * (kPi / h), kPsfFloor);
        ParallelRows(h, [&](int y) {
            const float lat = (0.5f - (y + 0.5f) / h) * kPi;
            const float cl = std::cos(lat), sl = std::sin(lat);
            unsigned char* row = &rgb[static_cast<size_t>(y) * w * 3];
            for (int x = 0; x < w; ++x)
            {
                const float lon = (0.5f - (x + 0.5f) / w) * 2.0f * kPi;
                const Vec3 dir = sky::model::SkyCentre() * (cl * std::cos(lon))
                               + sky::model::SkyEast()   * (cl * std::sin(lon))
                               + sky::model::SkyPole()   * sl;
                const Vec3 c = glm::pow(Aces(sky::model::SkyColorFull(dir, footprint, kLook, sunGpu.sunDirSize,
                                                                     sunGpu.sunColor) * expo), Vec3(1.0f / 2.2f));
                for (int k = 0; k < 3; ++k)
                    row[x * 3 + k] = static_cast<unsigned char>(c[k] * 255.0f + 0.5f);
            }
        });
        const std::string path = prefix + "_allsky.png";
        if (WritePngRgb8(path, w, h, rgb.data()))
            std::printf("wrote %s (%dx%d)\n", path.c_str(), w, h);
        else
            std::fprintf(stderr, "failed to write %s\n", path.c_str());
    }
    return 0;
}
