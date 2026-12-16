// Timeline transport and its two views: the small playback strip shown while a timeline
// plays, and the timeline dock along the bottom while the menu is open.

#include "App/Ui/PlaybackStrip.h"
#include "App/State/JobRunner.h"
#include "App/State/PostState.h"
#include "App/State/TimelinePlayer.h"
#include "App/Timeline.h"
#include "App/Ui/Panels.h"
#include "App/Ui/UiCommands.h"
#include "App/Ui/UiHelpers.h"
#include "App/Ui/UiState.h"
#include "App/Ui/UiView.h"
#include "PostProcessCore/PostSettingsJson.h"
#include "UI/UiKit.h"

#include <imgui.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace bhr {

// ---- Playback strip (layout A, small): only while a timeline plays -------------------
// Geometry in App/PlaybackStrip (tested for size); this only paints it.
void DrawPlaybackOverlay(const UiView& v, const HudState& hud, const Timeline& timeline, const TimelinePlayer& player)
{
    const auto [o, d, sc, fonts, h] = BeginHud();
    ImDrawList* dl = h.dl;

    // Telemetry at the playhead: speed and tidal g when the timeline carries them, the
    // altitude above the horizon always.
    struct Cell { std::string value, label; };
    std::vector<Cell> cells;
    auto upper = [](std::string s) { for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c))); return s; };
    char buf[48];
    const TimelineTelemetry* tm = v.telemetry;
    if (tm && std::isfinite(tm->speedLocal))
    {
        const units::Value vs = HudSpeed(hud.speedUnit, tm->speedLocal);
        units::Format(buf, sizeof(buf), vs.v);
        cells.push_back({buf, upper(std::string("SPEED ") + vs.unit)});
    }
    {
        const units::Value va = HudDist(v, hud.distUnit, v.altOverM);
        units::Format(buf, sizeof(buf), va.v);
        // "M" is the hole's GM/c^2, "m" the metre: spelled out, as on the cockpit tapes.
        cells.push_back({buf, std::strcmp(va.unit, "M") == 0   ? std::string("ALT M")
                              : std::strcmp(va.unit, "m") == 0 ? std::string("ALT METRES")
                                                               : upper(std::string("ALT ") + va.unit)});
    }
    if (tm && std::isfinite(tm->tidal_g))
    {
        std::snprintf(buf, sizeof(buf), "%.3g", tm->tidal_g);
        cells.push_back({buf, "TIDAL G"});
    }

    playback::StripInput in;
    in.viewX = o.x;
    in.viewY = o.y;
    in.viewW = d.x;
    in.viewH = d.y;
    in.scale = sc;
    in.duration = timeline.Duration();
    in.playhead = player.playhead;
    for (const TimelineKey& k : timeline.keys)
    {
        in.keyTimes.push_back(k.t);
        in.keyNames.push_back(upper(k.name));
    }
    in.cells = static_cast<int>(cells.size());
    in.textWidth = [&](const std::string& t, float size) {
        return SpacedText(nullptr, fonts.title, size, ImVec2(0, 0), 0, t.c_str(), size * 0.18f);
    };
    const playback::StripLayout L = playback::LayoutStrip(in);

    const ImU32 cLine = IM_COL32(255, 255, 255, 60), cKey = IM_COL32(255, 255, 255, 190);
    const ImU32 cDim = ui::DisplayU32(0.66f, 0.70f, 0.76f, 0.85f), cText = ui::DisplayU32(0.92f, 0.94f, 0.97f, 0.95f);
    const ImU32 cAccent = ImGui::GetColorU32(ui::Accent());
    dl->AddLine(ImVec2(L.lineX0, L.lineY), ImVec2(L.lineX1, L.lineY), cLine, L.lineThickness);
    // The part already played, in the accent colour.
    dl->AddLine(ImVec2(L.lineX0, L.lineY), ImVec2(L.headX, L.lineY), (cAccent & 0x00FFFFFFu) | (140u << 24), L.lineThickness);
    for (float x : L.keyX)
        dl->AddCircleFilled(ImVec2(x, L.lineY), L.keyRadius, cKey, 8);
    for (const playback::StripLabel& lab : L.labels)
        SpacedText(dl, fonts.title, L.labelSize, ImVec2(lab.x, lab.y), lab.passed ? cDim : cText,
                   in.keyNames[lab.key].c_str(), L.labelSize * 0.18f);
    dl->AddCircleFilled(ImVec2(L.headX, L.lineY), L.headRadius, cAccent, 12);
    h.Text(fonts.title, L.tplusSize, ImVec2(L.headX, L.tplusY), cText, playback::FormatTPlus(player.playhead).c_str(), 2);

    for (size_t i = 0; i < cells.size() && i < L.cellX.size(); ++i)
    {
        h.Text(fonts.title, L.valueSize, ImVec2(L.cellX[i], L.valueY), cText, cells[i].value.c_str(), 2);
        SpacedTextCentered(dl, fonts.title, L.captionSize, ImVec2(L.cellX[i], L.captionY), cDim, cells[i].label.c_str(),
                           L.captionSize * 0.18f);
    }
}

