// TestGpuNearStars.cpp - the generated stars near the camera as the GPU reads them: the buffer
// Universe/NearStars.h writes, found by device address and direction bin by
// Shaders/FlatSpace/Starfield.hlsli. Same harness as TestGpuShaders.cpp (Tests/GpuHarness.h).

#include "GpuHarness.h"

#include "Universe/NearStars.h"
#include <cstring>
#include <fmt/format.h>

using namespace GpuHarness;
using bhr::DVec3;
using bhr::universe::NearStarBin;
using bhr::universe::NearStarBuffer;
using bhr::universe::NearStarRadiusPc;

namespace {

struct TestStar { DVec3 dir; double dist, lum; bool close; };

// Counting sort into the production layout; `close` stars go to the list every ray walks.
NearStarBuffer Pack(const std::vector<TestStar>& stars, double temp)
{
    NearStarBuffer out;
    const size_t nb = static_cast<size_t>(6) * out.bins * out.bins;
    out.binStart.assign(nb + 2, 0);
    out.count = static_cast<uint32_t>(stars.size());
    auto binOf = [&](const TestStar& s) {
        return s.close ? nb : static_cast<size_t>(NearStarBin(s.dir, out.bins));
    };
    for (const TestStar& s : stars) ++out.binStart[binOf(s) + 1];
    for (size_t b = 1; b < out.binStart.size(); ++b) out.binStart[b] += out.binStart[b - 1];
    std::vector<uint32_t> next = out.binStart;
    out.stars.assign(stars.size() * 8, 0.0f);
    for (const TestStar& s : stars)
    {
        float* f = &out.stars[static_cast<size_t>(next[binOf(s)]++) * 8];
        f[0] = static_cast<float>(s.dir.x * s.dist);
        f[1] = static_cast<float>(s.dir.y * s.dist);
        f[2] = static_cast<float>(s.dir.z * s.dist);
        f[3] = static_cast<float>(s.lum);
        f[4] = static_cast<float>(temp);
    }
    return out;
}

DVec3 Unit(double x, double y, double z)
{
    const double l = std::sqrt(x * x + y * y + z * z);
    return DVec3(x / l, y / l, z / l);
}

} // namespace

