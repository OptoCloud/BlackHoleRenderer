#include "Application.h"
#include "Utils/Env.h"
#include "Utils/Log.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>

#ifndef BHR_VERSION
#define BHR_VERSION "dev"   // set from the CMake project version (Source/App/CMakeLists.txt)
#endif

// Switches:
//   --vr                  render to a SteamVR headset (falls back to the desktop if none)
//   --vr-sim              render the VR path against a simulated headset (no hardware).
//                         Development and debugging only: deliberately not offered in the GUI.
//   --no-startup          skip the main menu (also BHR_NOSTARTUP=1)
//   --version             print the version and exit
//
// Headless render: no window is shown and the focus is left alone (the window exists
// hidden, for Vulkan); input is ignored, and the app exits when the job is done (exit
// code 0 ok, 2 failed). The BHR_SHOT auto-capture runs hidden the same way.
//   --show-window                   show the old progress window instead (also BHR_SHOW_WINDOW=1)
//   --render-still <out.exr>        trace one final image of the startup view
//   --render-sequence <timeline>    render every frame of a timeline JSON
//   --out <dir>                     sequence output folder (default "frames")
//   --name <prefix>                 sequence file prefix (default "frame")
//   --timeline <file> --time <s>    still: pose from a timeline at time s
//   --size <W>x<H>                  render size. Headless: rendered OFFSCREEN at this size
//                                   (may exceed the monitor); the window is a small preview.
//                                   Interactive: the window size.
//   --duty <0.05..1>                GPU share (default 1.0 headless)
//   --budget <ms>                   GPU time per submission (default 400)
//   --draft                         fp64 draft quality (1 ray per pixel)
namespace {
void PrintUsage()
{
    std::printf(
        "BlackHoleRenderer [--vr | --vr-sim] [--no-startup]\n"
        "BlackHoleRenderer --render-still out.exr [--timeline t.json --time s] [options]\n"
        "BlackHoleRenderer --render-sequence t.json --out dir [--name prefix] [options]\n"
        "options: --size WxH  --duty 0.05..1  --budget ms  --draft  --show-window\n"
        "(headless renders run without a window unless --show-window or BHR_SHOW_WINDOW=1)\n");
}
} // namespace

