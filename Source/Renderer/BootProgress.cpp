#include "Renderer/BootProgress.h"

#include <algorithm>
#include <system_error>

#include "Utils/Log.h"

namespace bhr::boot {

namespace {

// The start-up pipelines in build order (the sky in SkyRenderer and Renderer; SparseRenderer;
// TileRenderer) with a difficulty weight each. A pipeline costs a fixed amount to build plus
// something that grows with the shader, so the weights are compressed (a plain size ratio gave
// the 1 MB TileTransport half of the bar and the last steps nothing: the bar looked full three
// steps early). The big tracers still own the most; every step keeps a visible share.
// A shader that is not listed counts as kDefaultWeight.
struct Weighted { const char* stem; double weight; };
constexpr Weighted kSteps[] = {
    {"SkyBackground", 16},    {"StarGen", 8},          {"SkyPostProcess", 7},     {"SkyTrace", 13},
    {"GenerateSamples", 20},  {"FixupIndirect", 7},    {"SparseTransportF32", 30}, {"Reconstruct", 7},
    {"TileTransport", 50},    {"AnalyticShadow", 22},  {"Tonemap", 8},
    {"BloomDownsample", 9},   {"BloomDown", 8},        {"BloomUpsample", 9},
};
constexpr int    kStepCount     = static_cast<int>(sizeof(kSteps) / sizeof(kSteps[0]));
constexpr double kDefaultWeight = 12.0;

Callback g_callback;
bool     g_cold     = false;
bool     g_active   = false;
int      g_done     = 0;
double   g_before   = 0.0;      // weight built so far

} // namespace

double StepWeight(const std::string& what)
{
    const std::string stem = std::filesystem::path(what).stem().string();
    if (stem == "SparseTransport")
        return 32.0;                          // the float64 preview tracer (BHR_PREVIEW_FP64)
    for (const Weighted& w : kSteps)
        if (stem == w.stem)
            return w.weight;
    return kDefaultWeight;
}

double TotalWeight()
{
    double t = 0.0;
    for (const Weighted& w : kSteps)
        t += w.weight;
    return t;
}

void Begin(const std::filesystem::path& cacheFile, const std::filesystem::path& shadersDir)
{
    namespace fs = std::filesystem;
    g_done   = 0;
    g_before = 0.0;
    g_active = true;
    std::error_code ec;
    g_cold = !fs::exists(cacheFile, ec);
    if (!g_cold)
    {
        const auto cacheTime = fs::last_write_time(cacheFile, ec);
        if (!ec && fs::exists(shadersDir, ec))
        {
            for (fs::recursive_directory_iterator it(shadersDir, fs::directory_options::skip_permission_denied, ec), end;
                 !ec && it != end; it.increment(ec))
            {
                if (it->path().extension() == ".spv" && it->last_write_time(ec) > cacheTime)
                {
                    g_cold = true;
                    break;
                }
            }
        }
    }
    LOG_INFO("Start-up pipelines: {} start", g_cold ? "cold" : "warm");
}

void SetCallback(Callback cb) { g_callback = std::move(cb); }

void Notify(const std::string& what)
{
    if (!g_active)
        return;
    const double weight = StepWeight(what);
    const double total  = std::max(TotalWeight(), g_before + weight);
    if (g_cold && g_callback)
    {
        Step st;
        st.what     = what;
        st.done     = g_done;
        st.expected = std::max(kStepCount, g_done + 1);
        st.before   = static_cast<float>(g_before / total);
        st.share    = static_cast<float>(weight / total);
        g_callback(st);      // the screen lists every step as it starts
    }
    g_before += weight;
    ++g_done;
}

void End()
{
    g_active   = false;
    g_callback = nullptr;
}

bool IsCold() { return g_cold; }
int  Done() { return g_done; }

} // namespace bhr::boot
