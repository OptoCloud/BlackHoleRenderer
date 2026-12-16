#pragma once

// Utils/CliDecimal.h - decimal integers on the command line. CLI11 reads an integer with
// strtoll base 0, so "--first 0042" (a zero-padded frame number, as the sequence files are
// named) came out as octal 34. DecimalIntegers() makes every integer option of an app read
// plain digits as decimal; 0x, 0b and 0o prefixes still select another base.

#include <CLI/CLI.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bhr {

// "0042" -> "42", "-007" -> "-7", "000" -> "0"; anything that is not sign and digits only,
// or has no leading zero, is returned as it is.
[[nodiscard]] inline std::string StripLeadingZeros(std::string_view s)
{
    size_t i = (!s.empty() && (s[0] == '+' || s[0] == '-')) ? 1 : 0;
    const size_t digits = i;
    if (i >= s.size() || s.find_first_not_of("0123456789", digits) != std::string_view::npos)
        return std::string(s);
    size_t z = i;
    while (z + 1 < s.size() && s[z] == '0')
        ++z;
    return std::string(s.substr(0, i)) + std::string(s.substr(z));
}

// The arguments with the value of every integer option made decimal ("--first 0042" and
// "--first=0042"). CLI11's own range checks (CLI::Bound) read the text before any transform
// added later could run, so the text is fixed before the parse. `storage` owns the strings
// the returned pointers refer to; keep it alive for the parse. args[0] is the program name.
[[nodiscard]] inline std::vector<const char*> DecimalIntegers(const CLI::App& app, std::span<const char* const> args,
                                                              std::vector<std::string>& storage)
{
    const auto isInt = [&app](const std::string& name) {
        if (name.size() < 2 || name[0] != '-')
            return false;
        const CLI::Option* o = app.get_option_no_throw(name);
        const std::string t = o ? o->get_type_name() : std::string();
        // Validators add their text after the type ("INT in [0 - 2147483647]").
        return t.rfind("INT", 0) == 0 || t.rfind("UINT", 0) == 0;
    };
    storage.clear();
    storage.reserve(args.size());   // the pointers below stay valid
    std::vector<const char*> out;
    out.reserve(args.size());
    bool fixNext = false;
    for (size_t i = 0; i < args.size(); ++i)
    {
        std::string a = args[i];
        if (i > 0 && fixNext)
            a = StripLeadingZeros(a);
        else if (const size_t eq = a.find('='); i > 0 && eq != std::string::npos && a[0] == '-' && isInt(a.substr(0, eq)))
            a = a.substr(0, eq + 1) + StripLeadingZeros(a.substr(eq + 1));
        fixNext = i > 0 && !fixNext && a.find('=') == std::string::npos && isInt(a);
        storage.push_back(std::move(a));
        out.push_back(storage.back().c_str());
    }
    return out;
}

} // namespace bhr
