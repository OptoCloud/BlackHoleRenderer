#pragma once

// App/AppUtil.h - small helpers shared by the application's translation units.

#include <nfd.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace bhr {

// A path as typed or pasted: Windows "Copy as path" (Shift+right-click) wraps it in double
// quotes, which the user then pastes into a text field. The stray quote poisons the
// extension sniff and the file name handed to the OS. Strip surrounding quotes and
// whitespace. (A double quote is not a legal path character on Windows.)
inline std::string TrimPath(const std::string& s)
{
    const char* trim = " \t\r\n\"";
    const auto b = s.find_first_not_of(trim);
    if (b == std::string::npos) return "";
    return s.substr(b, s.find_last_not_of(trim) - b + 1);
}

// A recent-files list: most recent first, no duplicates, at most `max` entries.
// `item` is taken by value: it may be an element of `list` itself.
template <class T>
void PushRecent(std::vector<T>& list, T item, std::size_t max = 8)
{
    list.erase(std::remove(list.begin(), list.end(), item), list.end());
    list.insert(list.begin(), std::move(item));
    if (list.size() > max) list.resize(max);
}

// Native open (or, with saveName, save) dialog via nativefiledialog-extended: real native
// APIs on each OS (Win32 IFileDialog / macOS Cocoa / Linux portal), no shelling out.
// One filter, e.g. ("Images", "png,jpg"). Returns the chosen path, or "" when cancelled.
// NFD does not change the working directory, so the relative "Shaders/..." lookups stay valid.
inline std::string FileDialog(const char* filterName, const char* filterSpec, const char* saveName = nullptr)
{
    if (NFD_Init() != NFD_OKAY)
        return "";
    nfdchar_t* out = nullptr;
    const nfdfilteritem_t filters[1] = {{filterName, filterSpec}};
    const nfdresult_t r = saveName ? NFD_SaveDialog(&out, filters, 1, nullptr, saveName)
                                   : NFD_OpenDialog(&out, filters, 1, nullptr);
    std::string result;
    if (r == NFD_OKAY && out)
    {
        result = out;
        NFD_FreePath(out);
    }
    NFD_Quit();
    return result;
}

} // namespace bhr
