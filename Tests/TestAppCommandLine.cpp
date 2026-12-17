// The renderer's command line (App/CommandLine.h): flags, cross-flag rules, errors, env.

#include <gtest/gtest.h>

#include "App/CommandLine.h"

#include <cstdlib>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

namespace {

using bhr::AppCommandLine;
using bhr::AppCommandLineExit;
using Kind = bhr::HeadlessRequest::Kind;

// Sets (or, with nullptr, unsets) an environment variable for the scope of a test.
class ScopedEnv
{
public:
    ScopedEnv(const char* name, const char* value) : m_name(name)
    {
        if (const char* old = std::getenv(name)) m_old = old;
        Set(value);
    }
    ~ScopedEnv() { Set(m_old ? m_old->c_str() : nullptr); }
    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;

private:
    void Set(const char* value)
    {
#if defined(_WIN32)
        _putenv_s(m_name.c_str(), value ? value : "");   // "" removes it on Windows
#else
        if (value) setenv(m_name.c_str(), value, 1); else unsetenv(m_name.c_str());
#endif
    }
    std::string m_name;
    std::optional<std::string> m_old;
};

// The env switches the parser reads, cleared so the machine's own settings do not leak in.
struct CleanEnv
{
    ScopedEnv noStartup{"BHR_NOSTARTUP", nullptr};
    ScopedEnv showWindow{"BHR_SHOW_WINDOW", nullptr};
    ScopedEnv vr{"BHR_VR", nullptr};
};

bhr::AppCommandLineResult Parse(std::initializer_list<const char*> flags)
{
    std::vector<const char*> argv{"BlackHoleRenderer"};
    argv.insert(argv.end(), flags.begin(), flags.end());
    return bhr::ParseAppArgs(argv, "1.2.3");
}

AppCommandLine Ok(std::initializer_list<const char*> flags)
{
    auto r = Parse(flags);
    if (const auto* e = std::get_if<AppCommandLineExit>(&r))
    {
        ADD_FAILURE() << "unexpected exit " << e->code << ": " << e->err;
        return {};
    }
    return std::get<AppCommandLine>(r);
}

AppCommandLineExit Fail(std::initializer_list<const char*> flags)
{
    auto r = Parse(flags);
    if (!std::holds_alternative<AppCommandLineExit>(r))
    {
        ADD_FAILURE() << "expected the parser to exit";
        return {};
    }
    return std::get<AppCommandLineExit>(r);
}

} // namespace

TEST(AppCommandLine, NoArgumentsIsInteractive)
{
    CleanEnv env;
    const AppCommandLine c = Ok({});
    EXPECT_EQ(c.headless.kind, Kind::None);
    EXPECT_EQ(c.vr, bhr::VrLaunch::Off);
    EXPECT_FALSE(c.noStartup);
    EXPECT_FALSE(c.showWindow);
    EXPECT_TRUE(c.windowSize.empty());
    EXPECT_EQ(c.headless.name, "frame");
    EXPECT_DOUBLE_EQ(c.headless.duty, 1.0);
    EXPECT_DOUBLE_EQ(c.headless.budgetMs, 0.0);
}

TEST(AppCommandLine, Still)
{
    CleanEnv env;
    const AppCommandLine c = Ok({"--render-still", "out.exr", "--timeline", "t.json", "--time", "2.5",
                                 "--draft", "--duty", "0.5", "--budget", "200", "--show-window"});
    EXPECT_EQ(c.headless.kind, Kind::Still);
    EXPECT_EQ(c.headless.out, "out.exr");
    EXPECT_EQ(c.headless.timeline, "t.json");
    EXPECT_DOUBLE_EQ(c.headless.time, 2.5);
    EXPECT_TRUE(c.headless.draft);
    EXPECT_DOUBLE_EQ(c.headless.duty, 0.5);
    EXPECT_DOUBLE_EQ(c.headless.budgetMs, 200.0);
    EXPECT_TRUE(c.showWindow);
}

