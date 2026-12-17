// GoldenTool - golden-image regression on EXR channels (Assets/GoldenCompare.h).
//
//   GoldenTool tolerances OUT.json RUN1.exr RUN2.exr ... [--margin 4] [--device NAME] [--allow-nonfinite]
//       Compare every pair of renders of one scene and write per-channel tolerances: the worst
//       observed noise times the margin, never below the noise floor. Refuses a first run (the
//       baseline) with NaN or infinite colour unless --allow-nonfinite.
//   GoldenTool compare BASELINE.exr CANDIDATE.exr --tol TOL.json
//       Exit 0 when every channel is inside its tolerances, 1 when not, 2 on an error, 3 when
//       the candidate ran on another GPU than the tolerances (skipped: re-bless there).
//
// tools/golden.py drives the renders and calls this; docs/Testing.md describes the method.

#include "Assets/ExrReader.h"
#include "Assets/ExrWriter.h"
#include "Assets/GoldenCompare.h"

#include <CLI/CLI.hpp>
#include <fmt/format.h>
#include <nlohmann/json.hpp>

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace bhr;

namespace {

bool ReadFile(const std::string& path, std::string& out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

// "job.gpu" of the renderer's EXR comments, or empty.
std::string DeviceOf(const std::string& exr)
{
    std::string comments;
    if (!ReadExrComments(exr, comments)) return {};
    const auto j = nlohmann::json::parse(comments, nullptr, false);
    if (j.is_discarded() || !j.contains("job") || !j["job"].contains("gpu")) return {};
    return j["job"]["gpu"].get<std::string>();
}

int Tolerances(const std::string& out, const std::vector<std::string>& files, double margin, std::string device,
               bool allowNonFinite)
{
    if (files.size() < 2)
    {
        fmt::print(stderr, "need at least two renders\n");
        return 2;
    }
    std::vector<golden::Image> runs(files.size());
    for (std::size_t i = 0; i < files.size(); ++i)
    {
        std::string err;
        if (!ReadExrChannels(files[i], runs[i], &err))
        {
            fmt::print(stderr, "{}\n", err);
            return 2;
        }
    }
    if (const std::string bad = golden::NonFiniteColour(runs[0]); !bad.empty() && !allowNonFinite)
    {
        fmt::print(stderr, "{}: {}; refusing it as a baseline (--allow-nonfinite to keep it)\n", files[0], bad);
        return 2;
    }
    golden::ToleranceSet t = golden::DeriveTolerances(runs, margin);
    if (t.channels.empty())
    {
        fmt::print(stderr, "the renders differ in size or channels\n");
        return 2;
    }
    t.device = device.empty() ? DeviceOf(files[0]) : device;
    std::ofstream f(out, std::ios::binary);
    f << golden::ToleranceToJson(t);
    if (!f)
    {
        fmt::print(stderr, "cannot write {}\n", out);
        return 2;
    }
    if (t.runs < golden::kMinNoiseRuns)
        fmt::print(stderr, "warning: {} runs is below the stated minimum of {}\n", t.runs, golden::kMinNoiseRuns);
    for (const auto& c : t.channels)
        fmt::print("{:<14} observed l1 {:.3g} p999 {:.3g} max {:.3g} tile {:.3g}  ->  limit l1 {:.3g} tile {:.3g}\n",
                   c.name, c.observedWorst.l1, c.observedWorst.p999, c.observedWorst.maxErr, c.observedWorst.tileMean,
                   c.limit.l1, c.limit.tileMean);
    return 0;
}

int Compare(const std::string& base, const std::string& cand, const std::string& tolPath)
{
    golden::Image a, b;
    golden::ToleranceSet tol;
    std::string err, text;
    if (!ReadExrChannels(base, a, &err) || !ReadExrChannels(cand, b, &err))
    {
        fmt::print(stderr, "{}\n", err);
        return 2;
    }
    if (!ReadFile(tolPath, text) || !golden::ToleranceFromJson(text, tol, &err))
    {
        fmt::print(stderr, "tolerances {}: {}\n", tolPath, err.empty() ? "cannot read" : err);
        return 2;
    }
    if (const std::string skip = golden::DeviceMismatch(tol, DeviceOf(cand)); !skip.empty())
    {
        fmt::print("SKIP {}\n", skip);
        return 3;
    }
    const golden::Report r = golden::CompareImages(a, b, tol);
    fmt::print("{}", r.Summary());
    return r.pass ? 0 : 1;
}

} // namespace

int main(int argc, char** argv)
{
    CLI::App cli{"GoldenTool - golden-image regression on EXR channels"};
    cli.require_subcommand(1);
    auto* tolCmd = cli.add_subcommand("tolerances", "derive tolerances from N renders of one scene");
    std::string out, device;
    std::vector<std::string> runs;
    double margin = golden::kDefaultMargin;
    tolCmd->add_option("out", out, "tolerance JSON to write")->required();
    tolCmd->add_option("runs", runs, "the renders (at least 2, 5 or more for a committed baseline)")->required();
    tolCmd->add_option("--margin", margin, "tolerance = margin x worst observed noise")->capture_default_str();
    tolCmd->add_option("--device", device, "device name to record (default: from the EXR)");
    bool allowNonFinite = false;
    tolCmd->add_flag("--allow-nonfinite", allowNonFinite, "keep a baseline with NaN or infinite colour");
    auto* cmpCmd = cli.add_subcommand("compare", "compare a candidate with a baseline");
    std::string base, cand, tolPath;
    cmpCmd->add_option("baseline", base)->required();
    cmpCmd->add_option("candidate", cand)->required();
    cmpCmd->add_option("--tol", tolPath, "tolerance JSON")->required();
    CLI11_PARSE(cli, argc, argv);
    try
    {
        return tolCmd->parsed() ? Tolerances(out, runs, margin, device, allowNonFinite) : Compare(base, cand, tolPath);
    }
    catch (const std::exception& e)
    {
        fmt::print(stderr, "error: {}\n", e.what());
        return 2;
    }
}
