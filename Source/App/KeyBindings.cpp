#include "App/KeyBindings.h"

#include "UI/UiKit.h"
#include "Utils/Log.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>

namespace bhr {

using json = nlohmann::json;

namespace {
struct BindInfo { const char* id; const char* label; ImGuiKey def; };
const BindInfo kBinds[] = {
    {"Menu",        "Menu / back",                 ImGuiKey_Escape},
    {"RenderMode",  "Render mode",                 ImGuiKey_R},
    {"QuickRender", "Quick render of the view",    ImGuiKey_T},
    {"Screenshot",  "Screenshot (what is on screen)", ImGuiKey_F12},
    {"Lock",        "Lock camera and scene",       ImGuiKey_L},
    {"Cockpit",     "Cockpit overlay",             ImGuiKey_H},
    {"Graphs",      "Frame graphs",                ImGuiKey_F3},
    {"FreeFly",     "Camera: free-fly",            ImGuiKey_F},
    {"Orbit",       "Camera: orbit",               ImGuiKey_O},
    {"Forward",     "Fly forward",                 ImGuiKey_W},
    {"Back",        "Fly back",                    ImGuiKey_S},
    {"Left",        "Fly left",                    ImGuiKey_A},
    {"Right",       "Fly right",                   ImGuiKey_D},
    {"Up",          "Fly up",                      ImGuiKey_Space},
    {"Down",        "Fly down",                    ImGuiKey_LeftCtrl},
    {"RollLeft",    "Roll left",                   ImGuiKey_Q},
    {"RollRight",   "Roll right",                  ImGuiKey_E},
    {"Sprint",      "Extra speed (hold)",          ImGuiKey_LeftShift},
    {"Fullscreen",  "Toggle full screen",          ImGuiKey_F11},
    {"Flight",      "Flight mode (thrusters)",     ImGuiKey_G},
    {"Brake",       "Flight: brake (hold)",        ImGuiKey_X},
    {"Level",       "Level the horizon",           ImGuiKey_V},
    {"Stabilize",   "Flight: stabilised RCS on / off", ImGuiKey_Z},
    {"HudFrame",    "HUD reference: disk / hole",  ImGuiKey_B},
    {"Adjust",      "Adjustments panel",           ImGuiKey_Tab},
};
const char* const kKeybindFile = "user/keybinds.json";

bool BindableKey(ImGuiKey k)
{
    if (k >= ImGuiKey_MouseLeft && k <= ImGuiKey_MouseWheelY) return false;
    if (k >= ImGuiKey_ReservedForModCtrl && k <= ImGuiKey_ReservedForModSuper) return false;
    return true;
}
} // namespace

void KeyBindings::Load()
{
    static_assert(IM_ARRAYSIZE(kBinds) == static_cast<int>(Action::Count), "one BindInfo per Action");
    for (int i = 0; i < IM_ARRAYSIZE(kBinds); ++i)
        m_keys[i] = kBinds[i].def;
    try
    {
        std::ifstream in(kKeybindFile, std::ios::binary);
        if (!in) return;
        const json root = json::parse(in);
        for (int i = 0; i < IM_ARRAYSIZE(kBinds); ++i)
        {
            const auto it = root.find(kBinds[i].id);
            if (it == root.end() || !it->is_string()) continue;
            const std::string want = it->get<std::string>();
            for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k)
                if (BindableKey(static_cast<ImGuiKey>(k)) && want == ImGui::GetKeyName(static_cast<ImGuiKey>(k)))
                {
                    m_keys[i] = static_cast<ImGuiKey>(k);
                    break;
                }
        }
    }
    catch (const std::exception& e)
    {
        LOG_WARN("Key bindings file ignored: {}", e.what());
    }
}

void KeyBindings::Save() const
{
    try
    {
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(kKeybindFile).parent_path(), ec);
        json root = json::object();
        for (int i = 0; i < IM_ARRAYSIZE(kBinds); ++i)
            root[kBinds[i].id] = ImGui::GetKeyName(m_keys[i]);
        std::ofstream out(kKeybindFile, std::ios::binary | std::ios::trunc);
        out << root.dump(2) << "\n";
    }
    catch (const std::exception& e)
    {
        LOG_WARN("Could not write {}: {}", kKeybindFile, e.what());
    }
}

bool KeyBindings::DrawEditor()
{
    bool consumed = false;       // a key press went to the editor this frame
    const float sc = ui::Scale();
    ImGui::TextDisabled("Click a key, then press the new one. Escape cancels.");
    ImGui::Spacing();
    for (int i = 0; i < IM_ARRAYSIZE(kBinds); ++i)
    {
        ImGui::PushID(i);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(kBinds[i].label);
        ImGui::SameLine(250.0f * sc);
        const bool waiting = m_rebind == i;
        bool clash = false;
        for (int j = 0; j < IM_ARRAYSIZE(kBinds); ++j)
            clash = clash || (j != i && m_keys[j] == m_keys[i]);
        if (clash) ImGui::PushStyleColor(ImGuiCol_Text, ui::Warn());
        if (ImGui::Button(waiting ? "Press a key..." : ImGui::GetKeyName(m_keys[i]), ImVec2(150.0f * sc, 0)))
            m_rebind = waiting ? -1 : i;
        if (clash)
        {
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip("Another action uses this key too.");
        }
        ImGui::PopID();
    }
    if (m_rebind >= 0)
    {
        for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k)
        {
            const ImGuiKey key = static_cast<ImGuiKey>(k);
            if (!BindableKey(key) || !ImGui::IsKeyPressed(key, false))
                continue;
            // Escape cancels, except when binding the menu action itself.
            if (key != ImGuiKey_Escape || m_rebind == static_cast<int>(Action::Menu))
            {
                m_keys[m_rebind] = key;
                Save();
            }
            m_rebind = -1;
            consumed = true;        // this press was for the editor, not for the app
            break;
        }
    }
    ImGui::Spacing();
    if (ImGui::Button("Reset to defaults"))
    {
        for (int i = 0; i < IM_ARRAYSIZE(kBinds); ++i)
            m_keys[i] = kBinds[i].def;
        m_rebind = -1;
        Save();
    }
    return consumed;
}

std::string KeyBindings::Label(const char* text, Action a) const
{
    return std::string(text) + "  (" + ImGui::GetKeyName(Key(a)) + ")###" + text;
}

} // namespace bhr
