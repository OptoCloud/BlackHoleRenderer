#pragma once

#include <imgui.h>

namespace bhr {

// An image file shown by the GUI (the main-menu background).
struct GuiTexture
{
    ImTextureID id = 0;      // 0 = not loaded
    int         width = 0;
    int         height = 0;
};

} // namespace bhr
