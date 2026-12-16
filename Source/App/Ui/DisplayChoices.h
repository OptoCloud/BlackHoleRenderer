#pragma once

// App/Ui/DisplayChoices.h - the window sizes the main menu offers (Options page); the
// application applies the chosen one when the menu is left.

#include <array>

namespace bhr {

struct DisplayChoice { const char* label; int w, h; };   // w = 0 keep, w < 0 borderless full screen

inline constexpr std::array<DisplayChoice, 7> kDisplays{{
    {"Keep current window", 0, 0},
    {"1280 x 720", 1280, 720},
    {"1600 x 900", 1600, 900},
    {"1920 x 1080", 1920, 1080},
    {"2560 x 1440", 2560, 1440},
    {"3840 x 2160", 3840, 2160},
    {"Borderless full screen", -1, -1},
}};

} // namespace bhr
