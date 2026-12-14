// Offscreen GUI layout: the app's ImGui panels laid out in a context with no window and no
// renderer (the atlas is never uploaded), with the app's fonts and style, at real window
// sizes. Checks positions and sizes from ImGui's own item rectangles; nothing is drawn on
// the desktop.

#include "UI/PauseMenu.h"
#include "UI/PostEffectControls.h"
#include "UI/UiKit.h"

#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <string>
#include <vector>

using namespace bhr;

namespace {

// One ImGui context with the app's fonts and style at `scale`.
class OffscreenGui
{
public:
    OffscreenGui(float w, float h, float scale)
    {
        m_ctx = ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.DisplaySize = ImVec2(w, h);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;   // textures are requested, never uploaded
        ui::LoadFonts();
        ui::ApplyStyle(scale);
    }
    ~OffscreenGui() { ImGui::DestroyContext(m_ctx); }
    void Begin() { ImGui::NewFrame(); }
    void End() { ImGui::Render(); }

private:
    ImGuiContext* m_ctx = nullptr;
};

struct ItemBox { ImVec2 min, max; };

// The pause bar exactly as Application::BeginSidePanel places it (fully open), with the
// main list in it. Returns every item rectangle of the list and the window's scroll range.
struct PauseLayout
{
    ImVec2 winMin, winMax;
    float  scrollMaxY = 0.0f;
    std::vector<ItemBox> items;
    float  contentBottom = 0.0f;
};

PauseLayout LayOutPauseBar(float w, float h, float scale)
{
    OffscreenGui gui(w, h, scale);
    PauseLayout out;
    for (int frame = 0; frame < 3; ++frame)          // sizes settle after the first frame
    {
        gui.Begin();
        ImGuiViewport* vp = ImGui::GetMainViewport();
        const float bw = ui::SideBarWidth(true, vp->Size.x, scale);
        ImGui::SetNextWindowPos(vp->Pos);
        ImGui::SetNextWindowSize(ImVec2(bw, vp->Size.y - ui::StatusBarHeight(scale)));
        ImGui::Begin("##sidepanel", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
        out.items.clear();
        ImGuiWindow* win = ImGui::GetCurrentWindow();
        ui::PauseMenuView v;
        v.resume = "Resume  (Esc)";
        v.adjust = "Adjustments  (Tab)";
        v.render = "Render mode  (R)";
        ui::DrawPauseMenuMain(v);
        out.contentBottom = win->DC.CursorMaxPos.y;
        out.winMin = win->Pos;
        out.winMax = ImVec2(win->Pos.x + win->Size.x, win->Pos.y + win->Size.y);
        out.scrollMaxY = win->ScrollMax.y;
        out.items.push_back({ImGui::GetItemRectMin(), ImGui::GetItemRectMax()});   // the last item: Exit to desktop
        ImGui::End();
        gui.End();
    }
    return out;
}

} // namespace

// Save, Exit to main menu and Exit to desktop reachable with no scrolling at 1280x720,
// at the usual monitor scales, and still at small windows.
TEST(GuiLayout, PauseBarNeverScrolls)
{
    struct Case { float w, h, scale; };
    const Case cases[] = {
        {1280, 720, 1.0f}, {1280, 720, 1.25f}, {1280, 720, 1.5f}, {1280, 720, 2.0f},
        {1920, 1080, 1.0f}, {1920, 1080, 2.0f}, {1024, 600, 1.0f}, {960, 540, 1.25f},
    };
    for (const Case& c : cases)
    {
        const PauseLayout l = LayOutPauseBar(c.w, c.h, c.scale);
        SCOPED_TRACE(std::to_string(c.w) + "x" + std::to_string(c.h) + " @" + std::to_string(c.scale));
        EXPECT_EQ(l.scrollMaxY, 0.0f);
        // The last button (Exit to desktop) is inside the window, above the status bar.
        ASSERT_FALSE(l.items.empty());
        EXPECT_LE(l.items.back().max.y, l.winMax.y);
        EXPECT_LE(l.contentBottom, l.winMax.y);
        // On the left edge, at most 90 % of the width.
        EXPECT_EQ(l.winMin.x, 0.0f);
        EXPECT_LE(l.winMax.x, c.w * 0.9f + 0.5f);
    }
}

// At 1280x720 and scale 1 the buttons keep their full 36 px height: nothing is squeezed.
TEST(GuiLayout, PauseBarButtonsFullSizeAt720p)
{
    const PauseLayout l = LayOutPauseBar(1280, 720, 1.0f);
    ASSERT_FALSE(l.items.empty());
    EXPECT_NEAR(l.items.back().max.y - l.items.back().min.y, 36.0f, 0.5f);
}

TEST(GuiLayout, SideBarsLeftNarrowRightWide)
{
    EXPECT_FLOAT_EQ(ui::SideBarWidth(true, 1280, 1.0f), 320.0f);
    EXPECT_FLOAT_EQ(ui::SideBarWidth(false, 1280, 1.0f), 440.0f);
    EXPECT_FLOAT_EQ(ui::SideBarWidth(false, 400, 1.0f), 360.0f);    // 90 % of a narrow window
}

// P8: the effect system's panel (every effect with its response editor open, the events and
// the drivers) fits the Tab bar's width: nothing runs past the right edge.
TEST(GuiLayout, PostEffectsPanelFitsTheTabBar)
{
    struct Case { float w, h, scale; };
    const Case cases[] = {{1280, 720, 1.0f}, {1280, 720, 1.5f}, {1920, 1080, 1.0f}, {1920, 1080, 2.0f}};
    for (const Case& c : cases)
    {
        SCOPED_TRACE(std::to_string(c.w) + "x" + std::to_string(c.h) + " @" + std::to_string(c.scale));
        OffscreenGui gui(c.w, c.h, c.scale);
        post::PostProcessSettings s;
        s.fxResponse[static_cast<int>(post::PostEffect::Grain)].count = post::kPostMaxTerms;   // the widest editor
        post::PostDriverSample manual;
        bool useManual = true;
        ui::PostEffectsUiState st;
        st.open = ~0u;
        const post::PostFrameInput now = post::PostFrameAlone(manual, s);
        float maxX = 0.0f, right = 0.0f;
        for (int frame = 0; frame < 3; ++frame)
        {
            gui.Begin();
            ImGuiViewport* vp = ImGui::GetMainViewport();
            const float bw = ui::SideBarWidth(false, vp->Size.x, c.scale);
            ImGui::SetNextWindowPos(ImVec2(vp->Size.x - bw, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(bw, vp->Size.y));
            ImGui::Begin("##tabbar", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
            ui::PostEffectsControls(s, &now, &st);
            ui::PostEventsControls(s, &now);
            ImGui::SetNextItemOpen(true);
            ui::PostDriversControls(manual, useManual, true, &now, s.driverMapping);
            ImGuiWindow* win = ImGui::GetCurrentWindow();
            maxX  = win->DC.CursorMaxPos.x;
            right = win->WorkRect.Max.x;
            ImGui::End();
            gui.End();
        }
        EXPECT_LE(maxX, right + 0.5f);
    }
}