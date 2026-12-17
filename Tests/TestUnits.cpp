// Display units (Universe/Units.h): conversions and the Auto choice.

#include <gtest/gtest.h>

#include "Universe/Units.h"

#include <cstring>

using namespace bhr::units;

TEST(Units, GeometricMetresForSgrA)
{
    // 1 M for 4e6 solar masses ~ 5.9 million km.
    EXPECT_NEAR(MetresPerM(std::log10(4.0e6)) / 1e9, 5.9065, 1e-3);
}

TEST(Units, ExplicitDistanceUnits)
{
    const double mpm = MetresPerM(6.6);
    EXPECT_STREQ(ToDist(10.0, mpm, Dist::Geometric).unit, "M");
    EXPECT_DOUBLE_EQ(ToDist(10.0, mpm, Dist::Geometric).v, 10.0);
    EXPECT_NEAR(ToDist(1.0, mpm, Dist::Kilometre).v, mpm / 1e3, 1e-6);
    EXPECT_NEAR(ToDist(kAU / mpm, mpm, Dist::AU).v, 1.0, 1e-12);
    EXPECT_NEAR(ToDist(kLightYear / mpm, mpm, Dist::LightYear).v, 1.0, 1e-12);
    EXPECT_NEAR(ToDist(kParsec / mpm, mpm, Dist::Parsec).v, 1.0, 1e-12);
    EXPECT_NEAR(ToDist(1.0, 1476.625, Dist::Metre).v, 1476.625, 1e-9);   // a 1 Msun hole
}

TEST(Units, AutoDistanceLadder)
{
    const double mpm = MetresPerM(6.6);   // ~5.9e9 m per M
    EXPECT_STREQ(ToDist(12.0, mpm, Dist::Auto).unit, "M");               // near the hole: M
    EXPECT_STREQ(ToDist(5000.0, mpm, Dist::Auto).unit, "AU");            // 3e13 m = 197 AU
    EXPECT_STREQ(ToDist(0.5 * kLightYear / mpm, mpm, Dist::Auto).unit, "LY");
    EXPECT_STREQ(ToDist(2e6 * kLightYear / mpm, mpm, Dist::Auto).unit, "kpc");   // 613 kpc
    // A stellar-mass hole: 2000 M = 3000 km.
    EXPECT_STREQ(ToDist(2000.0, MetresPerM(0.0), Dist::Auto).unit, "km");
}

// Each Auto step sits at a power of 1000 above the parsec (and pc starts at 1 LY): just below
// a boundary gives the smaller unit, just above it the larger one.
TEST(Units, AutoDistanceBoundaries)
{
    const double mpm = MetresPerM(6.6);
    const auto unitAt = [&](double metres) { return ToDist(metres / mpm, mpm, Dist::Auto).unit; };
    const double lo = 1.0 - 1e-9, hi = 1.0 + 1e-9;
    EXPECT_STREQ(unitAt(lo * kLightYear), "LY");
    EXPECT_STREQ(unitAt(hi * kLightYear), "pc");
    EXPECT_STREQ(unitAt(lo * 1e3 * kParsec), "pc");
    EXPECT_STREQ(unitAt(hi * 1e3 * kParsec), "kpc");
    EXPECT_STREQ(unitAt(lo * 1e6 * kParsec), "kpc");
    EXPECT_STREQ(unitAt(hi * 1e6 * kParsec), "Mpc");
    EXPECT_STREQ(unitAt(lo * 1e9 * kParsec), "Mpc");
    EXPECT_STREQ(unitAt(hi * 1e9 * kParsec), "Gpc");
    EXPECT_STREQ(unitAt(1e3 * 1e9 * kParsec), "Gpc");   // no unit above Gpc
    EXPECT_STREQ(unitAt(-2e4 * kParsec), "kpc");        // the magnitude decides
    // The universe scale that used to read 3.1e+08 pc now reads 310 Mpc.
    const Value v = ToDist(3.1e8 * kParsec / mpm, mpm, Dist::Auto);
    EXPECT_STREQ(v.unit, "Mpc");
    EXPECT_NEAR(v.v, 310.0, 310.0 * 1e-12);
}