// Every star in the buffer is found where it is, with its own distance and luminosity, and
// only once: for point stars of one temperature seen through a Gaussian of sigma, the light
// added at angle theta from the star is  C (R / d)^2 exp(-theta^2 / 2 v) / v  with
// v = sigma^2 + (R / d)^2 / 4 (the Gaussian convolved with a disc of angular radius R / d),
// one constant C (the disc radiance) and R from NearStarRadiusPc. C is taken from the first
// star; every other star, query direction (off centre, across bin and cube-face edges) and the
// close list must reproduce it. A wrong byte offset, stride, bin or address changes a star's
// L or d or loses it; a star visited twice doubles.
// Tolerance: theta is formed from float32 directions (~1e-7 rad of 1e-3), so the exponent
// (<= theta^2 / 2 v = 2) is good to a few 1e-4; 2e-3 relative.
TEST(GpuShaders, NearStarsAreReadFromTheirBuffer)
{
    REQUIRE_GPU();
    const double sigma = 1.0e-3, temp = 5772.0, nearPc = 20.0, edge = 2.0 / 16.0;
    std::vector<TestStar> stars = {
        {Unit(1.0, 0.03, 0.02), 2.0, 1e8, false},
        {Unit(-1.0, 0.4, -0.3), 3.0, 2e8, false},
        {Unit(0.2, 1.0, -0.5), 4.0, 3e8, false},
        {Unit(0.1, -1.0, 0.7), 5.0, 4e8, false},
        {Unit(-0.6, 0.2, 1.0), 6.0, 5e8, false},
        {Unit(0.3, -0.4, -1.0), 7.0, 6e8, false},
        {Unit(1.0, edge + 1e-5, 0.3), 2.5, 1.5e8, false},     // just past a bin edge
        {Unit(1.0, -edge - 1e-5, -0.6), 3.5, 2.5e8, false},
        {Unit(1.0, 0.9999, -0.2), 4.5, 3.5e8, false},         // by a cube-face edge
        {Unit(0.9999, -1.0, -0.9998), 5.5, 4.5e8, false},     // by a cube corner
        {Unit(-0.2, -0.3, 1.0), 6.5, 5.5e8, true},            // the close list
        {Unit(1.0, edge + 1e-5 + 0.02, 0.3), 2.0, 1e8, false},
    };
    const NearStarBuffer packed = Pack(stars, temp);
    const NearStarBuffer empty  = Pack({}, temp);

    GpuContext& gpu = GpuContext::Get();
    auto full = gpu.MakeAddressBuffer(packed.ByteSize());
    auto none = gpu.MakeAddressBuffer(empty.ByteSize());
    if (!full.address || !none.address) GTEST_SKIP() << "no bufferDeviceAddress";
    packed.Write(full.mapped);
    empty.Write(none.mapped);

    // Queries: each star's centre, and 2 sigma away in four directions (some of them in the
    // neighbouring bin or face, which the ray must then look into).
    std::vector<DVec3> dirs;
    std::vector<size_t> who;
    std::vector<double> theta;
    for (size_t s = 0; s < stars.size(); ++s)
    {
        const DVec3 d = stars[s].dir;
        const DVec3 e1 = std::abs(d.z) < 0.9 ? Unit(d.y, -d.x, 0.0) : Unit(0.0, d.z, -d.y);
        const DVec3 e2 = Unit(d.y * e1.z - d.z * e1.y, d.z * e1.x - d.x * e1.z, d.x * e1.y - d.y * e1.x);
        dirs.push_back(d); who.push_back(s); theta.push_back(0.0);
        for (const DVec3& e : {e1, e2})
            for (double sign : {-1.0, 1.0})
            {
                const double t = 2.0 * sigma;
                dirs.push_back(Unit(d.x + sign * t * e.x, d.y + sign * t * e.y, d.z + sign * t * e.z));
                who.push_back(s); theta.push_back(std::atan(t));
            }
    }
    auto run = [&](VkDeviceAddress addr, int bins) {
        std::vector<In> in;
        for (const DVec3& d : dirs)
        {
            In c;
            c.v[0] = {d.x, d.y, d.z, sigma};
            c.v[1] = {3.0, -2.0, 1.0, 1.0};
            c.v[2] = {nearPc, static_cast<double>(bins), static_cast<double>(addr & 0xffffffffull),
                      static_cast<double>(addr >> 32)};
            in.push_back(c);
        }
        return gpu.Run(TEST_NEARSTAR, in);
    };
    const auto with = run(full.address, packed.bins);
    const auto without = run(none.address, empty.bins);
    gpu.Free(full);
    gpu.Free(none);

    double C[3] = {0, 0, 0}, worst = 0.0;
    for (size_t q = 0; q < dirs.size(); ++q)
    {
        const TestStar& s = stars[who[q]];
        const double R = NearStarRadiusPc(s.lum, temp);
        const double angR = R / s.dist, v = sigma * sigma + 0.25 * angR * angR;
        const double shape = angR * angR * std::exp(-0.5 * theta[q] * theta[q] / v) / v;
        for (int k = 0; k < 3; ++k)
        {
            const double light = with[q].v[0][k] - without[q].v[0][k];
            if (q == 0) { C[k] = light / shape; ASSERT_GT(C[k], 0.0) << "the first star was not drawn"; }
            const double off = std::abs(light / (C[k] * shape) - 1.0);
            worst = std::max(worst, off);
            EXPECT_LE(off, 2e-3) << "star " << who[q] << " theta " << theta[q] << " channel " << k << ": light "
                                 << light << ", expected " << C[k] * shape;
        }
    }
    fmt::print("[ NEARSTAR ] {} stars, {} queries, worst relative deviation {:.2e}\n", stars.size(), dirs.size(),
                worst);
}

