// The PostProcessor's command line (PostProcessor/CommandLine.h): positionals, flags into
// the settings, clamps, --effects order, the --sequence rules and the errors.

#include <gtest/gtest.h>

#include "PostProcessor/CommandLine.h"

#include <cmath>
#include <initializer_list>
#include <string>
#include <vector>

namespace {

using namespace bhr::post;
using PS = PostProcessSettings;

// --effects stand-in: "good.json" sets exposure 5 and a bloom intensity of 0.5, anything
// else fails.
std::string FakeEffects(const std::string& path, PS& s)
{
    if (path != "good.json") return "cannot open '" + path + "'";
    s.exposureEV = 5.0f;
    s.bloomIntensity = 0.5f;
    return {};
}

PostCommandLineResult Parse(std::initializer_list<const char*> args)
{
    std::vector<const char*> argv{"PostProcessor"};
    argv.insert(argv.end(), args.begin(), args.end());
    return ParsePostArgs(argv, FakeEffects);
}

PostCommandLine Ok(std::initializer_list<const char*> args)
{
    auto r = Parse(args);
    if (const auto* e = std::get_if<PostCommandLineExit>(&r))
    {
        ADD_FAILURE() << "unexpected exit " << e->code << ": " << e->err;
        return {};
    }
    return std::get<PostCommandLine>(r);
}

PostCommandLineExit Fail(std::initializer_list<const char*> args)
{
    auto r = Parse(args);
    if (!std::holds_alternative<PostCommandLineExit>(r))
    {
        ADD_FAILURE() << "expected the parser to exit";
        return {};
    }
    return std::get<PostCommandLineExit>(r);
}

} // namespace

TEST(PostCommandLine, PositionalsAndDefaults)
{
    const PostCommandLine c = Ok({"in.exr", "out.exr"});
    EXPECT_EQ(c.inPath, "in.exr");
    EXPECT_EQ(c.outPath, "out.exr");
    EXPECT_FALSE(c.sequence);
    EXPECT_FALSE(c.gpu);
    EXPECT_EQ(c.format, SequenceFormat::Picture);
    EXPECT_EQ(c.exrOut, "out.exr");   // an EXR output, no picture unless asked
    EXPECT_EQ(c.pictureOut, "");
    EXPECT_EQ(c.first, 0);
    EXPECT_EQ(c.last, -1);
    EXPECT_EQ(c.jobs, 1);
    const PS d;
    EXPECT_EQ(c.settings.exposureEV, d.exposureEV);
    EXPECT_EQ(c.settings.tonemap, d.tonemap);
    EXPECT_EQ(c.settings.flareEnable, d.flareEnable);
    EXPECT_EQ(c.settings.flareLightCount, 0);
    EXPECT_FALSE(c.meta.enable);
    EXPECT_TRUE(std::isnan(c.meta.pin[kDriverDose]));
}

