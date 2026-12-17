// Cockpit overlay (H): reticle, prograde markers, pitch ladder, altitude and speed tapes,
// heading strip.

#include "App/FlightModel.h"
#include "App/Timeline.h"
#include "App/Ui/Panels.h"
#include "App/Ui/UiState.h"
#include "App/Ui/UiView.h"
#include "App/Ui/UiHelpers.h"
#include "UI/UiKit.h"
#include "Utils/Format.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace bhr {

namespace {
units::Value FlightAltitude(const UiView& v,const HudState& hud,const FlightModel& flight)
{
    if (!flight.local.id || flight.hudFrame!=2) return HudDist(v,hud.distUnit,v.altOverM);
    const double alt=(glm::length(flight.local.radial)-flight.local.radius)/v.mass;
    if (hud.distUnit!=0) return HudDist(v,hud.distUnit,alt);
    const double metres=std::abs(alt*v.metresPerM);
    return units::ToDist(alt,v.metresPerM,metres<1000 ? units::Dist::Metre :
                         metres<.01*units::kAU ? units::Dist::Kilometre : units::Dist::AU);
}

// Markings are projected from the same instrument planes as the mesh.
// The eye is ship-local. Looking around the console cannot steer the ship.
void DrawCabin(const UiView& v, HudState& hud, const FlightModel& flight)
{
    const auto [o,d,sc,fonts,h] = BeginHud();
    auto* dl=h.dl;
    auto& pose=hud.cabin;
    const auto& c=flight.course;
    using Stage=StarCourse::Stage;
    const bool transit=c.Warping() && c.stage==Stage::Transit;
    const bool drive=transit || (c.Warping() && c.stage==Stage::Charge);
    const float load=float(std::clamp(c.power,0.,1.));
    const auto key=[](ImGuiKey k) { return ImGui::IsKeyDown(k) ? 1.f : 0.f; };
    const float phase=transit ? float(2*c.clock/c.duration) : -1.f;
    const Vec3 target(62*(key(ImGuiKey_Keypad6)-key(ImGuiKey_Keypad4)),
                      24*(key(ImGuiKey_Keypad2)-key(ImGuiKey_Keypad8)),
                      52*key(ImGuiKey_Keypad5));
    const Vec3 eye=glm::mix(Vec3(pose.eye),target,1-std::exp(-9.f*v.dt));
    pose.visible=true;
    pose.eye=Vec4(eye,phase);
    pose.controls=Vec4(float(v.flightSpeed),load,drive ? 0.f : load,drive ? load : 0.f);
    pose.light=Vec4(float(v.viewR.z)-.65f,float(-v.viewU.z)-.48f,-.7f,0.f);
    const auto point=[&](float x,float y,float z=730.f) {
        const auto q=pose.Project(x,y,z);
        return ImVec2(o.x+d.x*q.x,o.y+d.y*q.y);
    };
    const float unit=std::min(d.x/1600,d.y/900)*730/(730-eye.z);
    const auto gold=ui::DisplayU32(1.f,.62f,.22f);
    const auto mint=ui::DisplayU32(.49f,.96f,.61f);
    const auto dim=ui::DisplayU32(.29f,.55f,.36f);
    std::array<char,96> text{};
    for (bool speed : {true,false})
    {
        const float x=speed ? 548.f : 1052.f;
        for (int i=0;i<=50;++i)
        {
            const float angle=(i/50.f-.5f)*4.363323f;
            const auto radial=[&](float r) {
                return point(x+std::sin(angle)*r,785-std::cos(angle)*r,700);
            };
            const bool major=i%5==0;
            dl->AddLine(radial(90),radial(major ? 79.f : 85.f),gold,(major ? 2.f : 1.f)*unit);
            if (major)
            {
                auto pos=radial(65);
                pos.y-=7*unit;
                FormatTo(text,"{}",2*i);
                h.Text(fonts.mono,14*unit,pos,gold,text.data(),2);
            }
        }
        h.Text(fonts.title,12*unit,point(x,802,700),gold,
               speed ? "% c" : drive ? "DRIVE  %" : "THRUST  %",2);
        if (speed)
        {
            const auto value=HudSpeed(hud.speedUnit,v.flightSpeed);
            if (v.flightSpeedDeficit<.1 && std::strcmp(value.unit,"c")==0)
                units::FormatFractionOfC(text.data(),text.size(),v.flightSpeed,v.flightSpeedDeficit);
            else FormatTo(text,"{:.4g} {}",value.v,value.unit);
        }
        else FormatTo(text,"{:.0f}%",load*100);
        h.Text(fonts.mono,13*unit,point(x,838,700),gold,text.data(),2);
    }
    const auto center=point(800,778);
    const float radius=56*unit;
    const float cr=float(std::cos(v.attRollRad)), sr=float(std::sin(v.attRollRad));
    const auto rotate=[&](float x,float y) {
        return ImVec2(center.x+radius*(x*cr+y*sr),center.y+radius*(y*cr-x*sr));
    };
    dl->AddCircle(center,radius,dim,64,unit);
    for (int i=-9;i<=9;++i)
    {
        if (!i && flight.Inertial()) continue;
        const float y=float((v.attPitchDeg-10*i)/40.);
        if (std::abs(y)>=1) continue;
        const float w=std::min(std::sqrt(1-y*y),i==0 ? 1.f : i%2 ? .16f : .32f);
        dl->AddLine(rotate(-w,y),rotate(w,y),i==0 ? mint : dim,unit);
    }
    for (float side : {-1.f,1.f})
        dl->AddLine({center.x+side*7*unit,center.y},{center.x+side*27*unit,center.y},gold,2*unit);
    dl->AddCircleFilled(center,2*unit,gold,8);
    FormatTo(text,"{:03.0f}",v.attHeadingDeg);
    h.Text(fonts.mono,14*unit,point(876,723),mint,text.data(),2);
    h.Text(fonts.mono,12*unit,point(726,819),dim,flight.Inertial() ? "INR" : flight.Reference(),2);
    h.Text(fonts.mono,17*unit,point(800,863,740),gold,c.action,2);

    if (!c.Active() && v.flightSpeedDeficit>.01)
    {
        const auto alt=FlightAltitude(v,hud,flight);
        auto line=[&](float y,ImU32 color,const char* value) {
            h.Text(fonts.mono,15*unit,point(1227,y),color,value);
        };
        line(732,gold,flight.gravity ? "GRAVITY" : flight.assist ? "AUTO BRAKE" : "INERTIAL");
        FormatTo(text,"ALT   {:.4g} {}",alt.v,alt.unit);
        line(758,mint,text.data());
        FormatTo(text,"PIT {:+.1f}   ROLL {:+.1f}",v.attPitchDeg,v.attRollRad*180/PI);
        line(781,mint,text.data());
        const double m=glm::length(flight.mom);
        if (!flight.gravity && m>0)
        {
            const double range=m*m/((std::hypot(1.,m)+1)*flight.thrust);
            const auto dist=HudDist(v,hud.distUnit,range/v.mass);
            FormatTo(text,"BRAKE {:.3g} {} / {:.2f} s",dist.v,dist.unit,std::asinh(m)/(flight.thrust*flight.timeRate));
            line(811,gold,text.data());
        }
    }
}
} // namespace