// ---- Timeline dock (layout C): transport and a scrubber along the bottom ---------------
void DrawTimelineDock(const UiView& v, const SidePanelState& panel, const Timeline& timeline, TimelinePlayer& player,
                      UiCommands& cmds)
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ui::Scale();
    const float barH = StatusBarHeight();
    const float dockH = std::round(78.0f * sc);
    const float w = vp->Size.x - panel.widthPx;
    if (w < 260.0f * sc)
        return;
    ui::BeginDocked("##timelinedock", ImVec2(vp->Pos.x, vp->Pos.y + vp->Size.y - barH - dockH), ImVec2(w, dockH),
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    const bool empty = timeline.Empty();
    const bool locked = v.renderLocked;
    const double dur = timeline.Duration();

    ImGui::BeginDisabled(empty || player.recording || locked);
    if (ImGui::Button(player.playing ? "Pause" : "Play", ImVec2(64.0f * sc, 0)))
        TogglePlay(player, timeline.Duration());
    ImGui::SameLine();
    if (ImGui::Button("Stop"))
        (void)cmds.Push(cmd::StopPlayback{});
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(player.recording || v.jobActive);
    if (ImGui::Button("Add key"))
        (void)cmds.Push(cmd::AddKey{player.playhead});
    ImGui::SetItemTooltip("Stores the current view and settings as a key at the playhead.");
    ImGui::SameLine();
    if (ImGui::Button("Append key"))
    {
        const double t = empty ? 0.0 : dur + player.keySpacing;
        (void)cmds.Push(cmd::AddKey{t, /*movePlayhead=*/true});
    }
    ImGui::SetItemTooltip("Adds a key after the last one (spacing is set in the Timeline group).");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Checkbox("Loop", &player.loop);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    {
        const int pm = static_cast<int>(player.playhead) / 60, dm = static_cast<int>(dur) / 60;
        ui::Readout("%02d:%05.2f / %02d:%05.2f   %zu keys   %.0f fps%s", pm, player.playhead - pm * 60.0, dm, dur - dm * 60.0,
                    timeline.keys.size(), timeline.fps, player.recording ? "   RECORDING" : "");
    }

    // Scrubber: click or drag to move the playhead; the ticks are the keys.
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float tw = ImGui::GetContentRegionAvail().x, th = 24.0f * sc;
    ImGui::InvisibleButton("##scrub", ImVec2(tw, th));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + tw, p0.y + th), IM_COL32(255, 255, 255, 12), 3.0f * sc);
    if (empty)
        dl->AddText(ImVec2(p0.x + 8.0f * sc, p0.y + (th - ImGui::GetFontSize()) * 0.5f), ImGui::GetColorU32(ui::Dim()),
                    "No keys yet. Add key stores the current view.");
    else
    {
        const double span = std::max(dur, 1e-6);
        if (ImGui::IsItemActive() && !locked && !player.recording)
        {
            (void)cmds.Push(cmd::SeekTimeline{std::clamp(static_cast<double>((ImGui::GetIO().MousePos.x - p0.x) / tw), 0.0, 1.0) * span});
        }
        for (const TimelineKey& k : timeline.keys)
        {
            const float x = p0.x + tw * static_cast<float>(k.t / span);
            dl->AddRectFilled(ImVec2(x - sc, p0.y + 5.0f * sc), ImVec2(x + sc, p0.y + th - 5.0f * sc), IM_COL32(255, 255, 255, 150));
        }
        const float px = p0.x + tw * static_cast<float>(std::clamp(player.playhead / span, 0.0, 1.0));
        const ImU32 acc = ImGui::GetColorU32(ui::Accent());
        dl->AddLine(ImVec2(px, p0.y), ImVec2(px, p0.y + th), acc, std::max(1.5f, 1.5f * sc));
        dl->AddTriangleFilled(ImVec2(px - 5.0f * sc, p0.y - 1.0f), ImVec2(px + 5.0f * sc, p0.y - 1.0f), ImVec2(px, p0.y + 6.0f * sc), acc);
    }
    ImGui::End();
}

