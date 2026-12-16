#pragma once

// App/Ui/SkyUi.h - the sky source the "Sky" panel and scenario files choose, and the panel's
// state. Recent-file lists are in-memory only (not saved across sessions).

#include <array>
#include <string>
#include <vector>

namespace bhr {

enum class SkyLayout : int
{
    Procedural      = 0,
    Equirectangular = 1,
    CubeFaces       = 2,
    MergedCube      = 3,
};

struct SkyUIState
{
    SkyLayout layout = SkyLayout::Procedural;
    char      equirectPath[256] = "";
    char      facePaths[6][256] = {};
    char      mergedCubePath[256] = "";
    std::vector<std::string>                recentEquirect;
    std::vector<std::array<std::string, 6>> recentCubeFaces;
    std::vector<std::string>                recentMerged;
    std::string lastError;
};

} // namespace bhr