TEST(PostCommandLine, ValuesReachTheSettings)
{
    const PostCommandLine c = Ok({"in.exr", "out.exr", "--exposure", "-1.5", "--tonemap", "agx", "--gamma", "0",
        "--no-bloom", "--bloom-model", "pyramid", "--flare", "--aperture-blades", "0", "--lens-dust", "0.7",
        "--ghost-source", "points", "--anamorphic-streak", "0.3", "--grain", "--grain-seed", "9",
        "--lateral-ca", "1.5", "--sensor-noise", "8", "--glitch-style", "camera", "--crack-site", "cover",
        "--vhs-format", "pal", "--vhs-speed", "slp", "--vhs-display", "tbc", "--png", "p.png", "--gpu",
        "--flux-range", "10", "1e6", "--temp-range", "300", "400", "--print-resolved"});
    const PS& s = c.settings;
    EXPECT_FLOAT_EQ(s.exposureEV, -1.5f);
    EXPECT_EQ(s.tonemap, TonemapOperator::AgX);
    EXPECT_FLOAT_EQ(s.gamma, 0.0f);
    EXPECT_FALSE(s.bloomEnable);
    EXPECT_EQ(s.bloomMode, PS::BloomMode::Pyramid);
    EXPECT_TRUE(s.flareEnable);
    EXPECT_EQ(s.apertureBlades, 0);
    EXPECT_TRUE(s.lensDustEnable);
    EXPECT_FLOAT_EQ(s.lensDust, 0.7f);
    EXPECT_EQ(s.ghostSource, PS::GhostSource::Points);
    EXPECT_TRUE(s.anamorphicEnable);
    EXPECT_FLOAT_EQ(s.anamorphicStreak, 0.3f);
    EXPECT_TRUE(s.grainEnable);
    EXPECT_EQ(s.grainSeed, 9u);
    EXPECT_TRUE(s.lateralCAEnable);
    EXPECT_TRUE(s.sensorNoiseEnable);
    EXPECT_FLOAT_EQ(s.sensorGain, 8.0f);
    EXPECT_EQ(s.glitchStyle, PS::GlitchStyle::Camera);
    EXPECT_EQ(s.crackSite, PS::CrackSite::CoverGlass);
    EXPECT_EQ(s.vhsFormat, PS::VhsFormat::PAL);
    EXPECT_EQ(s.vhsSpeed, PS::VhsSpeed::EP);
    EXPECT_EQ(s.vhsDisplay, PS::VhsDisplay::LineTBC);
    EXPECT_FLOAT_EQ(s.driverMapping.fluxLo, 10.0f);
    EXPECT_FLOAT_EQ(s.driverMapping.fluxHi, 1e6f);
    EXPECT_FLOAT_EQ(s.driverMapping.tempLo, 300.0f);
    EXPECT_FLOAT_EQ(s.driverMapping.tempHi, 400.0f);
    EXPECT_EQ(c.pngPath, "p.png");
    EXPECT_TRUE(c.gpu);
    EXPECT_TRUE(c.printResolved);
}

TEST(PostCommandLine, ClampsMatchTheOldParser)
{
    const PostCommandLine c = Ok({"in.exr", "out.exr", "--crack-shear", "50", "--vhs", "9", "--vhs-generations", "0",
        "--vhs-tracking", "-3", "--vhs-head-switch", "100", "--vhs-clog", "2", "--vhs-jitter", "-1",
        "--vignette", "-0.5", "--readout", "-2", "--link", "-1"});
    const PS& s = c.settings;
    EXPECT_FLOAT_EQ(s.crackShear, 10.0f);
    EXPECT_TRUE(s.vhsEnable);
    EXPECT_FLOAT_EQ(s.vhsWear, 4.0f);
    EXPECT_EQ(s.vhsGenerations, 1);
    EXPECT_FLOAT_EQ(s.vhsTracking, -1.0f);
    EXPECT_FLOAT_EQ(s.vhsHeadSwitch, 40.0f);
    EXPECT_FLOAT_EQ(s.vhsHeadClog, 1.0f);
    EXPECT_FLOAT_EQ(s.vhsJitter, 0.0f);
    EXPECT_TRUE(s.vignetteEnable);
    EXPECT_FLOAT_EQ(s.vignette, 0.0f);
    EXPECT_FLOAT_EQ(s.rsReadout, 0.0f);
    EXPECT_TRUE(s.linkEnable);
    EXPECT_FLOAT_EQ(s.linkMax, 0.0f);
    EXPECT_EQ(Ok({"a", "b", "--sequence", "--jobs", "100"}).jobs, 64);
    EXPECT_EQ(Ok({"a", "b", "--sequence", "--jobs", "0"}).jobs, 1);
    EXPECT_EQ(Ok({"a", "b", "--sequence", "--first", "-4"}).first, 0);
    // A zero-padded frame number is decimal, not octal (CLI11 reads "0042" as 34 by default).
    EXPECT_EQ(Ok({"a", "b", "--sequence", "--first", "0042", "--last", "0100"}).first, 42);
    EXPECT_EQ(Ok({"a", "b", "--sequence", "--first", "0042", "--last", "0100"}).last, 100);
}

