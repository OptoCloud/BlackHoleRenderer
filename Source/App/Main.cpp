#include "App/Application.h"
#include "App/CommandLine.h"
#include "Platform/DisplayInfo.h"
#include "Utils/Env.h"
#include "Utils/Log.h"

#include <fmt/format.h>

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <span>
#include <string>
#include <variant>

#ifndef BHR_VERSION
#define BHR_VERSION "dev"   // set from the CMake project version (Source/App/CMakeLists.txt)
#endif

// The options are in CommandLine.cpp; `BlackHoleRenderer --help` lists them.
int main(int argc, char** argv)
{
    try
    {
        // --help, --version, --display-info and a bad command line exit before the log file is
        // opened: opening it truncates blackhole.log, the last real run's (or crash's) log.
        const char* const* args = argv;
        const auto parsed = bhr::ParseAppArgs(std::span(args, static_cast<size_t>(argc)), BHR_VERSION);
        if (const auto* quit = std::get_if<bhr::AppCommandLineExit>(&parsed))
        {
            std::fputs(quit->out.c_str(), stdout);
            if (!quit->err.empty()) fmt::print(stderr, "error: {}\n", quit->err);
            return quit->code;
        }
        const auto& cl = std::get<bhr::AppCommandLine>(parsed);
        if (cl.displayInfo)
        {
            // No window and no Vulkan: only the OS display queries.
            std::fputs(bhr::FormatDisplayTable(bhr::EnumerateDisplays()).c_str(), stdout);
            return 0;
        }
        bhr::InitLogging();
        const bhr::Application::HeadlessRequest& headless = cl.headless;
        const bool isHeadless = headless.kind != bhr::Application::HeadlessRequest::Kind::None;
        bhr::VrLaunch vr = cl.vr;
        bool noStartup = cl.noStartup;
        if (!cl.windowSize.empty())
        {
            // The window reads BHR_SIZE at construction.
#if defined(_WIN32)
            _putenv_s("BHR_SIZE", cl.windowSize.c_str());
#else
            setenv("BHR_SIZE", cl.windowSize.c_str(), 1);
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
                const bool scripted = isHeadless || bhr::EnvString("BHR_SHOT") != nullptr;
                const bool hidden = scripted && vr == bhr::VrLaunch::Off && !cl.showWindow;
                bhr::Application app(hidden);
                if (vr != bhr::VrLaunch::Off) app.RequestVR(vr);
                if (noStartup) app.SkipStartup();
                // A bare --timeline (no job) is kept too: BHR_SHOT_PREVIEW frames its camera.
                if (isHeadless || !headless.timeline.empty())
                    app.RequestHeadless(headless);
                app.Run();
                exitCode = app.GetExitCode();
                again = app.WantsRelaunch();
                relaunch = app.RelaunchRequest();
            }
            if (!again)
                return exitCode;
            vr = relaunch;
            noStartup = false;      // leaving VR lands on the main menu
        }
    }
    catch (const std::exception& e)
    {
        LOG_FATAL("Fatal error: {}", e.what());
        return 1;
    }
}