// Stars built at one position, seen from another: the shader subtracts the observer's
// displacement (the gate in Universe/NearStarGate.h keeps the buffer instead of rebuilding), so
// a star appears in the direction and at the distance of p - shift, with the brightness of that
// distance, and a star pushed past the near radius by the move is dropped (the hashed stars own
// it). Same closed form as above, with the star's apparent direction and distance after the move.
TEST(GpuShaders, NearStarsSeenFromAShiftedObserver)
{
    REQUIRE_GPU();
    const double sigma = 1.0e-3, temp = 5772.0, nearPc = 20.0;
    const DVec3 shift(0.03, -0.02, 0.01);
    const double drift = std::sqrt(0.03 * 0.03 + 0.02 * 0.02 + 0.01 * 0.01) / 2.0;   // nearest star at 2 pc
    struct Placed { DVec3 dir; double dist, lum; };
    const std::vector<Placed> placed = {
        {Unit(1.0, 0.03, 0.02), 2.0, 1e8},   {Unit(-1.0, 0.4, -0.3), 3.0, 2e8}, {Unit(0.2, 1.0, -0.5), 4.0, 3e8},
        {Unit(0.1, -1.0, 0.7), 5.0, 4e8},    {Unit(-0.6, 0.2, 1.0), 6.0, 5e8},  {Unit(0.3, -0.4, -1.0), 7.0, 6e8},
        {Unit(0.5, 0.5, 0.1), 19.99, 7e8},   // inside nearPc after the move or not: decided below from p - shift
        {Unit(-0.5, 0.2, 0.4), 20.01, 7e8},
    };
    std::vector<TestStar> stars;
    for (const Placed& p : placed) stars.push_back({p.dir, p.dist, p.lum, false});
    const NearStarBuffer packed = Pack(stars, temp);

    GpuContext& gpu = GpuContext::Get();
    auto buf = gpu.MakeAddressBuffer(packed.ByteSize());
    if (!buf.address) GTEST_SKIP() << "no bufferDeviceAddress";
    packed.Write(buf.mapped);

    std::vector<In> in;
    std::vector<DVec3> apparent;
    std::vector<double> dist;
    for (const Placed& p : placed)
    {
        const DVec3 rel(p.dir.x * p.dist - shift.x, p.dir.y * p.dist - shift.y, p.dir.z * p.dist - shift.z);
        const double d = std::sqrt(rel.x * rel.x + rel.y * rel.y + rel.z * rel.z);
        apparent.push_back(DVec3(rel.x / d, rel.y / d, rel.z / d));
        dist.push_back(d);
        In c;
        c.v[0] = {rel.x / d, rel.y / d, rel.z / d, sigma};
        c.v[1] = {3.0, -2.0, 1.0, 1.0};
        c.v[2] = {nearPc, static_cast<double>(packed.bins), static_cast<double>(buf.address & 0xffffffffull),
                  static_cast<double>(buf.address >> 32)};
        c.v[3] = {shift.x, shift.y, shift.z, drift};
        in.push_back(c);
    }
    const auto out = gpu.Run(TEST_NEARSTAR, in);
    gpu.Free(buf);

    double C[3] = {0, 0, 0};
    for (size_t q = 0; q < placed.size(); ++q)
    {
        const double R = NearStarRadiusPc(placed[q].lum, temp);
        const double angR = R / dist[q], v = sigma * sigma + 0.25 * angR * angR;
        const double shape = angR * angR / v;
        if (dist[q] > nearPc)
        {
            for (int k = 0; k < 3; ++k)
                EXPECT_EQ(out[q].v[0][k], 0.0) << "star " << q << " is beyond the near radius after the move";
            continue;
        }
        for (int k = 0; k < 3; ++k)
        {
            if (q == 0) { C[k] = out[q].v[0][k] / shape; ASSERT_GT(C[k], 0.0) << "the first star was not drawn"; }
            EXPECT_NEAR(out[q].v[0][k] / (C[k] * shape), 1.0, 2e-3) << "star " << q << " channel " << k;
        }
    }
}

// At the centre of a resolved disc there is no limb darkening or background.
// Normalising the hue to unit luminance leaves just the V-band Planck ratio.
TEST(GpuShaders, StarfieldShiftsThePhotosphereAtFixedRadius)
{
    REQUIRE_GPU();
    const auto packed = Pack({{Unit(1, 0, 0), 1e-6, 1.0, true}}, 5772.0);
    auto& gpu = GpuContext::Get();
    auto buf = gpu.MakeAddressBuffer(packed.ByteSize());
    if (!buf.address) GTEST_SKIP() << "no bufferDeviceAddress";
    packed.Write(buf.mapped);
    std::vector<In> in;
    for (double g : {0.1, 0.5, 1.0, 2.0, 10.0})
    {
        In c;
        c.v[0] = {1, 0, 0, 1e-3};
        c.v[1] = {0, 0, 0, g};
        c.v[2] = {20, static_cast<double>(packed.bins), static_cast<double>(buf.address & 0xffffffffull),
                  static_cast<double>(buf.address >> 32)};
        in.push_back(c);
    }
    const auto out = gpu.Run(TEST_NEARSTAR, in);
    gpu.Free(buf);
    ASSERT_EQ(out.size(), in.size());
    for (size_t i = 0; i < in.size(); ++i)
    {
        const double g = in[i].v[1][3], x = 26160.0 / 5772.0;
        const double expected = 600 * std::expm1(x) / std::expm1(x / g);
        const auto& rgb = out[i].v[0];
        // The float exponent reaches 45, amplifying roundoff in T by up to 45x.
        EXPECT_NEAR(0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2], expected, 2e-5 * expected) << g;
    }
}

