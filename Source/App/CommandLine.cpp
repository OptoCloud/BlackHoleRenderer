#include "App/CommandLine.h"

#include "Utils/CliDecimal.h"

#include <CLI/CLI.hpp>

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <map>
#include <sstream>

namespace bhr {

namespace {

// BHR_* switch semantics (Utils/Env.h EnvFlag): on unless "0", "false" or "off". CLI11
// passes the environment value through this before it reaches the bool; a flag given on
// the command line arrives as "true".
std::string EnvFlagValue(const std::string& v)
{
    return (v == "0" || v == "false" || v == "off") ? "false" : "true";
}

std::optional<unsigned> ParseUnsigned(std::string_view s)
{
    unsigned v = 0;
    const char* end = s.data() + s.size();
    const auto [ptr, ec] = std::from_chars(s.data(), end, v);
    if (ec != std::errc{} || ptr != end || s.empty()) return std::nullopt;
    return v;
}

// Headless: the window is only a preview with the progress overlay, kept small enough
// for any monitor (same aspect ratio as the offscreen render).
CommandLineSize PreviewWindowSize(CommandLineSize render)
{
    const double fit = std::min({1.0, 1280.0 / static_cast<double>(std::max(render.width, 1u)),
                                 720.0 / static_cast<double>(std::max(render.height, 1u))});
    const auto scale = [fit](unsigned v) {
        return std::max(64u, static_cast<unsigned>(static_cast<double>(v) * fit + 0.5));
    };
    return {scale(render.width), scale(render.height)};
}

AppCommandLineExit Exit(int code, std::string out, std::string err = {})
{
    while (!err.empty() && (err.back() == '\n' || err.back() == '\r')) err.pop_back();
    return AppCommandLineExit{code, std::move(out), std::move(err)};
}

} // namespace

std::optional<CommandLineSize> ParseCommandLineSize(std::string_view s)
{
    const size_t sep = s.find_first_of("x,");
    if (sep == std::string_view::npos) return std::nullopt;
    const auto w = ParseUnsigned(s.substr(0, sep));
    const auto h = ParseUnsigned(s.substr(sep + 1));
    if (!w || !h || *w == 0 || *h == 0) return std::nullopt;
    return CommandLineSize{*w, *h};
}

AppCommandLineResult ParseAppArgs(std::span<const char* const> args, std::string_view version)
{
    using Kind = HeadlessRequest::Kind;

    CLI::App app{"Kerr black hole renderer: null geodesics traced on the GPU.", "BlackHoleRenderer"};
    app.usage("BlackHoleRenderer [--vr | --vr-sim] [--no-startup]\n"
              "       BlackHoleRenderer --render-still out.exr [--timeline t.json --time s] [options]\n"
              "       BlackHoleRenderer --render-sequence t.json --out dir [--name prefix] [options]");
    app.footer("Headless renders show no window and leave the focus alone (the window exists hidden,\n"
               "for Vulkan); input is ignored and the app exits when the job is done: exit code 0 ok,\n"
               "2 failed (also for a bad command line). The BHR_SHOT auto-capture runs hidden the\n"
               "same way.");
    app.set_version_flag("--version", "BlackHoleRenderer " + std::string(version), "Print the version and exit");
    // A repeated option keeps its last value, as the hand-written parser did.
    app.option_defaults()->multi_option_policy(CLI::MultiOptionPolicy::TakeLast);
    app.get_formatter()->column_width(34);
    app.get_formatter()->enable_footer_formatting(false);

    AppCommandLine r;
    std::string stillOut, sequenceTimeline, outDir, timeline, sizeArg;
    bool vr = false, vrSim = false;

    auto* vrOpt = app.add_flag("--vr", vr, "Render to a SteamVR headset (falls back to the desktop if none)");
    auto* vrSimOpt = app.add_flag("--vr-sim", vrSim,
        "Render the VR path against a simulated headset (no hardware). Development and debugging "
        "only: deliberately not offered in the GUI");
    vrOpt->excludes(vrSimOpt);
    app.add_flag("--no-startup", r.noStartup, "Skip the main menu")
        ->envname("BHR_NOSTARTUP")->transform(EnvFlagValue)->disable_flag_override();
    auto* displayInfo = app.add_flag("--display-info", r.displayInfo,
        "Print each monitor's HDR state, colour space, luminance and SDR white level, then exit");
    displayInfo->excludes(vrOpt)->excludes(vrSimOpt);

    const std::string job = "Headless render";
    auto* still = app.add_option("--render-still", stillOut, "Trace one final image of the startup view")
                      ->option_text("OUT.EXR")->group(job);
    auto* sequence = app.add_option("--render-sequence", sequenceTimeline, "Render every frame of a timeline JSON")
                         ->option_text("TIMELINE")->group(job);
    still->excludes(sequence);
    displayInfo->excludes(still)->excludes(sequence);
    app.add_option("--out", outDir, "Sequence output folder (default \"frames\"); ignored by --render-still")
        ->option_text("DIR")->group(job);
    app.add_option("--name", r.headless.name, "Sequence file prefix")
        ->capture_default_str()->group(job);
    auto* timelineOpt = app.add_option("--timeline", timeline,
        "Still: take the pose from this timeline at --time. Without a job it frames the "
        "BHR_SHOT_PREVIEW camera")->option_text("FILE")->group(job);
    timelineOpt->excludes(sequence);
    app.add_option("--time", r.headless.time, "Still: timeline time to pose at, seconds")
        ->capture_default_str()->group(job);
    app.add_option("--size", sizeArg,
        "Render size. Headless: rendered OFFSCREEN at this size (may exceed the monitor), the "
        "window is a small preview. Interactive: the window size")
        ->option_text("WxH")
        ->check(CLI::Validator([](const std::string& s) {
            return ParseCommandLineSize(s) ? std::string{} : "expects WxH, got '" + s + "'";
        }, "WxH"))
        ->group(job);
    app.add_option("--duty", r.headless.duty, "Share of GPU time the job may use")
        ->transform(CLI::Bound(0.05, 1.0))->capture_default_str()->group(job);
    app.add_option("--budget", r.headless.budgetMs, "GPU time per submission, ms (default 400)")
        ->option_text("MS")->group(job);
    app.add_flag("--draft", r.headless.draft, "fp64 draft quality (1 ray per pixel)")->group(job);
    app.add_flag("--single-part", r.headless.exr.singlePart,
        "Write one flat EXR part (data layers as data.<name>) for tools that read no multi-part files")
        ->group(job);
    const std::map<std::string, DataLayers> layerNames = {
        {"none", DataLayers::None}, {"standard", DataLayers::Standard}, {"observer", DataLayers::Observer}};
    app.add_option("--data-layers", r.headless.exr.dataLayers,
        "EXR data part: none, standard (closestR, escapeDir, hit, samples, steps) or observer "
        "(standard plus the observer-frame arrival direction obsDir)")
        ->transform(CLI::CheckedTransformer(layerNames, CLI::ignore_case))
        ->option_text("none|standard|observer")->group(job);
    std::string pictureFormat, pictureColor;
    float paperWhite = PictureExportSettings{}.paperWhiteNits, peak = PictureExportSettings{}.peakNits;
    auto* formatOpt = app.add_option("--format", pictureFormat,
        "Also write the display picture (the composite: exposure, bloom, tone map) beside each EXR "
        "as png, tiff, jxl or avif (an AVIF build only). Default: the EXR only")
        ->option_text("png|tiff|jxl|avif")->group(job);
    auto* colorOpt = app.add_option("--colorspace", pictureColor,
        "Colour space of the display picture: srgb (default), display-p3, lin-rec709, lin-rec2020, "
        "rec2020-pq, rec2020-hlg, scrgb (TIFF / JPEG XL float). Implies --format png when alone")
        ->option_text("NAME")->group(job);
    auto* paperOpt = app.add_option("--paper-white", paperWhite,
        "Nits of picture white for rec2020-pq, rec2020-hlg and scrgb; the tone map rolls off to peak / paper white")
        ->check(CLI::Range(kExportPaperWhite.lo, kExportPaperWhite.hi))->capture_default_str()->group(job);
    auto* peakOpt = app.add_option("--peak", peak, "Peak nits of the HDR picture (mastering display)")
        ->check(CLI::Range(kExportPeak.lo, kExportPeak.hi))->capture_default_str()->group(job);
    app.add_flag("--show-window", r.showWindow, "Show the progress window during a headless render")
        ->envname("BHR_SHOW_WINDOW")->transform(EnvFlagValue)->disable_flag_override()->group(job);

    try
    {
        std::vector<std::string> decimalStorage;
        const std::vector<const char*> decimal = DecimalIntegers(app, args, decimalStorage);
        app.parse(static_cast<int>(decimal.size()), decimal.data());
    }
    catch (const CLI::ParseError& e)
    {
        std::ostringstream out, err;
        const int code = app.exit(e, out, err);
        return Exit(code == static_cast<int>(CLI::ExitCodes::Success) ? 0 : 2, out.str(), err.str());
    }

    if (vr) r.vr = VrLaunch::SteamVR;
    if (vrSim) r.vr = VrLaunch::Simulated;
    if (*still)
    {
        r.headless.kind = Kind::Still;
        r.headless.out = stillOut;
        r.headless.timeline = timeline;
    }
    else if (*sequence)
    {
        r.headless.kind = Kind::Sequence;
        r.headless.timeline = sequenceTimeline;
        r.headless.out = outDir;
    }
    else
    {
        r.headless.out = outDir;
        r.headless.timeline = timeline;   // kept for BHR_SHOT_PREVIEW
    }
    if (r.headless.kind != Kind::None && r.vr != VrLaunch::Off)
        return Exit(2, {}, "--vr cannot be combined with a headless render");
    if (r.headless.kind != Kind::None && VrEnvRequested(std::getenv("BHR_VR")))
        return Exit(2, {}, "BHR_VR cannot be combined with a headless render (unset it or set it to 0)");

    if (*formatOpt || *colorOpt || *paperOpt || *peakOpt)
    {
        if (r.headless.kind == Kind::None)
            return Exit(2, {}, "--format, --colorspace, --paper-white and --peak need --render-still or --render-sequence");
        PictureExportSettings p;
        p.hdrFollowsDisplay = false;
        if (*formatOpt)
        {
            const auto f = image::ParsePictureFormat(pictureFormat);
            if (!f)
                return Exit(2, {}, "--format: unknown picture format '" + pictureFormat + "' (png, tiff, jxl, avif)");
            p.format = *f;
        }
        if (*colorOpt)
        {
            const auto c = image::ParseColorSpace(pictureColor);
            if (!c)
                return Exit(2, {}, "--colorspace: unknown colour space '" + pictureColor
                                       + "' (srgb, display-p3, lin-rec709, lin-rec2020, rec2020-pq, rec2020-hlg, scrgb)");
            p.color = *c;
        }
        if (const std::string_view why = image::Unsupported(p.format, p.color); !why.empty())
            return Exit(2, {}, "--format / --colorspace: " + std::string(why));
        if (peak < paperWhite)
            return Exit(2, {}, "--peak must be at least --paper-white");
        p.paperWhiteNits = paperWhite;
        p.peakNits = peak;
        r.headless.picture = p;
    }

    if (const auto size = ParseCommandLineSize(sizeArg))
    {
        CommandLineSize window = *size;
        if (r.headless.kind != Kind::None)
        {
            r.headless.width = size->width;
            r.headless.height = size->height;
            window = PreviewWindowSize(*size);
        }
        r.windowSize = std::to_string(window.width) + "," + std::to_string(window.height);
    }
    return r;
}

bool VrEnvRequested(const char* value)
{
    if (!value || !*value) return false;
    const std::string_view v = value;
    return v == "sim" || EnvFlagValue(std::string(v)) == "true";
}

CommandLineSize ResolveRenderSize(CommandLineSize cli, const char* env, std::string& warning)
{
    if (!env || !*env)
        return cli;
    if (const auto size = ParseCommandLineSize(env))
        return *size;
    warning = std::string("BHR_RENDER_SIZE=") + env + " is not WxH or W,H: ignored";
    return cli;
}

} // namespace bhr