TEST(AppCommandLine, ExrLayout)
{
    CleanEnv env;
    const AppCommandLine d = Ok({"--render-still", "out.exr"});
    EXPECT_FALSE(d.headless.exr.singlePart);  // multi-part, beauty + data, by default
    EXPECT_EQ(d.headless.exr.dataLayers, bhr::DataLayers::Standard);
    const AppCommandLine c = Ok({"--render-still", "out.exr", "--single-part", "--data-layers", "observer"});
    EXPECT_TRUE(c.headless.exr.singlePart);
    EXPECT_EQ(c.headless.exr.dataLayers, bhr::DataLayers::Observer);
    EXPECT_EQ(Ok({"--render-sequence", "t.json", "--data-layers", "NONE"}).headless.exr.dataLayers,
              bhr::DataLayers::None);
    EXPECT_EQ(Fail({"--render-still", "out.exr", "--data-layers", "all"}).code, 2);
}

TEST(AppCommandLine, DisplayPictureOnlyWhenAsked)
{
    using bhr::image::ColorSpace;
    using bhr::image::PictureFormat;
    CleanEnv env;
    EXPECT_FALSE(Ok({"--render-still", "out.exr"}).headless.picture.has_value());   // EXR only by default
    EXPECT_FALSE(Ok({"--render-sequence", "t.json"}).headless.picture.has_value());

    const AppCommandLine a = Ok({"--render-still", "out.exr", "--format", "tiff"});
    ASSERT_TRUE(a.headless.picture.has_value());
    EXPECT_EQ(a.headless.picture->format, PictureFormat::Tiff);
    EXPECT_EQ(a.headless.picture->color, ColorSpace::Srgb);
    EXPECT_FALSE(a.headless.picture->hdrFollowsDisplay);

    const AppCommandLine b = Ok({"--render-sequence", "t.json", "--colorspace", "rec2020-pq", "--paper-white", "250",
                                 "--peak", "4000"});
    ASSERT_TRUE(b.headless.picture.has_value());
    EXPECT_EQ(b.headless.picture->format, PictureFormat::Png);   // a colour space alone means PNG
    EXPECT_EQ(b.headless.picture->color, ColorSpace::Rec2020Pq);
    EXPECT_FLOAT_EQ(b.headless.picture->paperWhiteNits, 250.0f);
    EXPECT_FLOAT_EQ(b.headless.picture->peakNits, 4000.0f);

    const AppCommandLine c = Ok({"--render-still", "o.exr", "--format", "jxl", "--colorspace", "scrgb"});
    EXPECT_EQ(c.headless.picture->color, ColorSpace::ScRgb);
}

TEST(AppCommandLine, DisplayPictureErrors)
{
    CleanEnv env;
    EXPECT_EQ(Fail({"--format", "png"}).code, 2);                                         // no job
    EXPECT_EQ(Fail({"--render-still", "o.exr", "--format", "bmp"}).code, 2);
    EXPECT_EQ(Fail({"--render-still", "o.exr", "--colorspace", "adobe-rgb"}).code, 2);
    EXPECT_EQ(Fail({"--render-still", "o.exr", "--format", "tiff", "--colorspace", "rec2020-pq"}).code, 2);   // no PQ tag
    EXPECT_EQ(Fail({"--render-still", "o.exr", "--colorspace", "scrgb"}).code, 2);         // PNG has no float
    EXPECT_EQ(Fail({"--render-still", "o.exr", "--paper-white", "5"}).code, 2);             // below the range
    EXPECT_EQ(Fail({"--render-still", "o.exr", "--peak", "20000"}).code, 2);                // above the range
    EXPECT_EQ(Fail({"--render-still", "o.exr", "--paper-white", "500", "--peak", "300"}).code, 2);
    if (!bhr::image::IsAvailable(bhr::image::PictureFormat::Avif))
        EXPECT_EQ(Fail({"--render-still", "o.exr", "--format", "avif"}).code, 2);
}

