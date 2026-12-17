#pragma once

// App/CommandLine.h - the renderer's command line, parsed without side effects so the
// tests can run it. The option set and its help text live in CommandLine.cpp (CLI11);
// run `BlackHoleRenderer --help` for the list.

#include "App/State/RenderJob.h"
#include "App/Ui/UiCommands.h"   // VrLaunch

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace bhr {

// A --size value: "WxH" or "W,H".
struct CommandLineSize
{
    unsigned width  = 0;
    unsigned height = 0;
    bool operator==(const CommandLineSize&) const = default;
};

// The parsed options of a run.
struct AppCommandLine
{
    HeadlessRequest headless;     // kind None: interactive (a bare --timeline still fills it)
    VrLaunch        vr = VrLaunch::Off;
    bool            noStartup  = false;   // --no-startup or BHR_NOSTARTUP
    bool            showWindow = false;   // --show-window or BHR_SHOW_WINDOW
    // --size as the window size ("W,H", the BHR_SIZE format the window reads); empty when
    // --size is not given. Headless, --size is the offscreen size (headless.width/height)
    // and the window is a preview scaled to fit 1280x720.
    std::string     windowSize;
    // --display-info: print what the OS reports about each monitor (HDR, nits) and exit,
    // without a window or Vulkan.
    bool            displayInfo = false;
};

// Whether this run may ask the OS about the monitors (Platform/DisplayInfo, DXGI on
// Windows): --display-info and the interactive window. Headless renders never do: their
// output is scene-linear EXR, independent of any display.
[[nodiscard]] constexpr bool UsesDisplayDetection(const AppCommandLine& cl)
{
    return cl.displayInfo || cl.headless.kind == HeadlessRequest::Kind::None;
}

// The program should exit right away: --help, --version or a bad command line.
// `out` goes to stdout, `err` is the error (code 2) to log.
struct AppCommandLineExit
{
    int         code = 0;
    std::string out;
    std::string err;
};

using AppCommandLineResult = std::variant<AppCommandLine, AppCommandLineExit>;

// Parses argv (args[0] is the program name). Reads BHR_NOSTARTUP, BHR_SHOW_WINDOW and BHR_VR;
// never prints and never exits.
AppCommandLineResult ParseAppArgs(std::span<const char* const> args, std::string_view version);

// "1920x1080" or "1920,1080" (positive integers, nothing else); nullopt otherwise.
std::optional<CommandLineSize> ParseCommandLineSize(std::string_view s);

// BHR_VR as the application reads it: "sim", or any value EnvFlag counts as on. False for
// nullptr (unset). ParseAppArgs rejects it with a headless job, as it rejects --vr.
[[nodiscard]] bool VrEnvRequested(const char* value);

// The offscreen render size: BHR_RENDER_SIZE (`env`, "WxH" or "W,H") when it parses, else
// `cli` (a headless --size; 0x0 when none). A malformed value is ignored with `warning` set,
// so it never cancels --size.
[[nodiscard]] CommandLineSize ResolveRenderSize(CommandLineSize cli, const char* env, std::string& warning);

} // namespace bhr
