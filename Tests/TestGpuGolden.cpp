// Golden-image regression of the full render (GPU, not run in CI): each scene of
// Tests/Golden is rendered with the shipped BlackHoleRenderer (--render-still) and compared
// channel by channel with its committed baseline under the tolerances measured from run to
// run noise (Assets/GoldenCompare.h, docs/Testing.md). Skipped without an fp64 device, without
// the renderer executable, or on a GPU other than the one the baselines were blessed on
// (re-bless there); a missing baseline fails (create them with tools/golden.py bless).

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "Assets/ExrWriter.h"

#include "Assets/ExrReader.h"
#include "Assets/GoldenCompare.h"
#include "GpuHarness.h"

namespace fs = std::filesystem;

namespace {

std::string ReadText(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

fs::path RendererPath()
{
    if (const char* e = std::getenv("BHR_GOLDEN_RENDERER"); e && *e) return e;
#ifdef BHR_GOLDEN_RENDERER
    return BHR_GOLDEN_RENDERER;
#else
    return {};
#endif
}

// "job.gpu" of the renderer's EXR comments, or empty.
std::string DeviceOf(const fs::path& exr)
{
    std::string comments;
    if (!bhr::ReadExrComments(exr.string(), comments)) return {};
    const auto j = nlohmann::json::parse(comments, nullptr, false);
    if (j.is_discarded() || !j.contains("job") || !j["job"].contains("gpu")) return {};
    return j["job"]["gpu"].get<std::string>();
}

} // namespace

TEST(GpuGolden, ScenesMatchTheirBaselines)
{
    REQUIRE_GPU();
    const fs::path dir = BHR_GOLDEN_DIR;
    const fs::path exe = RendererPath();
    if (exe.empty() || !fs::exists(exe)) GTEST_SKIP() << "BlackHoleRenderer not built (set BHR_GOLDEN_RENDERER)";
    const auto cfg = nlohmann::json::parse(ReadText(dir / "scenes.json"));
    const std::string size = cfg.at("size").get<std::string>();

    // One folder per process, so two test runs never share their renders.
    const fs::path tmp = fs::temp_directory_path() /
                         ("bhr_golden_" + std::to_string(std::random_device{}()));
    fs::create_directories(tmp);
    const fs::path oldCwd = fs::current_path();
    int ran = 0;
    for (const auto& sceneJson : cfg.at("scenes"))
    {
        const std::string name = sceneJson.get<std::string>();
        SCOPED_TRACE(name);
        const fs::path base = dir / (name + ".exr"), tolPath = dir / (name + ".tol.json");
        if (!fs::exists(base) || !fs::exists(tolPath))
        {
            ADD_FAILURE() << "no baseline for " << name << ": run tools/golden.py bless";
            continue;
        }
        const fs::path out = tmp / (name + ".exr");
        fs::remove(out);
        // Shaders load relative to the working directory: run from the renderer's folder.
        fs::current_path(exe.parent_path());
        const std::string cmd = "\"" + exe.string() + "\" --render-still \"" + out.string() + "\" --timeline \"" +
                                (dir / (name + ".timeline.json")).string() + "\" --time 0 --size " + size;
#ifdef _WIN32
        const int rc = std::system(("\"" + cmd + "\"").c_str());  // cmd /c strips the outer pair of quotes
#else
        const int rc = std::system(cmd.c_str());
#endif
        fs::current_path(oldCwd);
        ASSERT_EQ(rc, 0) << cmd;
        ASSERT_TRUE(fs::exists(out));

        bhr::golden::Image a, b;
        bhr::golden::ToleranceSet tol;
        std::string err;
        ASSERT_TRUE(bhr::ReadExrChannels(base.string(), a, &err)) << err;
        ASSERT_TRUE(bhr::ReadExrChannels(out.string(), b, &err)) << err;
        ASSERT_TRUE(bhr::golden::ToleranceFromJson(ReadText(tolPath), tol, &err)) << err;
        if (const std::string skip = bhr::golden::DeviceMismatch(tol, DeviceOf(out)); !skip.empty())
        {
            fs::remove_all(tmp);
            GTEST_SKIP() << name << ": " << skip;
        }
        const auto report = bhr::golden::CompareImages(a, b, tol);
        EXPECT_TRUE(report.pass) << name << " (tolerances measured on '" << tol.device << "')\n" << report.Summary();
        ++ran;
    }
    fs::current_path(oldCwd);
    std::error_code ec;
    fs::remove_all(tmp, ec);
    EXPECT_GT(ran, 0);
}
