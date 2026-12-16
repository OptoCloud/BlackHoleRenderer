// TestCliDecimal.cpp - zero-padded integers on the command line are decimal (Utils/CliDecimal.h).

#include <gtest/gtest.h>

#include "Utils/CliDecimal.h"

#include <iterator>
#include <span>
#include <string>
#include <vector>

using namespace bhr;

TEST(CliDecimal, StripsLeadingZerosOnly)
{
    EXPECT_EQ(StripLeadingZeros("0042"), "42");
    EXPECT_EQ(StripLeadingZeros("-007"), "-7");
    EXPECT_EQ(StripLeadingZeros("000"), "0");
    EXPECT_EQ(StripLeadingZeros("0"), "0");
    EXPECT_EQ(StripLeadingZeros("17"), "17");
    EXPECT_EQ(StripLeadingZeros("0x1F"), "0x1F");   // other bases are left to CLI11
    EXPECT_EQ(StripLeadingZeros("0b101"), "0b101");
    EXPECT_EQ(StripLeadingZeros(""), "");
    EXPECT_EQ(StripLeadingZeros("-"), "-");
}

TEST(CliDecimal, PaddedFrameNumbersAreNotOctal)
{
    for (const bool fix : {false, true})
    {
        CLI::App app;
        int first = 0;
        unsigned seed = 0;
        std::string path;
        double scale = 0.0;
        app.add_option("--first", first);
        app.add_option("--seed", seed);
        app.add_option("--path", path);
        app.add_option("--scale", scale);
        const char* argv[] = {"t", "--path", "0042", "--scale", "0042.5", "--seed", "0010", "--first=0042"};
        std::vector<std::string> storage;
        const std::vector<const char*> args = fix ? DecimalIntegers(app, std::span<const char* const>(argv), storage)
                                                  : std::vector<const char*>(std::begin(argv), std::end(argv));
        app.parse(static_cast<int>(args.size()), args.data());
        EXPECT_EQ(first, fix ? 42 : 34) << "fix " << fix;     // the unfixed run documents the bug
        EXPECT_EQ(seed, fix ? 10u : 8u);
        EXPECT_EQ(path, "0042");                               // strings are never touched
        EXPECT_DOUBLE_EQ(scale, 42.5);
    }
}
