// The lens bloom kernel's transform (PostProcessCore/LensBloom.h): the real-input FFT that
// BuildLensKernel uses against the plain complex FFT of the same grid, and the built kernel's
// own invariants (energy at DC, the background build equal to the parallel one).

#include "PostProcessCore/LensBloom.h"

#include <fmt/format.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <random>

using namespace bhr::post;

TEST(LensKernel, RealKernelFftIsTheComplexFftOfTheGrid)
{
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> value(0.0f, 1.0f);
    struct Case { size_t nx, ny, reach; };
    for (const Case c : {Case{64, 32, 15}, Case{32, 128, 9}, Case{16, 16, 0}, Case{256, 64, 31}})
    {
        const size_t count = 2 * c.reach + 1;
        std::vector<float> rows(count * c.nx);
        for (float& v : rows) v = value(rng);
        std::vector<Cplx> full(c.nx * c.ny, Cplx(0.0f, 0.0f));
        for (size_t r = 0; r < count; ++r)
            for (size_t x = 0; x < c.nx; ++x)
                full[((r + c.ny - c.reach) % c.ny) * c.nx + x] = Cplx(rows[r * c.nx + x], 0.0f);
        Fft2D(full, c.nx, c.ny, -1, [](size_t n, auto&& fn) { for (size_t i = 0; i < n; ++i) fn(i); });

        std::vector<Cplx> got;
        RealKernelFft(rows, c.nx, c.ny, c.reach, got, true);
        ASSERT_EQ(got.size(), full.size());
        // Both are float FFTs: errors of a few eps * log2(N) of the largest bin (the DC).
        const float tol = 1e-5f * std::abs(full[0]);
        float worst = 0.0f;
        for (size_t i = 0; i < got.size(); ++i)
            worst = std::max(worst, std::abs(got[i] - full[i]));
        EXPECT_LT(worst, tol) << c.nx << "x" << c.ny << " reach " << c.reach;
    }
}

TEST(LensKernel, HaloEnergyIsTheBloomIntensityAndSerialMatchesParallel)
{
    PostProcessSettings s;
    s.diffractionEnable = false;
    s.bloomIntensity    = 0.07f;
    const LensBloomGrid grid = LensBloomGridSize(s, 128, 96);
    LensFlareModel model;
    std::array<std::vector<Cplx>, 3> a, b;
    BuildLensKernel(s, grid.nx, grid.ny, 96, model, a, true);
    BuildLensKernel(s, grid.nx, grid.ny, 96, model, b, false);
    for (int ch = 0; ch < 3; ++ch)
    {
        EXPECT_NEAR(a[ch][0].real(), s.bloomIntensity, 1e-5f);
        EXPECT_EQ(a[ch], b[ch]);
    }
}

// Timing of the build for the headset level sizes (run by hand with
// --gtest_also_run_disabled_tests): half of 2016 x 2240 times 0.6, 0.8, 1.0.
TEST(LensKernel, DISABLED_BuildTime)
{
    const PostProcessSettings s;
    LensFlareModel model;
    std::array<std::vector<Cplx>, 3> out;
    BuildLensFlareModel(s, model);
    for (const auto [w, h] : {std::pair{605, 672}, std::pair{806, 896}, std::pair{1008, 1120}})
        for (const bool parallel : {true, false})
        {
            const LensBloomGrid grid = LensBloomGridSize(s, w, h);
            const auto start = std::chrono::steady_clock::now();
            BuildLensKernel(s, grid.nx, grid.ny, h, model, out, parallel);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            fmt::print("[ TIME     ] {}x{} ({}): {:.0f} ms\n", grid.nx, grid.ny, parallel ? "parallel" : "one thread", ms);
        }
}
