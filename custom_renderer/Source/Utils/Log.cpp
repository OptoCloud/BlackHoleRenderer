#include "Log.h"

#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace bhr {

void InitLogging()
{
    auto console = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
    console->set_level(spdlog::level::debug);

    auto file = std::make_shared<spdlog::sinks::basic_file_sink_mt>("blackhole.log", true);
    file->set_level(spdlog::level::trace);

    auto logger = std::make_shared<spdlog::logger>("bhr", spdlog::sinks_init_list{console, file});
    logger->set_level(spdlog::level::trace);
    logger->set_pattern("[%H:%M:%S.%e] [%^%l%$] %v");

    spdlog::set_default_logger(logger);
    LOG_INFO("BlackHole Renderer v{}.{}.{}", 0, 1, 0);
}

} // namespace bhr