int main(int argc, char** argv)
{
    try
    {
        bhr::InitLogging();

        bhr::Application::HeadlessRequest headless;
        int vr = 0; // 1 SteamVR, 2 simulated
        bool noStartup = false;
        bool showWindow = false;
        std::string sizeArg;
        bool badArgs = false;
        auto next = [&](int& i) -> const char* {
            if (i + 1 >= argc) { LOG_ERROR("Missing value after {}", argv[i]); badArgs = true; return ""; }
            return argv[++i];
        };
        for (int i = 1; i < argc; ++i)
        {
            const char* a = argv[i];
            if      (std::strcmp(a, "--vr") == 0)              vr = 1;
            else if (std::strcmp(a, "--vr-sim") == 0)          vr = 2;
            else if (std::strcmp(a, "--no-startup") == 0)      noStartup = true;
            else if (std::strcmp(a, "--render-still") == 0)    { headless.kind = bhr::Application::HeadlessRequest::Kind::Still;    headless.out = next(i); }
            else if (std::strcmp(a, "--render-sequence") == 0) { headless.kind = bhr::Application::HeadlessRequest::Kind::Sequence; headless.timeline = next(i); }
            else if (std::strcmp(a, "--out") == 0)             { const char* v = next(i); if (headless.kind != bhr::Application::HeadlessRequest::Kind::Still) headless.out = v; }
            else if (std::strcmp(a, "--name") == 0)            headless.name = next(i);
            else if (std::strcmp(a, "--timeline") == 0)        headless.timeline = next(i);
            else if (std::strcmp(a, "--time") == 0)            headless.time = std::atof(next(i));
            else if (std::strcmp(a, "--size") == 0)            sizeArg = next(i);
            else if (std::strcmp(a, "--duty") == 0)            headless.duty = std::atof(next(i));
            else if (std::strcmp(a, "--budget") == 0)          headless.budgetMs = std::atof(next(i));
            else if (std::strcmp(a, "--draft") == 0)           headless.draft = true;
            else if (std::strcmp(a, "--show-window") == 0)     showWindow = true;
            else if (std::strcmp(a, "--version") == 0)         { std::printf("BlackHoleRenderer %s\n", BHR_VERSION); return 0; }
            else if (std::strcmp(a, "--help") == 0 || std::strcmp(a, "-h") == 0) { PrintUsage(); return 0; }
            else { LOG_ERROR("Unknown argument: {}", a); badArgs = true; }
        }
        if (badArgs) { PrintUsage(); return 2; }
        if (headless.kind != bhr::Application::HeadlessRequest::Kind::None && vr != 0)
        {
            LOG_ERROR("--vr cannot be combined with a headless render");
            return 2;
        }
        if (!sizeArg.empty())
        {
            // The render size is the window size; the window reads BHR_SIZE at construction.
            unsigned w = 0, h = 0;
            if (std::sscanf(sizeArg.c_str(), "%ux%u", &w, &h) != 2 && std::sscanf(sizeArg.c_str(), "%u,%u", &w, &h) != 2)
            {
                LOG_ERROR("--size expects WxH, got '{}'", sizeArg);
                return 2;
            }
            // Headless: --size is the OFFSCREEN render size. The window is only a
            // preview with the progress overlay, so it is kept small enough for any
            // monitor (same aspect ratio).
            if (headless.kind != bhr::Application::HeadlessRequest::Kind::None)
            {
                headless.width = w;
                headless.height = h;
                const double fit = std::min({1.0, 1280.0 / static_cast<double>(std::max(w, 1u)),
                                             720.0 / static_cast<double>(std::max(h, 1u))});
                w = std::max(64u, static_cast<unsigned>(static_cast<double>(w) * fit + 0.5));
                h = std::max(64u, static_cast<unsigned>(static_cast<double>(h) * fit + 0.5));
            }
            const std::string v = std::to_string(w) + "," + std::to_string(h);
#if defined(_WIN32)
            _putenv_s("BHR_SIZE", v.c_str());
#else
            setenv("BHR_SIZE", v.c_str(), 1);
#endif
        }

        // The GUI can ask to enter or leave VR. VR has to be chosen before Vulkan
        // starts, so the application is torn down and created again.
        for (;;)
        {
            bhr::Application::VRRequest relaunch = bhr::Application::VRRequest::Off;
            bool again = false;
            int exitCode = 0;
            {
                // Headless jobs and the BHR_SHOT auto-capture run with a hidden window unless a
                // visible one is asked for. Interactive and VR runs always show it.
                const bool scripted = headless.kind != bhr::Application::HeadlessRequest::Kind::None
                                   || bhr::EnvString("BHR_SHOT") != nullptr;
                const bool hidden = scripted && vr == 0 && !showWindow && !bhr::EnvFlag("BHR_SHOW_WINDOW");
                bhr::Application app(hidden);
                if (vr == 1) app.RequestVR(bhr::Application::VRRequest::SteamVR);
                if (vr == 2) app.RequestVR(bhr::Application::VRRequest::Simulated);
                if (noStartup) app.SkipStartup();
                // A bare --timeline (no job) is kept too: BHR_SHOT_PREVIEW frames its camera.
                if (headless.kind != bhr::Application::HeadlessRequest::Kind::None || !headless.timeline.empty())
                    app.RequestHeadless(headless);
                app.Run();
                exitCode = app.GetExitCode();
                again = app.WantsRelaunch();
                relaunch = app.RelaunchRequest();
            }
            if (!again)
                return exitCode;
            vr = relaunch == bhr::Application::VRRequest::Simulated ? 2
               : relaunch == bhr::Application::VRRequest::SteamVR   ? 1 : 0;
            noStartup = false;      // leaving VR lands on the main menu
        }
    }
    catch (const std::exception& e)
    {
        LOG_FATAL("Fatal error: {}", e.what());
        return 1;
    }
}
