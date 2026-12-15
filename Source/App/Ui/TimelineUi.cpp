// Timeline transport and its two views: the small playback strip shown while a timeline
// plays, and the timeline dock along the bottom while the menu is open.

#include "App/Application.h"
#include "App/PlaybackStrip.h"
#include "App/Ui/UiHelpers.h"
#include "UI/UiKit.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace bhr {

// Timeline transport, shared by the Timeline group and the dock.
void Application::TogglePlayback()
{
    if (!m_playing && m_playhead >= m_timeline.Duration()) m_playhead = 0.0;
    m_playing = !m_playing;
}

void Application::StopPlayback()
{
    m_playing  = false;
    m_playhead = 0.0;
    ApplyTimelineSample(0.0);
}

void Application::SeekTimeline(double t)
{
    m_playhead = t;
    m_playing  = false;
    ApplyTimelineSample(t);
}

// ---- Playback strip (layout A, small): only while a timeline plays -------------------
// Geometry in App/PlaybackStrip (tested for size); this only paints it.
void Application::DrawPlaybackOverlay()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ui::Scale();
    const ui::Fonts& fonts = ui::GetFonts();
    const HudDraw h{ImGui::GetBackgroundDrawList(), sc};
    ImDrawList* dl = h.dl;

    // Telemetry at the playhead: speed and tidal g when the timeline carries them, the
    // altitude above the horizon always.
    struct Cell { std::string value, label; };
    std::vector<Cell> cells;
    auto upper = [](std::string s) { for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c))); return s; };
    char buf[48];
    const TimelineTelemetry* tm = CurrentTelemetry();
    if (tm && std::isfinite(tm->speedLocal))
    {
        const units::Value vs = HudSpeed(tm->speedLocal);
        units::Format(buf, sizeof(buf), vs.v);
        cells.push_back({buf, upper(std::string("SPEED ") + vs.unit)});
    }
    {
        double r, alt, lat;
        HudValues(r, alt, lat);
        const units::Value va = HudDist(alt);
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
    in.viewX = vp->Pos.x;
    in.viewY = vp->Pos.y;
    in.viewW = vp->Size.x;
    in.viewH = vp->Size.y;
    in.scale = sc;
    in.duration = m_timeline.Duration();
    in.playhead = m_playhead;
    for (const TimelineKey& k : m_timeline.keys)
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
    h.Text(fonts.title, L.tplusSize, ImVec2(L.headX, L.tplusY), cText, playback::FormatTPlus(m_playhead).c_str(), 2);

    for (size_t i = 0; i < cells.size() && i < L.cellX.size(); ++i)
    {
        h.Text(fonts.title, L.valueSize, ImVec2(L.cellX[i], L.valueY), cText, cells[i].value.c_str(), 2);
        const float lw = SpacedText(nullptr, fonts.title, L.captionSize, ImVec2(0, 0), 0, cells[i].label.c_str(), L.captionSize * 0.18f);
        SpacedText(dl, fonts.title, L.captionSize, ImVec2(L.cellX[i] - lw * 0.5f, L.captionY), cDim, cells[i].label.c_str(),
                   L.captionSize * 0.18f);
    }
}

// ---- Timeline dock (layout C): transport and a scrubber along the bottom ---------------
void Application::DrawTimelineDock()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float sc = ui::Scale();
    const float barH = StatusBarHeight();
    const float dockH = std::round(78.0f * sc);
    const float w = vp->Size.x - m_panelWidthPx;
    if (w < 260.0f * sc)
        return;
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x, vp->Pos.y + vp->Size.y - barH - dockH));
    ImGui::SetNextWindowSize(ImVec2(w, dockH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##timelinedock", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
                                            | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();

    const bool empty = m_timeline.Empty();
    const bool locked = RenderLocked();
    const double dur = m_timeline.Duration();

    ImGui::BeginDisabled(empty || m_recording || locked);
    if (ImGui::Button(m_playing ? "Pause" : "Play", ImVec2(64.0f * sc, 0)))
        TogglePlayback();
    ImGui::SameLine();
    if (ImGui::Button("Stop"))
        StopPlayback();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(m_recording || JobActive());
    if (ImGui::Button("Add key"))
        m_timeline.AddKey(CaptureKey(m_playhead));
    ImGui::SetItemTooltip("Stores the current view and settings as a key at the playhead.");
    ImGui::SameLine();
    if (ImGui::Button("Append key"))
    {
        const double t = empty ? 0.0 : dur + m_keySpacing;
        m_timeline.AddKey(CaptureKey(t));
        m_playhead = t;
    }
    ImGui::SetItemTooltip("Adds a key after the last one (spacing is set in the Timeline group).");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Checkbox("Loop", &m_loop);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    {
        const int pm = static_cast<int>(m_playhead) / 60, dm = static_cast<int>(dur) / 60;
        ui::Readout("%02d:%05.2f / %02d:%05.2f   %zu keys   %.0f fps%s", pm, m_playhead - pm * 60.0, dm, dur - dm * 60.0,
                    m_timeline.keys.size(), m_timeline.fps, m_recording ? "   RECORDING" : "");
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
        if (ImGui::IsItemActive() && !locked && !m_recording)
        {
            SeekTimeline(std::clamp(static_cast<double>((ImGui::GetIO().MousePos.x - p0.x) / tw), 0.0, 1.0) * span);
        }
        for (const TimelineKey& k : m_timeline.keys)
        {
            const float x = p0.x + tw * static_cast<float>(k.t / span);
            dl->AddRectFilled(ImVec2(x - sc, p0.y + 5.0f * sc), ImVec2(x + sc, p0.y + th - 5.0f * sc), IM_COL32(255, 255, 255, 150));
        }
        const float px = p0.x + tw * static_cast<float>(std::clamp(m_playhead / span, 0.0, 1.0));
        const ImU32 acc = ImGui::GetColorU32(ui::Accent());
        dl->AddLine(ImVec2(px, p0.y), ImVec2(px, p0.y + th), acc, std::max(1.5f, 1.5f * sc));
        dl->AddTriangleFilled(ImVec2(px - 5.0f * sc, p0.y - 1.0f), ImVec2(px + 5.0f * sc, p0.y - 1.0f), ImVec2(px, p0.y + 6.0f * sc), acc);
    }
    ImGui::End();
}

} // namespace bhr
