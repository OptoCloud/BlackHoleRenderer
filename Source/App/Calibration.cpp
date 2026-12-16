// The calibration cache (calibration.json): learned ms per trace unit per cost class, per
// GPU / resolution / quality, so a job's first frames are already full size.

#include "App/Calibration.h"
#include "BlackHole/BlackHoleParams.h"
#include "Trace/TileRenderer.h"
#include "BlackHole/UnitCosts.h"
#include "Utils/Format.h"
#include "Utils/Log.h"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <fstream>
#include <string>

namespace bhr {

namespace {
constexpr const char* kCalibrationFile = "calibration.json";

std::string CalibrationKey(const std::string& gpu, VkExtent2D ext, int ssaa, const BlackHoleParams& p)
{
    char buf[256];
    FormatTo(buf, "{}|{}x{}|ssaa{}|steps{}|h{:.4g}",
                  gpu, ext.width, ext.height, ssaa, p.maxSteps, static_cast<double>(p.stepSize));
    return buf;
}

nlohmann::json ReadCalibration()
{
    std::ifstream f(kCalibrationFile);
    if (!f) return nlohmann::json::object();
    try
    {
        nlohmann::json j = nlohmann::json::parse(f);
        return j.is_object() ? j : nlohmann::json::object();
    }
    catch (...) { return nlohmann::json::object(); }
}
} // namespace

void SeedCalibration(TileRenderer& tile, const BlackHoleParams& body, int ssaa)
{
    const std::string key = CalibrationKey(tile.GetGpuName(), tile.GetExtent(), ssaa, body);
    const nlohmann::json j = ReadCalibration();
    auto it = j.find(key);
    if (it == j.end() || !it->is_object())
    {
        LOG_INFO("Calibration: no entry for '{}', the first frames measure the GPU", key);
        return;
    }
    double ms[TileRenderer::kCostClasses] = {};
    const char* names[TileRenderer::kCostClasses] = {"far", "near", "ring"};
    for (int c = 0; c < TileRenderer::kCostClasses; ++c)
        ms[c] = it->value(names[c], 0.0);
    MonotoneUnitCosts(ms, TileRenderer::kCostClasses);
    tile.SeedUnitCosts(ms, ssaa);
    LOG_INFO("Calibration: seeded '{}' (far {:.3f} near {:.3f} ring {:.3f} ms/unit)", key, ms[0], ms[1], ms[2]);
}

void SaveCalibration(const TileRenderer& tile, const BlackHoleParams& body)
{
    if (tile.GetCostSsaa() <= 0)
        return;
    nlohmann::json j = ReadCalibration();
    const std::string key = CalibrationKey(tile.GetGpuName(), tile.GetExtent(), tile.GetCostSsaa(),
                                           body);
    nlohmann::json e = j.contains(key) && j[key].is_object() ? j[key] : nlohmann::json::object();
    const char* names[TileRenderer::kCostClasses] = {"far", "near", "ring"};
    bool any = false;
    double costs[TileRenderer::kCostClasses];
    for (int c = 0; c < TileRenderer::kCostClasses; ++c)
        costs[c] = tile.GetUnitCostMs(c);
    MonotoneUnitCosts(costs, TileRenderer::kCostClasses);     // never store a class cheaper than a nearer-to-sky one
    for (int c = 0; c < TileRenderer::kCostClasses; ++c)
    {
        if (costs[c] > 0.0) { e[names[c]] = costs[c]; any = true; }
    }
    if (!any)
        return;
    e["unitPixels"] = tile.GetUnitPixels();
    if (tile.GetPixelsPerSecond() > 0.0)
        e["pxPerSecGpu"] = tile.GetPixelsPerSecond();
    j[key] = e;
    std::ofstream f(kCalibrationFile);
    if (f)
        f << j.dump(2);
}

} // namespace bhr