TEST(PostCommandLine, StressFlags)
{
    const PostCommandLine c = Ok({"in.exr", "out.exr", "--radiation", "0.4", "--tidal-ca", "-1", "--thermal", "0.2",
        "--tidal-axis", "90", "--radiation-dose", "3", "--tidal-peak", "0.8", "--frame", "42",
        "--fracture-axes", "30,radial,-", "--stress-from-metadata"});
    const PostMetaStress& m = c.meta;
    EXPECT_TRUE(m.enable);
    EXPECT_TRUE(m.setRadiation && m.setTidal && m.setThermal && m.setAxis && m.setFrame);
    EXPECT_FLOAT_EQ(m.radiation, 0.4f);
    EXPECT_FLOAT_EQ(m.tidal, 0.0f);          // raised to 0
    EXPECT_FLOAT_EQ(m.thermal, 0.2f);
    EXPECT_FLOAT_EQ(m.pin[kDriverDose], 3.0f);
    EXPECT_FLOAT_EQ(m.pin[kDriverTidalPeak], 0.8f);
    EXPECT_EQ(c.settings.frameIndex, 42u);
    EXPECT_TRUE(c.settings.tidalAxisEnable);
    EXPECT_NEAR(c.settings.tidalAxisAngle, 1.5707963f, 1e-6f);
    ASSERT_EQ(m.axesGiven, 3);
    EXPECT_NEAR(m.axes[0], 0.5235988f, 1e-6f);
    EXPECT_EQ(m.axes[1], kFractureAxisRadial);
    EXPECT_EQ(m.axes[2], kFractureAxisUnknown);
}

TEST(PostCommandLine, FlareLightsAreRepeatable)
{
    const PostCommandLine c = Ok({"in.exr", "out.exr", "--flare-light", "0.25", "0.5", "1", "2", "3",
                                  "--flare-light", "0.75", "-0.1", "4", "5", "6"});
    const PS& s = c.settings;
    ASSERT_EQ(s.flareLightCount, 2);
    EXPECT_FLOAT_EQ(s.flareLightUV[0].x, 0.25f);   // U then V, in the given order
    EXPECT_FLOAT_EQ(s.flareLightUV[0].y, 0.5f);
    EXPECT_FLOAT_EQ(s.flareLightColor[0].x, 1.0f);
    EXPECT_FLOAT_EQ(s.flareLightColor[0].z, 3.0f);
    EXPECT_FLOAT_EQ(s.flareLightUV[1].y, -0.1f);
    EXPECT_FLOAT_EQ(s.flareLightColor[1].z, 6.0f);

    std::vector<const char*> argv{"PostProcessor", "in.exr", "out.exr"};
    for (int k = 0; k <= kMaxFlareLights; ++k)
        argv.insert(argv.end(), {"--flare-light", "0.5", "0.5", "1", "1", "1"});
    const auto r = ParsePostArgs(argv, FakeEffects);
    ASSERT_TRUE(std::holds_alternative<PostCommandLineExit>(r));
    EXPECT_NE(std::get<PostCommandLineExit>(r).err.find("Too many --flare-light"), std::string::npos);
}

TEST(PostCommandLine, EffectsFileComesFirstAndFlagsOverrideIt)
{
    // --effects after --exposure on the line: the flag still wins, the file's other values stay.
    const PostCommandLine c = Ok({"in.exr", "out.exr", "--exposure", "2", "--effects", "good.json"});
    EXPECT_FLOAT_EQ(c.settings.exposureEV, 2.0f);
    EXPECT_FLOAT_EQ(c.settings.bloomIntensity, 0.5f);

    const PostCommandLineExit e = Fail({"in.exr", "out.exr", "--effects", "missing.json"});
    EXPECT_EQ(e.code, 1);
    EXPECT_NE(e.err.find("missing.json"), std::string::npos) << e.err;
}

TEST(PostCommandLine, Sequence)
{
    const PostCommandLine c = Ok({"--sequence", "frames", "graded", "--format", "both", "--first", "3",
                                  "--last", "9", "--jobs", "4", "--no-motion", "--drivers", "d.json",
                                  "--driver-art", "art.json", "--write-drivers", "w.json"});
    EXPECT_TRUE(c.sequence);
    EXPECT_EQ(c.inPath, "frames");
    EXPECT_EQ(c.outPath, "graded");
    EXPECT_EQ(c.format, SequenceFormat::Both);
    EXPECT_EQ(c.first, 3);
    EXPECT_EQ(c.last, 9);
    EXPECT_EQ(c.jobs, 4);
    EXPECT_TRUE(c.noMotion);
    EXPECT_EQ(c.driversPath, "d.json");
    EXPECT_EQ(c.driverArtPath, "art.json");
    EXPECT_EQ(c.writeDrivers, "w.json");
    EXPECT_EQ(Ok({"--sequence", "a", "b", "--format", "exr"}).format, SequenceFormat::Exr);
}

