#pragma once

// Utils/Env.h - reading the BHR_* environment switches the same way everywhere.

#include <cstdlib>
#include <cstring>

namespace bhr {

// A switch: on when the variable is set to anything except "", "0", "false" or "off".
// (Testing only for presence made BHR_SOMETHING=0 turn the thing ON.)
inline bool EnvFlag(const char* name)
{
    const char* v = std::getenv(name);
    if (!v || !*v) return false;
    return std::strcmp(v, "0") != 0 && std::strcmp(v, "false") != 0 && std::strcmp(v, "off") != 0;
}

// A number. Returns true and writes `out` (clamped to [lo, hi]) only when the variable is
// set to a complete number; an unset, empty or malformed value ("12abc", "x") leaves
// `out` untouched, where std::atof used to turn it into 0.
inline bool EnvNumber(const char* name, double& out, double lo = -1e300, double hi = 1e300)
{
    const char* v = std::getenv(name);
    if (!v || !*v) return false;
    char* end = nullptr;
    const double x = std::strtod(v, &end);
    while (end && (*end == ' ' || *end == '	')) ++end;
    if (end == v || (end && *end) || x != x) return false;
    out = x < lo ? lo : x > hi ? hi : x;
    return true;
}

template <class T>
inline bool EnvNumber(const char* name, T& out, double lo = -1e300, double hi = 1e300)
{
    double x = static_cast<double>(out);
    if (!EnvNumber(name, x, lo, hi)) return false;
    out = static_cast<T>(x);
    return true;
}

// A string switch or a path: the value, or nullptr when the variable is unset or empty.
inline const char* EnvString(const char* name)
{
    const char* v = std::getenv(name);
    return (v && *v) ? v : nullptr;
}

// A switch whose default is not "off": writes `out` (EnvFlag semantics) only when the
// variable is set, so BHR_X=0 can turn off a default-on thing and unset keeps the default.
inline bool EnvFlag(const char* name, bool& out)
{
    if (!EnvString(name)) return false;
    out = EnvFlag(name);
    return true;
}

// A list of numbers separated by ',' or 'x' ("1920,1080", "1920x1080", "178,-12,3").
// Reads up to maxCount and returns how many were read; stops at the first malformed one
// (the numbers before it count, like sscanf). Unset or empty: 0.
inline int EnvNumbers(const char* name, double* out, int maxCount)
{
    const char* v = EnvString(name);
    int n = 0;
    while (v && n < maxCount)
    {
        while (*v == ' ' || *v == '\t') ++v;
        char* end = nullptr;
        const double x = std::strtod(v, &end);
        if (end == v || x != x) break;
        out[n++] = x;
        v = end;
        while (*v == ' ' || *v == '\t') ++v;
        if (*v != ',' && *v != 'x') break;
        ++v;
    }
    return n;
}

} // namespace bhr