TEST(AppCommandLine, Sequence)
{
    CleanEnv env;
    const AppCommandLine c = Ok({"--render-sequence", "t.json", "--out", "dir", "--name", "shot"});
    EXPECT_EQ(c.headless.kind, Kind::Sequence);
    EXPECT_EQ(c.headless.timeline, "t.json");
    EXPECT_EQ(c.headless.out, "dir");
    EXPECT_EQ(c.headless.name, "shot");
}

TEST(AppCommandLine, OutOnlyAppliesToSequences)
{
    CleanEnv env;
    // A still writes to its own path, wherever --out stands.
    EXPECT_EQ(Ok({"--out", "dir", "--render-still", "a.exr"}).headless.out, "a.exr");
    EXPECT_EQ(Ok({"--render-still", "a.exr", "--out", "dir"}).headless.out, "a.exr");
    EXPECT_EQ(Ok({"--out", "dir", "--render-sequence", "t.json"}).headless.out, "dir");
}

TEST(AppCommandLine, BareTimelineIsKeptWithoutAJob)
{
    CleanEnv env;
    const AppCommandLine c = Ok({"--timeline", "t.json", "--time", "4"});
    EXPECT_EQ(c.headless.kind, Kind::None);
    EXPECT_EQ(c.headless.timeline, "t.json");
    EXPECT_DOUBLE_EQ(c.headless.time, 4.0);
}

TEST(AppCommandLine, RepeatedOptionKeepsTheLastValue)
{
    CleanEnv env;
    EXPECT_EQ(Ok({"--render-sequence", "t.json", "--name", "a", "--name", "b"}).headless.name, "b");
}

TEST(AppCommandLine, NegativeNumbersAreValues)
{
    CleanEnv env;
    EXPECT_DOUBLE_EQ(Ok({"--render-still", "a.exr", "--timeline", "t.json", "--time", "-1.5"}).headless.time, -1.5);
}

TEST(AppCommandLine, DutyIsClampedLikeTheJob)
{
    CleanEnv env;
    EXPECT_DOUBLE_EQ(Ok({"--duty", "0.01"}).headless.duty, 0.05);
    EXPECT_DOUBLE_EQ(Ok({"--duty", "3"}).headless.duty, 1.0);
}

TEST(AppCommandLine, VrSwitches)
{
    CleanEnv env;
    EXPECT_EQ(Ok({"--vr"}).vr, bhr::VrLaunch::SteamVR);
    EXPECT_EQ(Ok({"--vr-sim"}).vr, bhr::VrLaunch::Simulated);
    EXPECT_TRUE(Ok({"--vr", "--no-startup"}).noStartup);
}

TEST(AppCommandLine, VrEnvIsRejectedWithAHeadlessJobLikeVr)
{
    CleanEnv env;
    for (const char* on : {"1", "sim", "yes"})
    {
        ScopedEnv vr("BHR_VR", on);
        EXPECT_NE(Fail({"--render-still", "a.exr"}).err.find("BHR_VR"), std::string::npos) << on;
        EXPECT_EQ(Fail({"--render-sequence", "t.json"}).code, 2) << on;
        EXPECT_EQ(Ok({}).vr, bhr::VrLaunch::Off) << on;   // interactive: Application reads it
    }
    ScopedEnv off("BHR_VR", "0");
    EXPECT_EQ(Ok({"--render-still", "a.exr"}).headless.kind, Kind::Still);
    EXPECT_FALSE(bhr::VrEnvRequested(nullptr));
    EXPECT_FALSE(bhr::VrEnvRequested("off"));
}