TEST(PostCommandLine, DisplayPicture)
{
    using bhr::image::ColorSpace;
    using bhr::image::PictureFormat;
    // A picture output is the picture, graded at gamma 1 (the colour space's curve encodes).
    PostCommandLine c = Ok({"in.exr", "out.png"});
    EXPECT_EQ(c.pictureOut, "out.png");
    EXPECT_EQ(c.exrOut, "");
    EXPECT_EQ(c.picture.format, PictureFormat::Png);
    EXPECT_EQ(c.picture.color, ColorSpace::Srgb);
    EXPECT_FLOAT_EQ(c.settings.gamma, 1.0f);
    EXPECT_FLOAT_EQ(c.settings.displayHeadroom, 1.0f);

    // Beside an EXR output with --format; an HDR space rolls the grade off to peak / paper white.
    c = Ok({"in.exr", "out.exr", "--format", "jxl", "--colorspace", "rec2020-pq", "--paper-white", "200", "--peak", "1000"});
    EXPECT_EQ(c.exrOut, "out.exr");
    EXPECT_EQ(c.pictureOut, "out.jxl");
    EXPECT_EQ(c.picture.format, PictureFormat::Jxl);
    EXPECT_EQ(c.picture.color, ColorSpace::Rec2020Pq);
    EXPECT_DOUBLE_EQ(c.picture.levels.paperWhiteNits, 200.0);
    EXPECT_DOUBLE_EQ(c.picture.levels.peakNits, 1000.0);
    EXPECT_FLOAT_EQ(c.settings.displayHeadroom, 5.0f);

    // --picture names the file (its extension the format); an explicit --gamma stays.
    c = Ok({"in.exr", "out.exr", "--picture", "p.TIF", "--colorspace", "lin-rec2020", "--gamma", "1.5"});
    EXPECT_EQ(c.pictureOut, "p.TIF");
    EXPECT_EQ(c.picture.format, PictureFormat::Tiff);
    EXPECT_TRUE(c.picture.floatSamples);
    EXPECT_FLOAT_EQ(c.settings.gamma, 1.5f);

    // The legacy --png keeps the grade's gamma (2.2 by default).
    c = Ok({"in.exr", "out.exr", "--png", "p.png"});
    EXPECT_EQ(c.pictureOut, "");
    EXPECT_FLOAT_EQ(c.settings.gamma, PS{}.gamma);

    // --sequence: a picture format, exr, both, F+exr.
    c = Ok({"--sequence", "a", "b", "--format", "tiff+exr"});
    EXPECT_EQ(c.format, SequenceFormat::Both);
    EXPECT_EQ(c.picture.format, PictureFormat::Tiff);
    c = Ok({"--sequence", "a", "b", "--format", "both"});
    EXPECT_EQ(c.format, SequenceFormat::Both);
    EXPECT_EQ(c.picture.format, PictureFormat::Png);
    c = Ok({"--sequence", "a", "b"});
    EXPECT_EQ(c.format, SequenceFormat::Picture);
    EXPECT_FLOAT_EQ(c.settings.gamma, 1.0f);
    c = Ok({"--sequence", "a", "b", "--format", "exr"});
    EXPECT_FLOAT_EQ(c.settings.gamma, PS{}.gamma);   // no picture: the grade is left alone
}

TEST(PostCommandLine, DisplayPictureErrors)
{
    struct Case { std::vector<const char*> args; const char* needle; };
    const std::vector<Case> cases = {
        {{"in.exr", "out.exr", "--format", "bmp"}, "--format"},
        {{"in.exr", "out.exr", "--format", "exr"}, "--sequence only"},
        {{"in.exr", "out.exr", "--colorspace", "adobe"}, "--colorspace"},
        {{"in.exr", "out.tif", "--colorspace", "rec2020-pq"}, "TIFF"},
        {{"in.exr", "out.png", "--colorspace", "scrgb"}, "float"},
        {{"in.exr", "out.exr", "--picture", "p.bmp"}, "--picture"},
        {{"in.exr", "out.png", "--png", "q.png"}, "--png"},
        {{"in.exr", "out.png", "--paper-white", "500", "--peak", "300"}, "--peak"},
        {{"in.exr", "out.png", "--paper-white", "5"}, "--paper-white"},
        {{"--sequence", "a", "b", "--picture", "p.png"}, "--picture"},
    };
    for (const Case& c : cases)
    {
        std::vector<const char*> argv{"PostProcessor"};
        argv.insert(argv.end(), c.args.begin(), c.args.end());
        const auto r = ParsePostArgs(argv, FakeEffects);
        ASSERT_TRUE(std::holds_alternative<PostCommandLineExit>(r)) << c.needle;
        const auto& e = std::get<PostCommandLineExit>(r);
        EXPECT_EQ(e.code, 1) << c.needle;
        EXPECT_NE(e.err.find(c.needle), std::string::npos) << e.err;
    }
}

