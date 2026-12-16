// The Sky group: the sky source's layout, its file rows and recent files, the load error.
// A load is a command (App/Ui/UiCommands.h): the application rebuilds the cubemap after the GUI.

#include "App/Ui/Panels.h"
#include "App/AppUtil.h"
#include "App/Ui/SkyUi.h"
#include "App/Ui/UiCommands.h"
#include "Utils/Format.h"

#include <imgui.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace bhr {

namespace {
std::string OpenImageFileDialog() { return FileDialog("Images", "png,jpg,jpeg,hdr,exr"); }

// A single-file sky source: path field, Browse (loads at once), Load, and the recent list.
// Returns the path to load ("" when nothing was picked).
std::string DrawSkyFileRow(char* buf, size_t bufSize, const std::vector<std::string>& recent, const char* hint)
{
    std::string pick;   // loaded after the widgets: a load reorders `recent`
    ImGui::InputText("Path", buf, bufSize);
    ImGui::SameLine();
    if (ImGui::Button("Browse..."))
        pick = OpenImageFileDialog();
    ImGui::TextDisabled("%s", hint);

    if (ImGui::Button("Load") && buf[0] != '\0')
        pick = buf;

    if (!recent.empty())
    {
        ImGui::SameLine();
        if (ImGui::BeginCombo("##Recent", "Recent..."))
        {
            for (const auto& p : recent)
                if (ImGui::Selectable(p.c_str()))
                    pick = p;
            ImGui::EndCombo();
        }
    }
    if (!pick.empty())
        FormatTo(buf, bufSize, "{}", pick);
    return pick;
}
} // namespace

void DrawSkyPanel(SkyUIState& sky, UiCommands& cmds)
{
    const char* layouts[] = {"Generated (physical stars)", "Equirectangular", "6-Face Cubemap", "Merged Cubemap"};
    int layoutIdx = static_cast<int>(sky.layout);
    if (ImGui::Combo("Layout", &layoutIdx, layouts, IM_ARRAYSIZE(layouts)))
        sky.layout = static_cast<SkyLayout>(layoutIdx);

    if (sky.layout == SkyLayout::Procedural)
    {
        ImGui::TextWrapped("The physical starfield, generated as you go: no file needed.");
    }
    else if (sky.layout == SkyLayout::Equirectangular)
    {
        std::string pick = DrawSkyFileRow(sky.equirectPath, sizeof(sky.equirectPath), sky.recentEquirect,
                                          "hdr / jpg / png / exr");
        if (!pick.empty())
            cmds.Push(cmd::ReloadSkyEquirect{std::move(pick)});
    }
    else if (sky.layout == SkyLayout::CubeFaces)
    {
        static const char* kFaceLabels[6] = {
            "+X (right)", "-X (left)", "+Y (up)", "-Y (down)", "+Z (front)", "-Z (back)"
        };
        for (int i = 0; i < 6; i++)
        {
            ImGui::InputText(kFaceLabels[i], sky.facePaths[i], sizeof(sky.facePaths[i]));
            ImGui::SameLine();
            ImGui::PushID(i);
            if (ImGui::Button("..."))
            {
                std::string f = OpenImageFileDialog();
                if (!f.empty())
                    std::strncpy(sky.facePaths[i], f.c_str(), sizeof(sky.facePaths[i]) - 1);
            }
            ImGui::PopID();
        }

        if (ImGui::Button("Load"))
        {
            std::array<std::string, 6> paths;
            bool allFilled = true;
            for (int i = 0; i < 6; i++)
            {
                paths[i] = sky.facePaths[i];
                if (paths[i].empty())
                    allFilled = false;
            }
            if (allFilled)
                cmds.Push(cmd::ReloadSkyCubeFaces{std::move(paths)});
            else
                sky.lastError = "All 6 face paths must be filled in.";
        }

        if (!sky.recentCubeFaces.empty())
        {
            ImGui::SameLine();
            if (ImGui::BeginCombo("##RecentCubeFaces", "Recent..."))
            {
                for (size_t s = 0; s < sky.recentCubeFaces.size(); s++)
                {
                    const std::string label = "Set " + std::to_string(s + 1) + ": " + sky.recentCubeFaces[s][0];
                    if (ImGui::Selectable(label.c_str()))
                    {
                        for (int i = 0; i < 6; i++)
                            std::strncpy(sky.facePaths[i], sky.recentCubeFaces[s][i].c_str(),
                                        sizeof(sky.facePaths[i]) - 1);
                        cmds.Push(cmd::ReloadSkyCubeFaces{sky.recentCubeFaces[s]});
                    }
                }
                ImGui::EndCombo();
            }
        }
    }
    else // SkyLayout::MergedCube
    {
        std::string pick = DrawSkyFileRow(sky.mergedCubePath, sizeof(sky.mergedCubePath), sky.recentMerged,
                                          "single image; layout auto-detected: cross 4:3 / 3:4, strip 6:1 / 1:6, grid 3:2 / 2:3");
        if (!pick.empty())
            cmds.Push(cmd::ReloadSkyMergedCube{std::move(pick)});
    }

    if (!sky.lastError.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.35f, 0.35f, 1.0f));
        ImGui::TextWrapped("Load failed: %s", sky.lastError.c_str());
        ImGui::PopStyleColor();
    }
}

} // namespace bhr