TEST(AppCommandLine, MalformedRenderSizeEnvKeepsTheCommandLineSize)
{
    using bhr::CommandLineSize;
    const CommandLineSize cli{3840, 2160};
    std::string warning;
    EXPECT_EQ(bhr::ResolveRenderSize(cli, nullptr, warning), cli);
    EXPECT_EQ(bhr::ResolveRenderSize(cli, "", warning), cli);
    EXPECT_TRUE(warning.empty());
    EXPECT_EQ(bhr::ResolveRenderSize(cli, "800,600", warning), (CommandLineSize{800, 600}));
    EXPECT_EQ(bhr::ResolveRenderSize(cli, "800x600", warning), (CommandLineSize{800, 600}));
    EXPECT_TRUE(warning.empty());
    for (const char* bad : {"big", "800", "0,600", "800,600,3"})
    {
        warning.clear();
        EXPECT_EQ(bhr::ResolveRenderSize(cli, bad, warning), cli) << bad;
        EXPECT_NE(warning.find(bad), std::string::npos) << warning;
    }
    EXPECT_EQ(bhr::ResolveRenderSize({}, "big", warning), (CommandLineSize{}));   // no --size: none
}

TEST(AppCommandLine, InteractiveSizeIsTheWindowSize)
{
    CleanEnv env;
    const AppCommandLine c = Ok({"--size", "2560x1440"});
    EXPECT_EQ(c.windowSize, "2560,1440");
    EXPECT_EQ(c.headless.width, 0u);
    EXPECT_EQ(Ok({"--size", "800,600"}).windowSize, "800,600");
}

TEST(AppCommandLine, HeadlessSizeIsOffscreenWithAFittedPreviewWindow)
{
    CleanEnv env;
    const AppCommandLine c = Ok({"--render-still", "a.exr", "--size", "3840x2160"});
    EXPECT_EQ(c.headless.width, 3840u);
    EXPECT_EQ(c.headless.height, 2160u);
    EXPECT_EQ(c.windowSize, "1280,720");   // fit into 1280x720, same aspect
    // A small render keeps its size; a thin one keeps the 64 px floor.
    EXPECT_EQ(Ok({"--render-still", "a.exr", "--size", "640x480"}).windowSize, "640,480");
    EXPECT_EQ(Ok({"--render-still", "a.exr", "--size", "8000x10"}).windowSize, "1280,64");
}

TEST(AppCommandLine, SizeParser)
{
    using bhr::CommandLineSize;
    EXPECT_EQ(bhr::ParseCommandLineSize("1920x1080"), (CommandLineSize{1920, 1080}));
    EXPECT_EQ(bhr::ParseCommandLineSize("1920,1080"), (CommandLineSize{1920, 1080}));
    for (const char* bad : {"", "1920", "x1080", "1920x", "1920x1080x", "0x10", "-5x10", "19.5x10", "1920X1080", "1920x1080 "})
        EXPECT_FALSE(bhr::ParseCommandLineSize(bad).has_value()) << bad;
}

TEST(AppCommandLine, Errors)
{
    CleanEnv env;
    struct Case { std::vector<const char*> args; const char* needle; };
    const std::vector<Case> cases = {
        {{"--render-still"}, "--render-still"},                         // missing value
        {{"--size", "big"}, "WxH"},                                      // bad --size
        {{"--frobnicate"}, "frobnicate"},                                // unknown flag
        {{"stray"}, "stray"},                                            // unexpected positional
        {{"--time", "soon"}, "--time"},                                  // not a number
        {{"--vr", "--render-still", "a.exr"}, "--vr cannot be combined"},
        {{"--vr-sim", "--render-sequence", "t.json"}, "--vr cannot be combined"},
        {{"--vr", "--vr-sim"}, "--vr"},
        {{"--render-still", "a.exr", "--render-sequence", "t.json"}, "--render"},
        {{"--render-sequence", "t.json", "--timeline", "u.json"}, "--timeline"},
        {{"--no-startup=1"}, "no-startup"},
        // --display-info prints and exits: never with a render job or VR.
        {{"--display-info", "--render-still", "a.exr"}, "--display-info"},
        {{"--render-sequence", "t.json", "--display-info"}, "--display-info"},
        {{"--display-info", "--vr"}, "--display-info"},
    };
    for (const Case& c : cases)
    {
        std::vector<const char*> argv{"BlackHoleRenderer"};
        argv.insert(argv.end(), c.args.begin(), c.args.end());
        const auto r = bhr::ParseAppArgs(argv, "1.2.3");
        ASSERT_TRUE(std::holds_alternative<AppCommandLineExit>(r)) << c.args[0];
        const auto& e = std::get<AppCommandLineExit>(r);
        EXPECT_EQ(e.code, 2) << c.args[0];
        EXPECT_NE(e.err.find(c.needle), std::string::npos) << e.err;
        EXPECT_TRUE(e.out.empty());
    }
}

