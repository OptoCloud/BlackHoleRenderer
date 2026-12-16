// Text and path helpers of the app's GUI that need neither ImGui nor a window, so the
// tests can check them (Tests/TestUiFormat.cpp).
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>
#include <system_error>

namespace bhr {

// Local date and time for file names: 20261216_142501.
inline std::string Stamp()
{
    std::time_t tt = std::time(nullptr);
    std::tm tmv{};
#if defined(_WIN32)
    localtime_s(&tmv, &tt);
#else
    localtime_r(&tt, &tmv);
#endif
    char b[32];
    std::strftime(b, sizeof(b), "%Y%m%d_%H%M%S", &tmv);
    return b;
}

inline std::string FileStem(const std::string& path)
{
    return std::filesystem::path(path).stem().string();
}

// A "nice" tick spacing (1, 2 or 5 times a power of ten) near the wanted one.
inline double NiceStep(double want)
{
    if (!(want > 0.0)) return 1.0;
    const double p = std::pow(10.0, std::floor(std::log10(want)));
    const double m = want / p;
    return (m < 1.5 ? 1.0 : m < 3.5 ? 2.0 : m < 7.5 ? 5.0 : 10.0) * p;
}

// Whole minutes and seconds, "m:ss" (a duration in seconds; truncated, negative as 0).
inline std::string FormatMinSec(double seconds)
{
    const int s = seconds > 0.0 ? static_cast<int>(seconds) : 0;
    char b[32];
    std::snprintf(b, sizeof(b), "%d:%02d", s / 60, s % 60);
    return b;
}

// Copies a string into a fixed text buffer (an ImGui input field), truncated and always
// terminated.
template <size_t N>
void CopyTo(char (&dst)[N], const std::string& src)
{
    std::snprintf(dst, N, "%s", src.c_str());
}
template <size_t N>
void CopyTo(std::array<char, N>& dst, const std::string& src)
{
    std::snprintf(dst.data(), N, "%s", src.c_str());
}

// An output file: the path typed (already trimmed), or <dir>/<date_time><suffix> when
// nothing was typed.
inline std::string ResolveOutPath(const std::string& typed, const std::string& dir, const std::string& suffix)
{
    return typed.empty() ? dir + "/" + Stamp() + suffix : typed;
}

// Creates the folder a file is written to. Failures are left to the write that follows.
inline void EnsureParentDir(const std::string& path)
{
    const std::filesystem::path fp(path);
    std::error_code ec;
    if (fp.has_parent_path())
        std::filesystem::create_directories(fp.parent_path(), ec);
}

} // namespace bhr
