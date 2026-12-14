#pragma once

// UI/PostEffectControls.h - the effect system's panel (plan P8): every post effect as a row
// (enable, max-strength slider, the strength this frame) with a compact response editor
// under it, the one-time events, and the drivers (where they come from, their values now,
// manual values for a still). Header-only like UI/BloomControls.h: ImGui + PostProcessCore;
// the caller links PostProcessBackend (PostEffects.cpp).

#include "PostProcessCore/PostEffects.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string_view>

namespace bhr::ui {

// Which response editors are open (a bit per effect). The panel keeps its own by default;
// tests pass one with every bit set to lay the whole panel out.
struct PostEffectsUiState
{
    uint32_t open = 0;
};

inline bool PostDriverCombo(const char* label, uint8_t& id)
{
    bool ch = false;
    if (ImGui::BeginCombo(label, post::PostDriverLabel(id)))
    {
        for (uint8_t d = 0; d < post::kPostDriverCount; ++d)
        {
            // Integrals of "one" and "time" mean little; peaks of them too. Keep the list short.
            const int base = d / post::kPostDriverKinds, kind = d % post::kPostDriverKinds;
            if (kind != 0 && (base == static_cast<int>(post::PostDriverBase::One) || base == static_cast<int>(post::PostDriverBase::Time)))
                continue;
            if (ImGui::Selectable(post::PostDriverLabel(d), d == id)) { id = d; ch = true; }
        }
        ImGui::EndCombo();
    }
    return ch;
}

// One line describing a response ("radiation", "0.5 x thermal^2 > 0.1 + dose", ...).
inline void PostResponseSummary(const post::PostResponse& r, char* buf, size_t n)
{
    size_t at = 0;
    buf[0] = 0;
    const char* join = r.combine == post::PostCombine::Max ? " | " : r.combine == post::PostCombine::Product ? " * " : " + ";
    if (r.count == 0) { std::snprintf(buf, n, "off"); return; }
    for (int i = 0; i < r.count && i < post::kPostMaxTerms && at < n; ++i)
    {
        const post::PostResponseTerm& t = r.term[i];
        char w[24] = "", e[24] = "", th[24] = "";
        if (t.weight != 1.0f)    std::snprintf(w, sizeof(w), "%.3g x ", t.weight);
        if (t.exponent != 1.0f)  std::snprintf(e, sizeof(e), "^%.3g", t.exponent);
        if (t.threshold != 0.0f) std::snprintf(th, sizeof(th), " > %.3g", t.threshold);
        at += static_cast<size_t>(std::snprintf(buf + at, n - at, "%s%s%s%s%s", i ? join : "", w,
                                                post::PostDriverName(t.driver).c_str(), e, th));
    }
}

// The response editor of one effect. Returns true on change.
inline bool PostResponseEditor(post::PostResponse& r)
{
    bool ch = false;
    const float w = ImGui::GetContentRegionAvail().x;
    if (r.count > 1)
    {
        const char* modes[] = {"Sum", "Max", "Product (all needed)"};
        int m = static_cast<int>(r.combine);
        ImGui::SetNextItemWidth(w * 0.5f);
        if (ImGui::Combo("Combine", &m, modes, 3)) { r.combine = static_cast<post::PostCombine>(m); ch = true; }
    }
    int remove = -1;
    for (int i = 0; i < r.count && i < post::kPostMaxTerms; ++i)
    {
        post::PostResponseTerm& t = r.term[i];
        ImGui::PushID(i);
        ImGui::SetNextItemWidth(w * 0.62f);
        ch |= PostDriverCombo("##driver", t.driver);
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) remove = i;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this term");
        const float third = (w - 2.0f * ImGui::GetStyle().ItemInnerSpacing.x) / 3.0f;
        ImGui::SetNextItemWidth(third);
        ch |= ImGui::DragFloat("##w", &t.weight, 0.01f, -10.0f, 10.0f, "gain %.2f");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Gain (negative: the effect weakens as the driver grows)");
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::SetNextItemWidth(third);
        ch |= ImGui::DragFloat("##t", &t.threshold, 0.005f, -10.0f, 100.0f, "thr %.2f");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Threshold: the term is gain x max(driver - threshold, 0)^exponent");
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::SetNextItemWidth(third);
        if (ImGui::DragFloat("##e", &t.exponent, 0.01f, 0.05f, 8.0f, "exp %.2f")) { t.exponent = std::clamp(t.exponent, 0.05f, 8.0f); ch = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Exponent: < 1 rises fast then flattens, > 1 holds back then rises");
        ImGui::PopID();
    }
    if (remove >= 0)
    {
        for (int i = remove; i + 1 < r.count; ++i) r.term[i] = r.term[i + 1];
        r.term[--r.count] = post::PostResponseTerm{};
        ch = true;
    }
    if (r.count < post::kPostMaxTerms)
    {
        if (ImGui::SmallButton("+ driver"))
        {
            r.term[r.count++] = post::PostResponseTerm{};
            ch = true;
        }
        ImGui::SameLine();
    }
    if (ImGui::SmallButton("Reset"))
    {
        r = post::PostResponse{};
        ch = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Constant: the effect at its max all the time");
    return ch;
}

// The VHS deck and tape (plan P6) under the "VHS tape" row: everything but the wear.
inline bool PostVhsControls(post::PostProcessSettings& s)
{
    using S = post::PostProcessSettings;
    bool ch = false;
    if (!ImGui::TreeNode("VHS deck and tape")) return false;
    const float w = ImGui::GetContentRegionAvail().x * 0.55f;
    auto tip = [](const char* t) { if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", t); };
    const char* formats[] = {"NTSC", "PAL"};
    int f = static_cast<int>(s.vhsFormat);
    ImGui::SetNextItemWidth(w);
    if (ImGui::Combo("Format", &f, formats, 2)) { s.vhsFormat = static_cast<S::VhsFormat>(f); ch = true; }
    tip("NTSC: 525 lines, 3.4 MHz sync tip FM, colour-under 629 kHz rotated by head.\n"
        "PAL: 625 lines, 3.8 MHz FM, 627 kHz colour-under; the TV averages chroma over two lines.");
    const char* speeds[] = {"SP", "LP", "EP / SLP"};
    int sp = static_cast<int>(s.vhsSpeed);
    ImGui::SetNextItemWidth(w);
    if (ImGui::Combo("Tape speed", &sp, speeds, 3)) { s.vhsSpeed = static_cast<S::VhsSpeed>(sp); ch = true; }
    tip("Slower speeds write narrower tracks: less signal, more noise and crosstalk.");
    ImGui::SetNextItemWidth(w);
    ch |= ImGui::SliderInt("Generations", &s.vhsGenerations, 1, 5);
    tip("1 = the original tape; each more is a dub of the playback, with its own decks and tape.");
    ImGui::SetNextItemWidth(w);
    ch |= ImGui::SliderFloat("Tracking", &s.vhsTracking, -1.0f, 1.0f, "%.2f pitch");
    tip("The tracking control: the playing head off the track centre, in track pitches.");
    ImGui::SetNextItemWidth(w);
    ch |= ImGui::SliderFloat("Tension skew", &s.vhsTension, 0.0f, 10.0f, "%.2f x");
    tip("Record / play tape tension mismatch: the top of the picture bends (flagging).");
    ImGui::SetNextItemWidth(w);
    ch |= ImGui::SliderFloat("Time base error", &s.vhsJitter, 0.0f, 10.0f, "%.2f x");
    tip("Drum and motor jitter of both decks: lines wobble sideways.");
    ImGui::SetNextItemWidth(w);
    ch |= ImGui::SliderFloat("Head switch", &s.vhsHeadSwitch, 0.0f, 20.0f, "%.1f lines");
    tip("Where the heads switch, lines before vertical sync; above ~4 the switch shows at the bottom.");
    ImGui::SetNextItemWidth(w);
    ch |= ImGui::SliderFloat("Sharpness", &s.vhsSharpness, 0.0f, 2.0f, "%.2f");
    tip("The playback detail enhancer (peaking with coring).");
    ImGui::SetNextItemWidth(w);
    ch |= ImGui::SliderFloat("Head clog", &s.vhsHeadClog, 0.0f, 1.0f, "%.2f");
    tip("Oxide on the second head: every other field goes noisy, then snow.");
    ImGui::SetNextItemWidth(w);
    ch |= ImGui::SliderFloat("Noise", &s.vhsNoise, 0.0f, 4.0f, "%.2f x");
    tip("Tape and head noise.");
    const char* displays[] = {"TV (H PLL)", "Line TBC"};
    int d = static_cast<int>(s.vhsDisplay);
    ImGui::SetNextItemWidth(w);
    if (ImGui::Combo("Display", &d, displays, 2)) { s.vhsDisplay = static_cast<S::VhsDisplay>(d); ch = true; }
    tip("TV: the set's flywheel follows the sync slowly (jitter and bends show). TBC: every line\n"
        "starts at its own sync (only what happens within a line remains).");
    int seed = static_cast<int>(s.vhsSeed);
    ImGui::SetNextItemWidth(w);
    if (ImGui::InputInt("Tape seed", &seed)) { s.vhsSeed = static_cast<uint32_t>(std::max(seed, 0)); ch = true; }
    ImGui::TreePop();
    return ch;
}

// Every effect, grouped. `now` (optional): this frame's drivers, for the live strength readout.
inline bool PostEffectsControls(post::PostProcessSettings& s, const post::PostFrameInput* now,
                                PostEffectsUiState* state = nullptr)
{
    static PostEffectsUiState own;
    PostEffectsUiState& st = state ? *state : own;
    bool ch = false;
    const char* groups[] = {"Optics", "Lens flare", "Film and sensor", "Camera failure", "Recording"};
    for (const char* g : groups)
    {
        ImGui::SeparatorText(g);
        if (std::string_view(g) == "Camera failure")
        {
            const char* styles[] = {"Classic", "Physical", "Camera"};
            int gs = static_cast<int>(s.glitchStyle);
            if (ImGui::Combo("Failure style", &gs, styles, 3))
            {
                s.glitchStyle = static_cast<post::PostProcessSettings::GlitchStyle>(gs);
                ch = true;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Camera: the classic look with causes inside the camera (tidal optics and cracks,\n"
                                  "heat banding, radiation upsets, dose damage). Physical: real sensor, link and codec\n"
                                  "failures. Classic: the original banding and dropouts.");
        }
        for (int e = 0; e < post::kPostEffectCount; ++e)
        {
            const post::PostEffect id = static_cast<post::PostEffect>(e);
            const post::PostEffectInfo& info = post::PostEffectInfoOf(id);
            if (std::string_view(info.group) != g) continue;
            ImGui::PushID(e);
            ch |= ImGui::Checkbox("##on", &post::PostEffectEnable(s, id));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", info.tip);
            ImGui::SameLine();
            float& mx = post::PostEffectMax(s, id);
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
            ch |= ImGui::SliderFloat(info.label, &mx, 0.0f, info.sliderMax, "%.3g",
                                     info.logSlider ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nSlider: the max strength; strength = max x response.", info.tip);
            post::PostResponse& r = s.fxResponse[e];
            char sum[160];
            PostResponseSummary(r, sum, sizeof(sum));
            const bool open = (st.open >> e) & 1u;
            ImGui::Indent();
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            char head[220];
            if (now)
                std::snprintf(head, sizeof(head), "%s %s  (now %.3g)###resp", open ? "-" : "+", sum,
                              post::PostEffectEnable(s, id) ? mx * std::max(post::EvalPostResponse(r, now->drivers), 0.0f) : 0.0f);
            else
                std::snprintf(head, sizeof(head), "%s %s###resp", open ? "-" : "+", sum);
            if (ImGui::Selectable(head, false, ImGuiSelectableFlags_None, ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
                st.open ^= 1u << e;
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Response to the drivers (click to edit)");
            if ((st.open >> e) & 1u)
                ch |= PostResponseEditor(r);
            ImGui::Unindent();
            ImGui::PopID();
        }
        if (std::string_view(g) == "Recording")
            ch |= PostVhsControls(s);
    }
    return ch;
}

// The one-time events (lens fracture). `now`: their state this frame.
inline bool PostEventsControls(post::PostProcessSettings& s, const post::PostFrameInput* now)
{
    bool ch = false;
    ImGui::SeparatorText("Events (one-time)");
    for (int k = 0; k < post::kPostEventCount; ++k)
    {
        post::PostEvent& ev = s.events[k];
        ImGui::PushID(k);
        ch |= ImGui::Checkbox(post::PostEventLabel(static_cast<post::PostEventKind>(k)), &ev.enable);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Fires once, at a time or when a driver first passes a threshold; what it did stays\n"
                              "(the cracks and the axis each formed under), whatever the drivers do after.");
        const float w = ImGui::GetContentRegionAvail().x;
        const char* trig[] = {"When a driver passes", "At a time"};
        int tr = static_cast<int>(ev.trigger);
        ImGui::SetNextItemWidth(w * 0.55f);
        if (ImGui::Combo("Trigger", &tr, trig, 2)) { ev.trigger = static_cast<post::PostTrigger>(tr); ch = true; }
        if (ev.trigger == post::PostTrigger::Time)
        {
            ImGui::SetNextItemWidth(w * 0.55f);
            ch |= ImGui::DragFloat("Time (s)", &ev.time, 0.05f, 0.0f, 3600.0f, "%.2f");
        }
        else
        {
            ImGui::SetNextItemWidth(w * 0.55f);
            ch |= PostDriverCombo("Driver", ev.driver);
            ImGui::SetNextItemWidth(w * 0.55f);
            ch |= ImGui::DragFloat("Threshold", &ev.threshold, 0.005f, 0.0f, 100.0f, "%.3f");
        }
        ImGui::SetNextItemWidth(w * 0.55f);
        ch |= PostDriverCombo("More cracks with", ev.severity);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("After it fired, further cracks open as this driver passes 0.96, 1.08 and 1.20.");
        ImGui::SetNextItemWidth(w * 0.55f);
        ch |= ImGui::SliderInt("Cracks at once", &ev.initial, 1, 4);
        if (now)
        {
            const post::PostEventState& es = now->events[k];
            if (es.fired)
                ImGui::TextDisabled("fired at frame %u (%.2f s): %d crack%s", es.frame, es.time, es.level, es.level == 1 ? "" : "s");
            else
                ImGui::TextDisabled("not fired yet");
        }
        ImGui::PopID();
    }
    return ch;
}

// The drivers: where they come from and their values now. `manual` is used when there is no
// timeline telemetry under the camera (or `useManual` is set). Returns true when the manual
// values or the source changed.
inline bool PostDriversControls(post::PostDriverSample& manual, bool& useManual, bool timelineHasTelemetry,
                                const post::PostFrameInput* now, post::PostDriverMapping& mapping)
{
    bool ch = false;
    ImGui::SeparatorText("Drivers");
    if (timelineHasTelemetry)
        ch |= ImGui::Checkbox("Manual drivers", &useManual);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ignore the timeline telemetry under the camera and use the values below.");
    else
        ImGui::TextDisabled("No timeline telemetry here: manual drivers.");
    if (!timelineHasTelemetry || useManual)
    {
        const post::PostDriverBase bases[] = {post::PostDriverBase::Radiation, post::PostDriverBase::Tidal,
                                              post::PostDriverBase::Thermal, post::PostDriverBase::GLoad,
                                              post::PostDriverBase::Speed, post::PostDriverBase::Thrust};
        for (post::PostDriverBase b : bases)
        {
            const uint8_t id = post::PostDriverId(b);
            float v = static_cast<float>(manual.v[static_cast<int>(b)]);
            if (ImGui::SliderFloat(post::PostDriverLabel(id), &v, 0.0f, b == post::PostDriverBase::Speed || b == post::PostDriverBase::Thrust ? 1.0f : 1.5f, "%.3f"))
            {
                manual.v[static_cast<int>(b)] = v;
                ch = true;
            }
        }
        ImGui::TextDisabled("Alone, peaks = the value, integrals = 8 s x the value.");
    }
    if (now && ImGui::TreeNode("Values this frame"))
    {
        if (ImGui::BeginTable("drv", 4, ImGuiTableFlags_SizingStretchProp))
        {
            ImGui::TableSetupColumn("Driver");
            ImGui::TableSetupColumn("Now");
            ImGui::TableSetupColumn("Peak");
            ImGui::TableSetupColumn("Integral");
            ImGui::TableHeadersRow();
            for (int b = 1; b < post::kPostDriverBases; ++b)
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(post::PostDriverLabel(static_cast<uint8_t>(b * post::kPostDriverKinds)));
                for (int k = 0; k < post::kPostDriverKinds; ++k)
                {
                    ImGui::TableNextColumn();
                    ImGui::Text("%.3f", now->drivers.v[b * post::kPostDriverKinds + k]);
                }
            }
            ImGui::EndTable();
        }
        ImGui::TextDisabled("frame %u, %.2f s, %s", now->drivers.frame, now->drivers.time,
                            now->drivers.sequence ? "history from the timeline" : "single frame (estimated history)");
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Telemetry mapping"))
    {
        auto range = [&](const char* label, double& lo, double& hi, double minV, double maxV) {
            float v[2] = {static_cast<float>(lo), static_cast<float>(hi)};
            if (ImGui::DragFloat2(label, v, 0.01f * static_cast<float>(hi - lo + 1.0), static_cast<float>(minV),
                                  static_cast<float>(maxV), "%.4g"))
            {
                lo = v[0]; hi = std::max(static_cast<double>(v[1]), lo * 1.0001 + 1e-9);
                ch = true;
            }
        };
        range("Flux W/m2 (log)", mapping.fluxLo, mapping.fluxHi, 1.0, 1e12);
        range("Tidal g (log)", mapping.tidalLo, mapping.tidalHi, 1e-6, 1e6);
        range("Temperature K", mapping.tempLo, mapping.tempHi, 0.0, 5000.0);
        range("G-load g (log)", mapping.gloadLo, mapping.gloadHi, 1e-3, 1e6);
        ImGui::TreePop();
    }
    return ch;
}

} // namespace bhr::ui