TEST(AppCommandLine, DisplayInfo)
{
    CleanEnv env;
    EXPECT_FALSE(Ok({}).displayInfo);
    const AppCommandLine r = Ok({"--display-info"});
    EXPECT_TRUE(r.displayInfo);
    EXPECT_EQ(r.headless.kind, Kind::None);
    EXPECT_TRUE(bhr::UsesDisplayDetection(r));
}

TEST(AppCommandLine, HeadlessRendersNeverDetectTheDisplay)
{
    CleanEnv env;
    // A headless job writes scene-linear EXR; the monitor (HDR or not) is never asked.
    EXPECT_FALSE(bhr::UsesDisplayDetection(Ok({"--render-still", "a.exr"})));
    EXPECT_FALSE(bhr::UsesDisplayDetection(Ok({"--render-sequence", "t.json", "--show-window"})));
    EXPECT_TRUE(bhr::UsesDisplayDetection(Ok({})));
    EXPECT_TRUE(bhr::UsesDisplayDetection(Ok({"--no-startup"})));
}

TEST(AppCommandLine, HelpAndVersion)
{
    CleanEnv env;
    const AppCommandLineExit v = Fail({"--version"});
    EXPECT_EQ(v.code, 0);
    EXPECT_NE(v.out.find("BlackHoleRenderer 1.2.3"), std::string::npos);
    for (const char* flag : {"--help", "-h"})
    {
        const AppCommandLineExit h = Fail({flag});
        EXPECT_EQ(h.code, 0);
        EXPECT_TRUE(h.err.empty());
        // Every flag is listed.
        for (const char* f : {"--vr", "--vr-sim", "--no-startup", "--render-still", "--render-sequence", "--out",
                              "--name", "--timeline", "--time", "--size", "--duty", "--budget", "--draft",
                              "--show-window", "--display-info", "--version", "BHR_NOSTARTUP", "BHR_SHOW_WINDOW"})
            EXPECT_NE(h.out.find(f), std::string::npos) << f;
    }
}

TEST(AppCommandLine, EnvSwitchesFollowEnvFlag)
{
    CleanEnv env;
    struct Case { const char* value; bool on; };
    // Utils/Env.h EnvFlag: on unless unset, "", "0", "false" or "off".
    for (const Case& c : {Case{"1", true}, Case{"yes", true}, Case{"anything", true}, Case{"OFF", true},
                          Case{"0", false}, Case{"false", false}, Case{"off", false}, Case{"", false}})
    {
        ScopedEnv a("BHR_NOSTARTUP", c.value), b("BHR_SHOW_WINDOW", c.value);
        const AppCommandLine r = Ok({});
        EXPECT_EQ(r.noStartup, c.on) << "'" << c.value << "'";
        EXPECT_EQ(r.showWindow, c.on) << "'" << c.value << "'";
    }
    // The flag wins over an env value that is off.
    ScopedEnv a("BHR_NOSTARTUP", "0"), b("BHR_SHOW_WINDOW", "0");
    EXPECT_TRUE(Ok({"--no-startup"}).noStartup);
    EXPECT_TRUE(Ok({"--show-window"}).showWindow);
}