TEST(PostCommandLine, Errors)
{
    struct Case { std::vector<const char*> args; const char* needle; };
    const std::vector<Case> cases = {
        {{"in.exr"}, "output"},                                       // one positional
        {{"--sequence", "frames"}, "output"},
        {{"in.exr", "out.exr", "--exposure"}, "--exposure"},          // missing value
        {{"in.exr", "out.exr", "--flux-range", "1"}, "--flux-range"}, // one of two values
        {{"in.exr", "out.exr", "--bogus"}, "--bogus"},                // unknown option
        {{"in.exr", "out.exr", "extra"}, "extra"},                    // third positional
        {{"in.exr", "out.exr", "--tonemap", "filmic"}, "--tonemap"},
        {{"in.exr", "out.exr", "--bloom-model", "x"}, "--bloom-model"},
        {{"in.exr", "out.exr", "--ghost-source", "x"}, "--ghost-source"},
        {{"in.exr", "out.exr", "--glitch-style", "x"}, "--glitch-style"},
        {{"in.exr", "out.exr", "--crack-site", "x"}, "--crack-site"},
        {{"in.exr", "out.exr", "--vhs-format", "secam"}, "--vhs-format"},
        {{"in.exr", "out.exr", "--vhs-speed", "x"}, "--vhs-speed"},
        {{"in.exr", "out.exr", "--vhs-display", "x"}, "--vhs-display"},
        {{"--sequence", "a", "b", "--format", "jpg"}, "--format"},
        {{"in.exr", "out.exr", "--exposure", "bright"}, "--exposure"},
        {{"--sequence", "a", "b", "--radiation", "0.5"}, "per-frame flags"},
        {{"--sequence", "a", "b", "--frame", "3"}, "per-frame flags"},
        {{"--sequence", "a", "b", "--png", "x.png"}, "per-frame flags"},
        {{"--sequence", "a", "b", "--fracture-axes", "10"}, "per-frame flags"},
        {{"--sequence", "a", "b", "--tidal-peak", "1"}, "per-frame flags"},
    };
    for (const Case& c : cases)
    {
        std::vector<const char*> argv{"PostProcessor"};
        argv.insert(argv.end(), c.args.begin(), c.args.end());
        const auto r = ParsePostArgs(argv, FakeEffects);
        ASSERT_TRUE(std::holds_alternative<PostCommandLineExit>(r)) << c.needle;
        const auto& e = std::get<PostCommandLineExit>(r);
        EXPECT_EQ(e.code, 1) << c.needle;
        EXPECT_NE(e.err.find(c.needle), std::string::npos) << e.err;
    }
}

TEST(PostCommandLine, HelpListsTheFlags)
{
    for (const auto& args : {std::vector<const char*>{"PostProcessor"}, std::vector<const char*>{"PostProcessor", "--help"}})
    {
        const auto r = ParsePostArgs(args, FakeEffects);
        ASSERT_TRUE(std::holds_alternative<PostCommandLineExit>(r));
        const auto& e = std::get<PostCommandLineExit>(r);
        EXPECT_EQ(e.code, args.size() == 1 ? 1 : 0);   // no arguments: the help, as a failure
        for (const char* f : {"--sequence", "--effects", "--drivers", "--format", "--tonemap", "--bloom-model",
                              "--flare-light", "--grain-seed", "--vignette-fov", "--glitch-style", "--fracture-axes",
                              "--vhs-speed", "--stress-from-metadata", "--temp-range", "never modified"})
            EXPECT_NE(e.out.find(f), std::string::npos) << f;
    }
}
