// Start-up pipeline progress (Renderer/BootProgress.h): when a start counts as cold, and the count.

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "Renderer/BootProgress.h"

namespace fs = std::filesystem;
using namespace bhr;

namespace {

struct Dir
{
    fs::path root;
    Dir()
    {
        root = fs::temp_directory_path() / ("bhr_boot_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(root / "Shaders" / "Sub");
    }
    ~Dir() { std::error_code ec; fs::remove_all(root, ec); }
    void Touch(const fs::path& p, fs::file_time_type t)
    {
        std::ofstream(p) << "x";
        fs::last_write_time(p, t);
    }
};

} // namespace

TEST(BootProgress, NoCacheFileIsAColdStart)
{
    Dir d;
    boot::Begin(d.root / "pipeline_cache.bin", d.root / "Shaders");
    EXPECT_TRUE(boot::IsCold());
    boot::End();
}

TEST(BootProgress, ACacheNewerThanEveryShaderIsAWarmStart)
{
    Dir d;
    const auto now = fs::file_time_type::clock::now();
    d.Touch(d.root / "Shaders" / "a.spv", now - std::chrono::hours(2));
    d.Touch(d.root / "Shaders" / "Sub" / "b.spv", now - std::chrono::hours(3));
    d.Touch(d.root / "pipeline_cache.bin", now - std::chrono::hours(1));
    boot::Begin(d.root / "pipeline_cache.bin", d.root / "Shaders");
    EXPECT_FALSE(boot::IsCold());
    boot::End();
}

TEST(BootProgress, AShaderNewerThanTheCacheIsAColdStart)
{
    Dir d;
    const auto now = fs::file_time_type::clock::now();
    d.Touch(d.root / "pipeline_cache.bin", now - std::chrono::hours(2));
    d.Touch(d.root / "Shaders" / "Sub" / "new.spv", now - std::chrono::hours(1));      // in a sub folder
    boot::Begin(d.root / "pipeline_cache.bin", d.root / "Shaders");
    EXPECT_TRUE(boot::IsCold());
    boot::End();
}

TEST(BootProgress, TheCallbackRunsOnlyOnAColdStart)
{
    Dir d;
    const auto now = fs::file_time_type::clock::now();
    d.Touch(d.root / "Shaders" / "a.spv", now - std::chrono::hours(2));
    d.Touch(d.root / "pipeline_cache.bin", now - std::chrono::hours(1));      // warm
    int calls = 0;
    boot::Begin(d.root / "pipeline_cache.bin", d.root / "Shaders");
    boot::SetCallback([&](const boot::Step&) { ++calls; });
    for (int i = 0; i < 5; ++i) boot::Notify("x.spv");
    EXPECT_EQ(calls, 0);                                                        // warm: nothing drawn
    EXPECT_EQ(boot::Done(), 5);
    boot::End();

    fs::remove(d.root / "pipeline_cache.bin");                                  // cold
    boot::Begin(d.root / "pipeline_cache.bin", d.root / "Shaders");
    boot::SetCallback([&](const boot::Step&) { ++calls; });
    boot::Notify("first.spv");
    EXPECT_EQ(calls, 1);
    boot::End();
}

TEST(BootProgress, TheStepsShareTheBarByDifficultyAndFillItExactly)
{
    Dir d;
    // The normal start-up, in build order (Renderer sky, SparseRenderer, TileRenderer).
    const char* order[] = {"Shaders/FlatSpace/SkyBackground.spv", "Shaders/FlatSpace/StarGen.spv", "Shaders/FlatSpace/SkyPostProcess.spv",
                           "Shaders/FlatSpace/SkyTrace.spv", "Shaders/Progressive/GenerateSamples.spv",
                           "Shaders/Progressive/FixupIndirect.spv", "Shaders/Progressive/SparseTransportF32.spv",
                           "Shaders/Progressive/Reconstruct.spv", "Shaders/BlackHole/TileTransport.spv",
                           "Shaders/BlackHole/AnalyticShadow.spv", "Shaders/Composite/Tonemap.spv",
                           "Shaders/Composite/BloomDownsample.spv", "Shaders/Composite/BloomDown.spv",
                           "Shaders/Composite/BloomUpsample.spv"};
    std::vector<boot::Step> steps;
    boot::Begin(d.root / "none.bin", d.root / "Shaders");                       // no cache: cold
    boot::SetCallback([&](const boot::Step& s) { steps.push_back(s); });
    for (const char* n : order) boot::Notify(n);
    boot::End();
    ASSERT_EQ(steps.size(), 14u);
    EXPECT_FLOAT_EQ(steps.front().before, 0.0f);
    float sum = 0.0f, biggest = 0.0f;
    std::string biggestName;
    for (size_t i = 0; i < steps.size(); ++i)
    {
        if (i > 0) EXPECT_NEAR(steps[i].before, steps[i - 1].before + steps[i - 1].share, 1e-5);   // they tile the bar
        sum += steps[i].share;
        if (steps[i].share > biggest) { biggest = steps[i].share; biggestName = steps[i].what; }
    }
    EXPECT_NEAR(sum, 1.0f, 1e-4);                                                // the last step ends the bar
    EXPECT_NE(biggestName.find("TileTransport"), std::string::npos);            // the heavy tracer owns most of it
    EXPECT_GT(biggest, 0.2f);
    // The bar must not look finished early: before the last three steps it is well short of full.
    EXPECT_LT(steps[11].before, 0.9f);
    for (const boot::Step& st : steps) EXPECT_GE(st.share, 0.03f);            // every step keeps a visible share
}