TEST(GpuShaders, SystemSphereHasLambertPhaseAndFiniteLimb)
{
    REQUIRE_GPU();
    auto packed = Pack({{Unit(1,0,0), 5e-8, -1e-8, true}}, 0);
    packed.stars[5] = -1;
    auto& gpu = GpuContext::Get();
    auto buf = gpu.MakeAddressBuffer(packed.ByteSize());
    if (!buf.address) GTEST_SKIP() << "no bufferDeviceAddress";
    packed.Write(buf.mapped);
    std::vector<In> in;
    for (double y : {0., 0.12, 0.21})
    {
        In c{};
        c.v[0] = {std::sqrt(1-y*y), y, 0, 1e-4};
        c.v[1] = {0,0,0,1};
        c.v[2] = {20, double(packed.bins), double(buf.address & 0xffffffffull), double(buf.address >> 32)};
        in.push_back(c);
    }
    const auto out = gpu.Run(TEST_NEARSTAR, in);
    gpu.Free(buf);
    ASSERT_EQ(out.size(), 3u);
    // At sin(theta)=0.12 the impact is 0.6 radii and the chord half-length 0.8.
    EXPECT_NEAR(out[0].v[0][0], 0.5, 1e-6);
    EXPECT_NEAR(out[1].v[0][0], 0.5*(5*0.12*0.12 + 0.8*std::sqrt(1-0.12*0.12)), 2e-6);
    EXPECT_EQ(out[2].v[0][0], 0);
}

TEST(GpuShaders, OrbitalMapWrapsLongitudeAndFiltersLinearLight)
{
    REQUIRE_GPU();
    // Looking down +Z, the disc centre has normal -Z at the longitude seam.
    auto packed = Pack({{Unit(0,0,1),5e-8,-1e-8,true}},-8);
    const std::array<uint32_t,9> map{4, 255,0,0,0, 0,0,0,255u<<8};
    auto& gpu = GpuContext::Get();
    auto buf = gpu.MakeAddressBuffer(packed.ByteSize()+sizeof(map));
    if (!buf.address) GTEST_SKIP() << "no bufferDeviceAddress";
    packed.Write(buf.mapped);
    std::memcpy(static_cast<unsigned char*>(buf.mapped)+packed.ByteSize(),map.data(),sizeof(map));
    In c{};
    c.v[0] = {0,0,1,1e-4};
    c.v[1] = {0,0,0,1};
    c.v[2] = {20,double(packed.bins),double(buf.address & 0xffffffffull),double(buf.address >> 32)};
    const auto out = gpu.Run(TEST_NEARSTAR, std::vector<In>{c});
    gpu.Free(buf);
    ASSERT_EQ(out.size(),1u);
    // Four equal weights, with one red and one green texel at radiance 4.
    EXPECT_NEAR(out[0].v[0][0],1.,2e-6);
    EXPECT_NEAR(out[0].v[0][1],1.,2e-6);
    EXPECT_EQ(out[0].v[0][2],0);
}

TEST(GpuShaders, StarfieldShiftedCullPreservesPatchLight)
{
    REQUIRE_GPU();
    constexpr double floor = 1e-3;
    std::vector<In> in;
    for (double g : {0.005, 0.05, 0.1, 0.5, 2.0, 10.0})
        for (double vis : {0.0, std::sqrt(1.0 / floor)})
        {
            In c;
            c.v[0] = {1, 0, 0, 0.0005 * g};
            c.v[1] = {3, -2, 1, 1};
            c.v[2] = {vis, 6, 1, 1};
            c.v[3] = {0.001 * g, g, 0, 0};
            in.push_back(c);
        }
    const auto out = GpuContext::Get().Run(TEST_STARPATCH, in);
    ASSERT_EQ(out.size(), in.size());
    for (size_t i = 0; i < in.size(); i += 2)
        for (size_t channel = 0; channel < 3; ++channel)
        {
            const double reference = out[i].v[0][channel] / 256;
            if (i == 0) EXPECT_EQ(reference, 0.0);
            EXPECT_NEAR(reference, out[i + 1].v[0][channel] / 256, floor) << in[i].v[3][1];
        }
}