void DrawTimelinePanel(const UiView& v, Timeline& timeline, TimelinePlayer& player, TimelineUiState& tui, PostState& post,
                       const ModeState& mode, JobRunner& jobs, const BlackHoleParams& body, UiCommands& cmds)
{
    const bool busy = v.jobActive;
    ImGui::BeginDisabled(busy);

    ui::Readout("Keys: %zu   duration %.2f s   %d frames @ %.0f fps",
                timeline.keys.size(), timeline.Duration(), timeline.FrameCount(), timeline.fps);

    // ---- Capture -----------------------------------------------------------
    ImGui::SeparatorText("Keys");
    ImGui::BeginDisabled(player.recording);
    if (ImGui::Button("Add key at playhead"))
        (void)cmds.Push(cmd::AddKey{player.playhead});
    ImGui::SameLine();
    if (ImGui::Button("Append key"))
    {
        const double t = timeline.Empty() ? 0.0 : timeline.Duration() + player.keySpacing;
        (void)cmds.Push(cmd::AddKey{t, /*movePlayhead=*/true});
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0f);
    float spacing = static_cast<float>(player.keySpacing);
    if (ImGui::DragFloat("spacing (s)", &spacing, 0.05f, 0.05f, 60.0f, "%.2f"))
        player.keySpacing = std::max(0.05, static_cast<double>(spacing));
    ImGui::EndDisabled();

    // Record: drop a key every interval while flying the camera.
    if (!player.recording)
    {
        ImGui::BeginDisabled(v.renderLocked);
        if (ImGui::Button("Record"))
        {
            player.recording     = true;
            player.playing       = false;
            player.recordStart   = v.elapsed;
            player.recordOffset  = timeline.Empty() ? 0.0 : timeline.Duration() + player.recordInterval;
            player.recordLastKey = -1e9;
        }
        ImGui::EndDisabled();
    }
    else
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.15f, 0.15f, 1.0f));
        if (ImGui::Button("Stop recording"))
        {
            (void)cmds.Push(cmd::AddKey{player.playhead});   // end exactly where the camera stopped
            player.recording = false;
        }
        ImGui::PopStyleColor();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0f);
    float interval = static_cast<float>(player.recordInterval);
    if (ImGui::DragFloat("key every (s)", &interval, 0.01f, 0.05f, 5.0f, "%.2f"))
        player.recordInterval = std::max(0.05, static_cast<double>(interval));

    // ---- Playback ----------------------------------------------------------
    ImGui::SeparatorText("Playback");
    ImGui::BeginDisabled(timeline.Empty() || player.recording || v.renderLocked);
    float ph = static_cast<float>(player.playhead);
    if (ImGui::SliderFloat("Playhead (s)", &ph, 0.0f, static_cast<float>(std::max(timeline.Duration(), 1e-3)), "%.2f"))
        (void)cmds.Push(cmd::SeekTimeline{ph});
    if (ImGui::Button(player.playing ? "Pause" : "Play"))
        TogglePlay(player, timeline.Duration());
    ImGui::SameLine();
    if (ImGui::Button("Stop"))
        (void)cmds.Push(cmd::StopPlayback{});
    ImGui::SameLine();
    ImGui::Checkbox("Loop", &player.loop);
    ImGui::EndDisabled();

    float fps = static_cast<float>(timeline.fps);
    if (ImGui::DragFloat("FPS", &fps, 0.5f, 1.0f, 240.0f, "%.1f"))
        timeline.fps = std::clamp(static_cast<double>(fps), 1.0, 240.0);
    ImGui::Checkbox("Smooth (spline)", &timeline.smooth);
    ImGui::SameLine();
    bool cameraOnly = !timeline.animateParams;
    if (ImGui::Checkbox("Camera only", &cameraOnly))
        timeline.animateParams = !cameraOnly;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Off: the black-hole / disk / object parameters stored in the keys are animated too.\n"
                          "On: only position, look direction and field of view; the current parameters are used.");

    // ---- Key table ---------------------------------------------------------
    int removeIdx = -1, gotoIdx = -1, updateIdx = -1;
    bool resort = false;
    if (!timeline.keys.empty()
        && ImGui::BeginTable("##keys", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                             ImVec2(0.0f, std::min(240.0f, 26.0f * (1.0f + static_cast<float>(timeline.keys.size()))))))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 24.0f);
        ImGui::TableSetupColumn("t (s)", ImGuiTableColumnFlags_WidthFixed, 70.0f);
        ImGui::TableSetupColumn("event");
        ImGui::TableSetupColumn("position");
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < timeline.keys.size(); ++i)
        {
            TimelineKey& k = timeline.keys[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ui::Readout("%zu", i);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-1.0f);
            float kt = static_cast<float>(k.t);
            if (ImGui::DragFloat("##t", &kt, 0.01f, 0.0f, 1e5f, "%.2f"))
                k.t = std::max(0.0, static_cast<double>(kt));
            if (ImGui::IsItemDeactivatedAfterEdit()) resort = true;
            ImGui::TableNextColumn();
            {
                char name[64];
                std::snprintf(name, sizeof(name), "%s", k.name.c_str());
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::InputTextWithHint("##name", "name", name, sizeof(name)))
                    k.name = name;
                ImGui::SetItemTooltip("Event name, shown on the playback strip while the timeline plays.");
            }
            ImGui::TableNextColumn(); ui::Readout("%.1f %.1f %.1f", k.pos.x, k.pos.y, k.pos.z);
            ImGui::SetItemTooltip("yaw %.1f, pitch %.1f deg", glm::degrees(k.yaw), glm::degrees(k.pitch));
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(v.renderLocked);
            if (ImGui::SmallButton("Go")) gotoIdx = static_cast<int>(i);
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::SmallButton("Set")) updateIdx = static_cast<int>(i);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Replace this key with the current view and parameters");
            ImGui::SameLine();
            if (ImGui::SmallButton("X")) removeIdx = static_cast<int>(i);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (gotoIdx >= 0)
        (void)cmds.Push(cmd::SeekTimeline{timeline.keys[static_cast<size_t>(gotoIdx)].t});
    if (updateIdx >= 0)
        (void)cmds.Push(cmd::SetKey{static_cast<size_t>(updateIdx)});   // keeps the key's time and event name
    if (removeIdx >= 0)
        timeline.RemoveKey(static_cast<size_t>(removeIdx));
    if (resort)
        timeline.SortKeys();
    if (!timeline.Empty() && ImGui::Button("Clear all keys"))
    {
        timeline.Clear();
        player.playhead = 0.0;
        player.playing  = false;
    }

    // ---- File --------------------------------------------------------------
    ImGui::SeparatorText("File");
    ImGui::InputText("Timeline file", tui.path.data(), tui.path.size());
    if (ImGui::Button("Save"))
    {
        std::string err;
        timeline.postJson = post::PostSettingsToJson(post.settings).dump();   // the grade goes with it
        tui.status = timeline.Save(tui.path.data(), err) ? std::string("Saved ") + tui.path.data()
                                                                : "Save failed: " + err;
    }
    ImGui::SameLine();
    if (ImGui::Button("Load"))
    {
        std::string err;
        if (timeline.Load(tui.path.data(), body, err))
        {
            tui.status = std::string("Loaded ") + tui.path.data();
            if (!timeline.postJson.empty())
            {   // the timeline carries its grade (effects, responses, events)
                post::PostSettingsFromJson(nlohmann::json::parse(timeline.postJson, nullptr, false), post.settings);
                post.dirty = true;
                tui.status += " (with its post grade)";
            }
            player.playhead = 0.0;
            player.playing  = false;
        }
        else
            tui.status = "Load failed: " + err;
    }
    if (!tui.status.empty())
        ImGui::TextWrapped("%s", tui.status.c_str());

    // ---- Sequence render -----------------------------------------------------
    ImGui::SeparatorText("Render sequence");
    ImGui::InputText("Output folder", tui.seqDir.data(), tui.seqDir.size());
    ImGui::InputText("File prefix", tui.seqName.data(), tui.seqName.size());
    ImGui::Checkbox("Skip frames that already exist (resume)", &tui.seqSkipExisting);
    ui::Readout("%d frames at %s quality -> %s/%s_00000.exr ...", timeline.FrameCount(),
                mode.fullQuality == FullQuality::Draft ? "draft" : "final", tui.seqDir.data(), tui.seqName.data());
    ImGui::BeginDisabled(timeline.Empty() || player.recording || v.vrActive);
    DrawJobSizeControl(jobs);
    if (ImGui::Button("Render sequence (background)"))
        (void)cmds.Push(cmd::StartSequenceJob{tui.seqDir.data(), tui.seqName.data(), false});
    ImGui::EndDisabled();

    ImGui::EndDisabled();
    if (busy)
        ImGui::TextDisabled("A render job is running.");
}

} // namespace bhr