// ---- Cockpit overlay (layout D, toggled with H) ---------------------------------------
// Altitude and speed tapes, a reticle with a pitch ladder whose zero line is the disk
// plane, and a heading strip. Sized small on purpose.
void DrawCockpit(const UiView& v, HudState& hud, const FlightModel& flight)
{
    if (!v.vrHud && hud.showCabin) DrawCabin(v, hud, flight);
    const auto [o, d, sc, fonts, h] = BeginHud();
    ImDrawList* dl = h.dl;
    const ImU32 cLine = ui::DisplayU32(.70f,.94f,1.f,.85f), cFaint = ui::DisplayU32(.45f,.81f,1.f,.42f);
    const ImU32 cText = ui::DisplayU32(0.90f, 0.92f, 0.95f, 0.95f), cDim = ui::DisplayU32(0.66f, 0.70f, 0.76f, 0.9f);
    const ImU32 cAccent = ui::DisplayU32(.39f,.91f,1.f,.95f);
    const float fs = 12.0f * sc, cap = 11.0f * sc;
    const double deg = 180.0 / PI;
    char buf[64];

    const ImVec2 c(o.x + d.x * 0.5f, o.y + d.y * 0.5f);

    // In the headset the HUD is a head-locked cylinder (see SubmitVRPanel): angles map to pixels at
    // image width / the wrapped angle, and every marker is read against the head, not the rig.
    const bool vrHud = v.vrHud;
    const float vrPxPerRad = d.x / static_cast<float>(glm::radians(static_cast<double>(std::clamp(v.vrHudFovDeg, 40.0f, 160.0f))));

    // Reticle.
    const float g = 5.0f * sc, a = (vrHud ? 16.f : 11.f) * sc;
    dl->AddCircle(c, 2.5f * sc, cLine, 12, std::max(1.0f, sc));
    dl->AddLine(ImVec2(c.x - a, c.y), ImVec2(c.x - g, c.y), cLine, std::max(1.0f, sc));
    dl->AddLine(ImVec2(c.x + g, c.y), ImVec2(c.x + a, c.y), cLine, std::max(1.0f, sc));
    dl->AddLine(ImVec2(c.x, c.y - a), ImVec2(c.x, c.y - g), cLine, std::max(1.0f, sc));
    dl->AddLine(ImVec2(c.x, c.y + g), ImVec2(c.x, c.y + a), cLine, std::max(1.0f, sc));

    const double attPitch = v.attPitchDeg, attRoll = v.attRollRad, attHdg = v.attHeadingDeg;

    // Prograde / retrograde: where the ship is going, and the opposite, relative to the hole.
    if (flight.on && glm::dot(flight.mom, flight.mom) > 1e-12)
    {
        const DVec3 bf = v.viewF, br = v.viewR, bu = v.viewU;   // the camera's, or the head's in VR
        const DVec3 vd = glm::normalize(flight.mom);
        const float focal = d.y * 0.5f / static_cast<float>(std::tan(v.fovYRad * 0.5));
        const ImU32 cMark = ui::DisplayU32(0.78f, 0.96f, 0.30f, 0.95f);
        const float th = std::max(1.5f, 1.5f * sc), rad = 9.0f * sc, pad = 34.0f * sc;
        auto mark = [&](const DVec3& dir, bool pro) {
            const double z = glm::dot(dir, bf);
            ImVec2 p;
            if (vrHud)
            {
                // The HUD is a cylinder around the head: x is the azimuth, y the height on the cylinder.
                const double hz = std::sqrt(z * z + glm::dot(dir, br) * glm::dot(dir, br));
                p = ImVec2(c.x + static_cast<float>(std::atan2(glm::dot(dir, br), z)) * vrPxPerRad,
                           c.y - static_cast<float>(hz > 1e-9 ? glm::dot(dir, bu) / hz : 0.0) * vrPxPerRad);
            }
            else
            {
                if (z <= 1e-3) return;                          // behind the ship
                p = ImVec2(c.x + static_cast<float>(glm::dot(dir, br) / z) * focal, c.y - static_cast<float>(glm::dot(dir, bu) / z) * focal);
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

    // Desktop flight puts telemetry on the physical instruments.
    if (!vrHud && hud.showCabin) return;
    if (!vrHud)
    {
        // Broken arcs leave an open sightline. Left is commanded engine
        // power, right is local speed as a fraction of light speed.
        const float radius=std::min(d.y*.114f,d.x*.09f);
        for (bool right : {false,true})
        {
            const float mid=right ? 0.f : float(PI);
            const float fraction=float(std::clamp(right ? v.flightSpeed : flight.course.power,0.,1.));
            auto arc=[&](float r,float start,float end,ImU32 col,float width) {
                dl->PathArcTo(c,r,mid+start,mid+end,48);
                dl->PathStroke(col,0,width);
            };
            arc(radius,-.91f,.91f,cFaint,sc);
            arc(radius+4*sc,-.60f,.60f,cFaint,sc);
            if (fraction>0)
            {
                const float end=.89f-1.78f*fraction;
                arc(radius,right ? end : -.89f,right ? .89f : -end,cAccent,2*sc);
            }
            for (int i=-4;i<=4;++i)
            {
                const float t=mid+.2f*i;
                const auto tick=[&](float r) {return ImVec2(c.x+r*std::cos(t),c.y+r*std::sin(t));};
                dl->AddLine(tick(radius+7*sc),tick(radius+(i ? 10 : 16)*sc),i ? cFaint : cLine,sc);
            }
        }
        std::array<char,80> mode{};
        FormatTo(mode,"{}   /   {}   {:.3g}%",flight.Reference(),flight.course.action,100*flight.course.power);
        h.Text(fonts.mono,12*sc,{c.x,c.y-d.y*.32f},cText,mode.data(),2);
        if (flight.adaptive && flight.throttleScale<.999 && !flight.course.Active())
        {
            FormatTo(mode,"FINE   {:.3g}%",100*flight.throttleScale);
            h.Text(fonts.mono,11*sc,{c.x,c.y-d.y*.32f+16*sc},cAccent,mode.data(),2);
        }
    }

    // Pitch ladder. Pitch is measured from the chosen reference: the disk (equatorial)
    // plane, or the local horizon of the hole. It tilts with the roll in that reference.
    {
        const double pitch = attPitch, roll = attRoll;
        const float ppd = vrHud ? vrPxPerRad * static_cast<float>(PI / 180.0)
                                : d.y / static_cast<float>(std::max(v.fovYRad * deg, 1.0));   // pixels per degree
        const float cr = std::cos(static_cast<float>(-roll)), sr = std::sin(static_cast<float>(-roll));
        const float reach = d.y * (vrHud ? .38f : .245f);
        for (int k = -9; k <= 9; ++k)
        {
            const float yoff = vrHud ? static_cast<float>(std::tan((pitch - k * 10.0) / deg)) * vrPxPerRad    // a cylinder
                                     : static_cast<float>(pitch - k * 10.0) * ppd;
            if (std::abs(yoff) > reach) continue;
            const bool zero = k == 0;
            if (zero && flight.Inertial()) continue;
            const float half = (zero ? 90.0f : 34.0f) * sc, gap = (zero ? 26.0f : 14.0f) * sc;
            auto rot = [&](float x, float y) { return ImVec2(c.x + x * cr - y * sr, c.y + x * sr + y * cr); };
            const ImU32 col = zero ? cAccent : cFaint;
            dl->AddLine(rot(-half, yoff), rot(-gap, yoff), col, std::max(1.0f, sc));
            dl->AddLine(rot(gap, yoff), rot(half, yoff), col, std::max(1.0f, sc));
            if (zero)
                h.Text(fonts.title, cap, rot(half + 6.0f * sc, yoff - cap * 0.5f), cAccent, flight.Reference());
            else
            {
                FormatTo(buf, "{:+}", k * 10);
                h.Text(fonts.mono, cap, rot(half + 5.0f * sc, yoff - cap * 0.5f), cDim, buf);
            }
        }
    }

    // Vertical tapes.
    const TimelineTelemetry* tm = v.telemetry;
    const bool haveC = flight.on || (tm && std::isfinite(tm->speedLocal));
    const double speed = flight.on ? v.flightSpeed : haveC ? tm->speedLocal : v.moveSpeed;
    // nines: a speed tape near c. The scale is N = -log10(1 - v) (one major tick per extra 9:
    // 0.9, 0.99, 0.999, ...), so it keeps climbing and never reaches 1; eps = 1 - v, accurate.
    auto tape = [&](float x, bool right, double value, const char* label, bool nines = false, double eps = 1.0, double floor = 1e-3) {
        if (nines) value = -std::log10(std::max(eps, 1e-300));
        const float w = 69.0f * sc, th = d.y * 0.30f;
        const float y0 = c.y - th * 0.5f, y1 = c.y + th * 0.5f;
        const float x0 = right ? x - w : x, x1 = x0 + w;
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(0, 0, 0, 70));
        dl->AddLine(ImVec2(right ? x0 : x1, y0), ImVec2(right ? x0 : x1, y1), cFaint, std::max(1.0f, sc));
        const double step = nines ? 0.5 : NiceStep(std::max(std::abs(value), floor) * 0.12);
        const double pxPerUnit = static_cast<double>(th) / (8.0 * step);
        const double first = std::floor((value - 4.0 * step) / step) * step;
        dl->PushClipRect(ImVec2(x0, y0), ImVec2(x1, y1), true);
        for (int i = 0; i <= 9; ++i)
        {
            const double tv = first + i * step;
            if (right && tv<0) continue;
            const float y = c.y - static_cast<float>((tv - value) * pxPerUnit);
            if (std::abs(y-c.y)<15*sc) continue;
            const float tx = right ? x0 : x1;
            dl->AddLine(ImVec2(tx, y), ImVec2(tx + (right ? 6.0f : -6.0f) * sc, y), cLine, std::max(1.0f, sc));
            if (nines)
            {
                // Label whole nines only: 0.9, 0.99, ... then 1-1e-k.
                const double k = std::round(tv);
                if (std::abs(tv - k) > 1e-6 || k < 1.0) continue;
                if (k <= 8.0)
                {
                    int q = 0;
                    buf[0] = '0'; buf[1] = '.';
                    for (; q < static_cast<int>(k); ++q) buf[2 + q] = '9';
                    buf[2 + q] = 0;
                }
                else
                    FormatTo(buf, "1-1e-{}", static_cast<int>(k));
            }
            else
                FormatTo(buf, "{:.6g}", std::abs(tv) < step * 1e-6 ? 0.0 : tv);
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
        SpacedTextCentered(dl, fonts.title, cap, ImVec2((x0 + x1) * 0.5f, y0 - cap - 5.0f * sc), cDim, label, cap * 0.2f);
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
            FormatTo(out, n, "{} {}", prefix, geom ? "M" : metre ? "METRES" : u);
        };
        char la[32], ls[32];
        const units::Value va = FlightAltitude(v,hud,flight);
        label(la, sizeof(la), "ALT", va.unit);
        tape(o.x + inset, false, va.v, la);
        // Free-fly camera speed is world units per real second: a coordinate rate, shown in
        // the same units for scale (it is not a physical speed and can exceed c).
        const double inC = haveC ? speed : speed / v.mass * v.metresPerM / units::kC;
        const units::Value vs = HudSpeed(hud.speedUnit, inC);
        label(ls, sizeof(ls), haveC ? "SPEED" : "FLY", vs.unit);
        // Near c the c tape switches to the nines scale. eps = 1 - v from the flight model (exact
        // to the last nine) or from the timeline telemetry's speed.
        const double eps = flight.on ? v.flightSpeedDeficit : 1.0 - inC;
        const bool nines = haveC && std::strcmp(vs.unit, "c") == 0 && eps < 0.1;
        tape(o.x + d.x - inset, true, vs.v, ls, nines, eps, std::strcmp(vs.unit,"m/s")==0 ? 1. : 1e-3);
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
            const double hv = std::floor(hdg / 5.0) * 5.0 + t;
            const float x = c.x + static_cast<float>(hv - hdg) * ppd;
            const bool major = (static_cast<int>(std::lround(hv)) % 15) == 0;
            dl->AddLine(ImVec2(x, y0), ImVec2(x, y0 + (major ? 5.0f : 3.0f) * sc), cLine, std::max(1.0f, sc));
            if (major)
            {
                int lab = static_cast<int>(std::lround(hv)) % 360;
                if (lab < 0) lab += 360;
                FormatTo(buf, "{:03}", lab);
                h.Text(fonts.mono, cap, ImVec2(x, y0 + 6.0f * sc), cDim, buf, 2);
            }
        }
        dl->PopClipRect();
        dl->AddTriangleFilled(ImVec2(c.x - 4.0f * sc, y0 - 6.0f * sc), ImVec2(c.x + 4.0f * sc, y0 - 6.0f * sc), ImVec2(c.x, y0 - 1.0f * sc), cAccent);
        FormatTo(buf, "{:05.1f}", hdg);
        h.Text(fonts.title, fs + 1.0f * sc, ImVec2(c.x, y0 - 20.0f * sc), cText, buf, 2);
    }
}

} // namespace bhr
