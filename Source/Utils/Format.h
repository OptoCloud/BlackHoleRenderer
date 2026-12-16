#pragma once

#include <fmt/format.h>

#include <array>
#include <cstddef>
#include <utility>

namespace bhr {

/// fmt::format_to_n into a fixed buffer that is always NUL-terminated (truncating when the
/// text does not fit). Returns the number of characters stored, excluding the NUL. Never
/// allocates; for the per-frame HUD and label paths that fill a stack buffer.
template <class... Args>
std::size_t FormatTo(char* buf, std::size_t capacity, fmt::format_string<Args...> format, Args&&... args)
{
    if (capacity == 0) return 0;
    const auto r = fmt::format_to_n(buf, capacity - 1, format, std::forward<Args>(args)...);
    *r.out = '\0';
    return static_cast<std::size_t>(r.out - buf);
}

template <std::size_t N, class... Args>
std::size_t FormatTo(char (&buf)[N], fmt::format_string<Args...> format, Args&&... args)
{
    return FormatTo(buf, N, format, std::forward<Args>(args)...);
}

template <std::size_t N, class... Args>
std::size_t FormatTo(std::array<char, N>& buf, fmt::format_string<Args...> format, Args&&... args)
{
    return FormatTo(buf.data(), N, format, std::forward<Args>(args)...);
}

} // namespace bhr
