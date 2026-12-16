#include "App/Ui/VrPointerFeed.h"

#include <imgui.h>

#include <cfloat>

namespace bhr::ui {

void FeedVrPointer(VrMouseState& state, const vrpanel::HandOutput* owner, uint32_t panelW, uint32_t panelH,
                   bool drawCursor)
{
    ImGuiIO& io = ImGui::GetIO();
    if (owner && owner->onPanel && panelW != 0 && panelH != 0)
    {
        // The position first, so a press lands where the ray is.
        io.AddMousePosEvent(static_cast<float>(owner->pixel.x) * io.DisplaySize.x / static_cast<float>(panelW),
                            static_cast<float>(owner->pixel.y) * io.DisplaySize.y / static_cast<float>(panelH));
        if (owner->left != state.left)
            io.AddMouseButtonEvent(0, owner->left);
        if (owner->right != state.right)
            io.AddMouseButtonEvent(1, owner->right);
        if (owner->wheel != 0)
            io.AddMouseWheelEvent(0.0f, static_cast<float>(owner->wheel));
        state.present = true;
        state.left = owner->left;
        state.right = owner->right;
        io.MouseDrawCursor = drawCursor;
        return;
    }
    if (state.present)
    {
        // Never leave a button held, then take the pointer away.
        if (state.left)
            io.AddMouseButtonEvent(0, false);
        if (state.right)
            io.AddMouseButtonEvent(1, false);
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        state = {};
        io.MouseDrawCursor = false;
    }
}

} // namespace bhr::ui
