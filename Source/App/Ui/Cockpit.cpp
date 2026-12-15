// Cockpit overlay (H): reticle, prograde markers, pitch ladder, altitude and speed tapes,
// heading strip.

#include "App/Application.h"
#include "App/Ui/UiHelpers.h"
#include "UI/UiKit.h"

#include <imgui.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace bhr {

// ---- Cockpit overlay (layout D, toggled with H) ---------------------------------------
// Altitude and speed tapes, a reticle with a pitch ladder whose zero line is the disk
// plane, and a heading strip. Sized small on purpose.
void Application::DrawCockpit()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 o = vp->Pos, d = vp->Size;
    const float sc = ui::Scale();
    const ui::Fonts& fonts = ui::GetFonts();
    const HudDraw h{ImGui::GetBackgroundDrawList(), sc};
    ImDrawList* dl = h.dl;
    const ImU32 cLine = IM_COL32(255, 255, 255, 170), cFaint = IM_COL32(255, 255, 255, 70);
    const ImU32 cText = ui::DisplayU32(0.90f, 0.92f, 0.95f, 0.95f), cDim = ui::DisplayU32(0.66f, 0.70f, 0.76f, 0.9f);
    const ImU32 cAccent = ImGui::GetColorU32(ui::Accent());
    const float fs = 11.0f * sc, cap = 9.5f * sc;
    const double deg = 180.0 / PI;
    char buf[64];
    double r, alt, lat;
    HudValues(r, alt, lat);

    const ImVec2 c(o.x + d.x * 0.5f, o.y + d.y * 0.5f);

    // In the headset the HUD is a head-locked cylinder (see SubmitVRPanel): angles map to pixels at
    // image width / the wrapped angle, and every marker is read against the head, not the rig.
    DVec3 hf, hr, hu;
    const bool vrHud = m_vr.IsActive() && VrHeadBasis(hf, hr, hu);
    const float vrPxPerRad = d.x / static_cast<float>(glm::radians(static_cast<double>(std::clamp(m_vrHudFovDeg, 40.0f, 160.0f))));

    // Reticle.
    const float g = 5.0f * sc, a = 16.0f * sc;
    dl->AddCircle(c, 2.5f * sc, cLine, 12, std::max(1.0f, sc));
    dl->AddLine(ImVec2(c.x - a, c.y), ImVec2(c.x - g, c.y), cLine, std::max(1.0f, sc));
    dl->AddLine(ImVec2(c.x + g, c.y), ImVec2(c.x + a, c.y), cLine, std::max(1.0f, sc));
    dl->AddLine(ImVec2(c.x, c.y - a), ImVec2(c.x, c.y - g), cLine, std::max(1.0f, sc));
    dl->AddLine(ImVec2(c.x, c.y + g), ImVec2(c.x, c.y + a), cLine, std::max(1.0f, sc));

    double attPitch, attRoll, attHdg;
    HudAttitude(attPitch, attRoll, attHdg);

    // Prograde / retrograde: where the ship is going, and the opposite, relative to the hole.
    if (m_flight.on && glm::dot(m_flight.mom, m_flight.mom) > 1e-12)
    {
        DVec3 bf, br, bu;
        if (!vrHud)
            m_camera.GetBasis(bf, br, bu);
        else
            VrHeadBasis(bf, br, bu);
        const DVec3 vd = glm::normalize(m_flight.mom);
        const float focal = d.y * 0.5f / static_cast<float>(std::tan(m_camera.GetFovY() * 0.5));
        const ImU32 cMark = ui::DisplayU32(0.78f, 0.96f, 0.30f, 0.95f);
        const float th = std::max(1.5f, 1.5f * sc), rad = 9.0f * sc, pad = 34.0f * sc;
        auto mark = [&](const DVec3& v, bool pro) {
            const double z = glm::dot(v, bf);
            ImVec2 p;
            if (vrHud)
            {
                // The HUD is a cylinder around the head: x is the azimuth, y the height on the cylinder.
                const double hz = std::sqrt(z * z + glm::dot(v, br) * glm::dot(v, br));
                p = ImVec2(c.x + static_cast<float>(std::atan2(glm::dot(v, br), z)) * vrPxPerRad,
                           c.y - static_cast<float>(hz > 1e-9 ? glm::dot(v, bu) / hz : 0.0) * vrPxPerRad);
            }
            else
            {
                if (z <= 1e-3) return;                          // behind the ship
                p = ImVec2(c.x + static_cast<float>(glm::dot(v, br) / z) * focal, c.y - static_cast<float>(glm::dot(v, bu) / z) * focal);
            }
            const bool off = p.x < o.x + pad || p.x > o.x + d.x - pad || p.y < o.y + pad || p.y > o.y + d.y - pad;
            p.x = std::clamp(p.x, o.x + pad, o.x + d.x - pad);
            p.y = std::clamp(p.y, o.y + pad, o.y + d.y - pad);
            const ImU32 col = off ? ui::DisplayU32(0.78f, 0.96f, 0.30f, 0.45f) : cMark;
            dl->AddCircle(p, rad, col, 24, th);
            dl->AddLine(ImVec2(p.x - rad, p.y), ImVec2(p.x - rad * 1.9f, p.y), col, th);
            dl->AddLine(ImVec2(p.x + rad, p.y), ImVec2(p.x + rad * 1.9f, p.y), col, th);
            dl->AddLine(ImVec2(p.x, p.y - rad), ImVec2(p.x, p.y - rad * 1.9f), col, th);
            if (pro)
                dl->AddCircleFilled(p, 1.8f * sc, col, 8);
            else
            {
                const float k = rad * 0.7071f;
                dl->AddLine(ImVec2(p.x - k, p.y - k), ImVec2(p.x + k, p.y + k), col, th);
                dl->AddLine(ImVec2(p.x - k, p.y + k), ImVec2(p.x + k, p.y - k), col, th);
            }
            h.Text(fonts.title, cap, ImVec2(p.x, p.y + rad + 4.0f * sc), col, pro ? "PROGRADE" : "RETROGRADE", 2);
        };
        mark(vd, true);
        mark(-vd, false);
    }

    // Pitch ladder. Pitch is measured from the chosen reference: the disk (equatorial)
    // plane, or the local horizon of the hole. It tilts with the roll in that reference.
    {
        const double pitch = attPitch, roll = attRoll;
        const float ppd = vrHud ? vrPxPerRad * static_cast<float>(PI / 180.0)
                                : d.y / static_cast<float>(std::max(m_camera.GetFovY() * deg, 1.0));   // pixels per degree
        const float cr = std::cos(static_cast<float>(-roll)), sr = std::sin(static_cast<float>(-roll));
        const float reach = d.y * 0.38f;
        for (int k = -9; k <= 9; ++k)
        {
            const float yoff = vrHud ? static_cast<float>(std::tan((pitch - k * 10.0) / deg)) * vrPxPerRad    // a cylinder
                                     : static_cast<float>(pitch - k * 10.0) * ppd;
            if (std::abs(yoff) > reach) continue;
            const bool zero = k == 0;
            const float half = (zero ? 90.0f : 34.0f) * sc, gap = (zero ? 26.0f : 14.0f) * sc;
            auto rot = [&](float x, float y) { return ImVec2(c.x + x * cr - y * sr, c.y + x * sr + y * cr); };
            const ImU32 col = zero ? cAccent : cFaint;
            dl->AddLine(rot(-half, yoff), rot(-gap, yoff), col, std::max(1.0f, sc));
            dl->AddLine(rot(gap, yoff), rot(half, yoff), col, std::max(1.0f, sc));
            if (zero)
                h.Text(fonts.title, cap, rot(half + 6.0f * sc, yoff - cap * 0.5f), cAccent, m_flight.hudFrame ? "HORIZON" : "DISK PLANE");
            else
            {
                std::snprintf(buf, sizeof(buf), "%+d", k * 10);
                h.Text(fonts.mono, cap, rot(half + 5.0f * sc, yoff - cap * 0.5f), cDim, buf);
            }
        }
    }

    // Vertical tapes.
    const TimelineTelemetry* tm = CurrentTelemetry();
    const bool haveC = m_flight.on || (tm && std::isfinite(tm->speedLocal));
    const double speed = m_flight.on ? FlightSpeed() : haveC ? tm->speedLocal : m_camera.GetMoveSpeed();
    // nines: a speed tape near c. The scale is N = -log10(1 - v) (one major tick per extra 9:
    // 0.9, 0.99, 0.999, ...), so it keeps climbing and never reaches 1; eps = 1 - v, accurate.
    auto tape = [&](float x, bool right, double value, const char* label, bool nines = false, double eps = 1.0) {
        if (nines) value = -std::log10(std::max(eps, 1e-300));
        const float w = 50.0f * sc, th = d.y * 0.30f;
        const float y0 = c.y - th * 0.5f, y1 = c.y + th * 0.5f;
        const float x0 = right ? x - w : x, x1 = x0 + w;
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(0, 0, 0, 70));
        dl->AddLine(ImVec2(right ? x0 : x1, y0), ImVec2(right ? x0 : x1, y1), cFaint, std::max(1.0f, sc));
        const double step = nines ? 0.5 : NiceStep(std::max(std::abs(value), 1e-3) * 0.12);
        const double pxPerUnit = static_cast<double>(th) / (8.0 * step);
        const double first = std::floor((value - 4.0 * step) / step) * step;
        dl->PushClipRect(ImVec2(x0, y0), ImVec2(x1, y1), true);
        for (int i = 0; i <= 9; ++i)
        {
            const double v = first + i * step;
            const float y = c.y - static_cast<float>((v - value) * pxPerUnit);
            const float tx = right ? x0 : x1;
            dl->AddLine(ImVec2(tx, y), ImVec2(tx + (right ? 6.0f : -6.0f) * sc, y), cLine, std::max(1.0f, sc));
            if (nines)
            {
                // Label whole nines only: 0.9, 0.99, ... then 1-1e-k.
                const double k = std::round(v);
                if (std::abs(v - k) > 1e-6 || k < 1.0) continue;
                if (k <= 8.0)
                {
                    int q = 0;
                    buf[0] = '0'; buf[1] = '.';
                    for (; q < static_cast<int>(k); ++q) buf[2 + q] = '9';
                    buf[2 + q] = 0;
                }
                else
                    std::snprintf(buf, sizeof(buf), "1-1e-%d", static_cast<int>(k));
            }
            else
                std::snprintf(buf, sizeof(buf), "%.6g", std::abs(v) < step * 1e-6 ? 0.0 : v);
            h.Text(fonts.mono, cap, ImVec2(right ? x0 + 9.0f * sc : x1 - 9.0f * sc, y - cap * 0.5f), cDim, buf, right ? 0 : 1);
        }
        dl->PopClipRect();
        // Current value.
        const float bh = 18.0f * sc;
        dl->AddRectFilled(ImVec2(x0, c.y - bh * 0.5f), ImVec2(x1, c.y + bh * 0.5f), IM_COL32(0, 0, 0, 210));
        dl->AddRect(ImVec2(x0, c.y - bh * 0.5f), ImVec2(x1, c.y + bh * 0.5f), cAccent, 0.0f, 0, std::max(1.0f, sc));
        if (nines) units::FormatFractionOfC(buf, sizeof(buf), 1.0 - eps, eps);
        else       units::Format(buf, sizeof(buf), value);
        h.Text(fonts.title, 13.0f * sc, ImVec2((x0 + x1) * 0.5f, c.y - 7.0f * sc), cText, buf, 2);
        const float lw = SpacedText(nullptr, fonts.title, cap, ImVec2(0, 0), 0, label, cap * 0.2f);
        SpacedText(dl, fonts.title, cap, ImVec2((x0 + x1) * 0.5f - lw * 0.5f, y0 - cap - 5.0f * sc), cDim, label, cap * 0.2f);
    };
    const float inset = std::max(70.0f * sc, d.x * 0.16f);
    {
        // Labels carry the unit in capitals; "M" is the hole's GM/c^2, "m" the metre.
        auto label = [](char* out, size_t n, const char* prefix, const char* unit) {
            const bool geom = std::strcmp(unit, "M") == 0, metre = std::strcmp(unit, "m") == 0;
            char u[16];
            size_t i = 0;
            for (; unit[i] && i + 1 < sizeof(u); ++i) u[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(unit[i])));
            u[i] = 0;
            std::snprintf(out, n, "%s %s", prefix, geom ? "M" : metre ? "METRES" : u);
        };
        char la[32], ls[32];
        const units::Value va = HudDist(alt);
        label(la, sizeof(la), "ALT", va.unit);
        tape(o.x + inset, false, va.v, la);
        // Free-fly camera speed is world units per real second: a coordinate rate, shown in
        // the same units for scale (it is not a physical speed and can exceed c).
        const BlackHoleParams& bpU = m_blackHole.Params();
        const double inC = haveC ? speed
                                 : speed / bpU.mass * units::MetresPerM(bpU.bhLog10SolarMass) / units::kC;
        const units::Value vs = HudSpeed(inC);
        label(ls, sizeof(ls), haveC ? "SPEED" : "FLY", vs.unit);
        // Near c the c tape switches to the nines scale. eps = 1 - v from the flight model (exact
        // to the last nine) or from the timeline telemetry's speed.
        const double eps = m_flight.on ? m_flight.SpeedDeficit(m_camera, bpU) : 1.0 - inC;
        const bool nines = haveC && std::strcmp(vs.unit, "c") == 0 && eps < 0.1;
        tape(o.x + d.x - inset, true, vs.v, ls, nines, eps);
    }

    // Heading strip (camera yaw, degrees, 0..360).
    {
        const double hdg = attHdg;
        const float w = std::min(d.x * 0.24f, 320.0f * sc), sh = 18.0f * sc;
        const float y0 = c.y + d.y * 0.30f, x0 = c.x - w * 0.5f;
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + w, y0 + sh), IM_COL32(0, 0, 0, 70));
        const float ppd = w / 60.0f;                    // 60 degrees across the strip
        dl->PushClipRect(ImVec2(x0, y0 - 2.0f), ImVec2(x0 + w, y0 + sh), true);
        for (int t = -35; t <= 35; t += 5)
        {
            const double v = std::floor(hdg / 5.0) * 5.0 + t;
            const float x = c.x + static_cast<float>(v - hdg) * ppd;
            const bool major = (static_cast<int>(std::lround(v)) % 15) == 0;
            dl->AddLine(ImVec2(x, y0), ImVec2(x, y0 + (major ? 5.0f : 3.0f) * sc), cLine, std::max(1.0f, sc));
            if (major)
            {
                int lab = static_cast<int>(std::lround(v)) % 360;
                if (lab < 0) lab += 360;
                std::snprintf(buf, sizeof(buf), "%03d", lab);
                h.Text(fonts.mono, cap, ImVec2(x, y0 + 6.0f * sc), cDim, buf, 2);
            }
        }
        dl->PopClipRect();
        dl->AddTriangleFilled(ImVec2(c.x - 4.0f * sc, y0 - 6.0f * sc), ImVec2(c.x + 4.0f * sc, y0 - 6.0f * sc), ImVec2(c.x, y0 - 1.0f * sc), cAccent);
        std::snprintf(buf, sizeof(buf), "%05.1f", hdg);
        h.Text(fonts.title, fs + 1.0f * sc, ImVec2(c.x, y0 - 20.0f * sc), cText, buf, 2);
    }
}

} // namespace bhr