TEST(Units, ParsecMultiples)
{
    const double mpm = MetresPerM(6.6);
    const struct { Dist u; double pc; const char* label; const char* name; } rows[] = {
        {Dist::Parsec, 1.0, "pc", "parsecs"},
        {Dist::Kiloparsec, 1e3, "kpc", "kiloparsecs"},
        {Dist::Megaparsec, 1e6, "Mpc", "megaparsecs"},
        {Dist::Gigaparsec, 1e9, "Gpc", "gigaparsecs"},
    };
    for (const auto& r : rows)
    {
        const double inM = 2.5 * r.pc * kParsec / mpm;
        const Value q = ToDist(inM, mpm, r.u);
        EXPECT_STREQ(q.unit, r.label);
        EXPECT_NEAR(q.v, 2.5, 2.5 * 1e-12) << r.label;
        EXPECT_NEAR(q.scale, r.pc * kParsec, r.pc * kParsec * 1e-15) << r.label;
        // Round trip: the value times the unit factor is the distance in metres again.
        EXPECT_NEAR(q.v * q.scale / mpm, inM, inM * 1e-12) << r.label;
        EXPECT_STREQ(DistNames()[static_cast<int>(r.u)], r.name);
    }
    // The saved indices of the older units did not move.
    EXPECT_EQ(static_cast<int>(Dist::Parsec), 6);
    EXPECT_EQ(static_cast<int>(Dist::Count), 10);
    EXPECT_STREQ(DistNames()[static_cast<int>(Dist::LightYear)], "light-years");
}

TEST(Units, Speeds)
{
    EXPECT_STREQ(ToSpeed(0.5, Speed::Auto).unit, "c");
    EXPECT_STREQ(ToSpeed(1e-4, Speed::Auto).unit, "km/s");               // ~30 km/s
    EXPECT_STREQ(ToSpeed(1e-7, Speed::Auto).unit, "m/s");                // ~30 m/s
    EXPECT_NEAR(ToSpeed(1.0, Speed::KmPerS).v, 299792.458, 1e-6);
    EXPECT_NEAR(ToSpeed(1.0, Speed::KmPerH).v, 299792.458 * 3600.0, 1e-3);
    EXPECT_NEAR(ToSpeed(1.0, Speed::MPerS).v, kC, 1e-6);
}

TEST(Units, Format)
{
    char b[48];
    Format(b, sizeof(b), 1.23456);  EXPECT_STREQ(b, "1.235");
    Format(b, sizeof(b), 123.456);  EXPECT_STREQ(b, "123.5");
    Format(b, sizeof(b), 12345.6);  EXPECT_STREQ(b, "12346");
    Format(b, sizeof(b), 0.0);      EXPECT_STREQ(b, "0");
    FormatWithUnit(b, sizeof(b), Value{2.5, "km", 1e3});
    EXPECT_STREQ(b, "2.500 km");
}

// Near c the readout keeps every nine and never rounds up to 1 (it used to print 1.0000 from
// 0.99995 c on). eps = 1 - v is passed in accurately; two digits follow the nines, truncated.
TEST(Units, FractionOfCNeverReachesOne)
{
    char b[64];
    FormatFractionOfC(b, sizeof(b), 0.5, 0.5);
    EXPECT_STREQ(b, "0.5000");
    FormatFractionOfC(b, sizeof(b), 0.9996, 0.0004);
    EXPECT_STREQ(b, "0.99960");
    FormatFractionOfC(b, sizeof(b), 0.999877, 0.000123);
    EXPECT_STREQ(b, "0.99987");
    FormatFractionOfC(b, sizeof(b), 1.0, 1.23e-7);
    EXPECT_STREQ(b, "0.99999987");
    FormatFractionOfC(b, sizeof(b), 0.999, 1e-3);
    EXPECT_STREQ(b, "0.99900");
    FormatFractionOfC(b, sizeof(b), 0.99999, 0.0000099999);
    EXPECT_STREQ(b, "0.9999900");
    FormatFractionOfC(b, sizeof(b), 1.0, 3.2e-15);
    EXPECT_STREQ(b, "1 - 3.2e-15");
    // Every speed short of c prints below 1: no "1.0..." for any eps > 0.
    for (double e = 0.09; e > 1e-14; e *= 0.37)
    {
        FormatFractionOfC(b, sizeof(b), 1.0 - e, e);
        EXPECT_EQ(b[0], '0') << b;
    }
    EXPECT_NEAR(SpeedDeficitFromGamma(1e6), 5e-13, 1e-18);
    EXPECT_NEAR(SpeedDeficitFromGamma(1.0 / std::sqrt(1.0 - 0.99 * 0.99)), 0.01, 1e-12);
}

TEST(Units, SpeedDeficitSurvivesRoundingToLightSpeed)
{
    // At gamma = 2^40 the next term in 1/(2 gamma^2) + O(gamma^-4)
    // is far smaller than one double ulp. Both powers of two are exact.
    constexpr double gamma = 0x1p40;
    EXPECT_EQ(bhr::physics::SpeedFromGamma(gamma), 1.0);
    EXPECT_EQ(SpeedDeficitFromGamma(gamma), 0x1p-81);
    EXPECT_EQ(SpeedDeficitFromGamma(1.0), 1.0);
    EXPECT_EQ(SpeedDeficitFromGamma(std::nextafter(1.0, 0.0)), 1.0);
}
