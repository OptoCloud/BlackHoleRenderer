// The side panel's Black Hole group: the hole, the disk, the objects around it, the sky and
// the camera observer (pages of one group).

#include "App/AppUtil.h"
#include "App/Ui/Panels.h"
#include "App/Ui/UiCommands.h"
#include "App/Ui/UiHelpers.h"
#include "App/Ui/UiState.h"
#include "App/Ui/UiView.h"
#include "BlackHole/BlackHoleParams.h"

#include <imgui.h>
#include "UI/UiKit.h"

#include <algorithm>
#include <string>

namespace bhr {

namespace {
std::string OpenMeshFileDialog() { return FileDialog("3D models", "obj,gltf,glb"); }
} // namespace

void DrawBlackHoleGroup(const UiView& view, const SidePanelState& panel, BlackHoleParams& p, FilesUiState& files, UiCommands& cmds)
{
    ImGui::BeginDisabled(view.renderLocked);
    auto mass = static_cast<float>(p.mass);
    auto spin = static_cast<float>(p.spin / p.mass); // display as a/M

    // No change flag here: PrepareTrace compares the uploaded parameter block every
    // frame and restarts the preview and the full render on any edit.
    if (PageIs(panel, "Black Hole")) {
    if (ImGui::SliderFloat("Mass M",         &mass,  0.1f,   10.0f))   { p.mass = mass; }
    ImGui::SetItemTooltip("%s", "Scale only: vacuum Kerr is scale-free, every length and time is in units of M.");
    // |a/M| <= 0.998: the Thorne (1974) limit. A hole spun up by its own accretion
    // disk saturates there, because photons from the disk carry counter-torque.
    // a/M = 1 exactly is the extremal hole nothing astrophysical can reach.
    if (ImGui::SliderFloat("Spin a/M",        &spin, -0.998f, 0.998f)) { p.spin = spin * p.mass; }
    ImGui::SetItemTooltip("%s", "Limit 0.998 = Thorne limit: the most an accretion disk can spin a hole up.");
    }
    if (PageIs(panel, "Sky")) {
    ImGui::Checkbox("Generated sky (physical starfield)", &p.skyProcedural);
    ImGui::SetItemTooltip("On: the sky is the physical starfield, computed per ray (unlimited resolution, stars\n"
                          "stay points under lensing). Off: sample the cubemap (a loaded sky file).\n"
                          "The old procedural sky is deprecated and no longer drawn.");
    }
    if (PageIs(panel, "Disk")) {
    ImGui::SeparatorText("Accretion disk");
    bool diskOn = p.diskEnabled;
    if (ImGui::Checkbox("Disk enabled", &diskOn)) { p.diskEnabled = diskOn; }
    auto din = static_cast<float>(p.diskInnerRadius);
    auto dout = static_cast<float>(p.diskOuterRadius);
    // A thin disk cannot extend inside the innermost stable circular orbit: there
    // are no stable orbits there, gas plunges in a fraction of an orbit and barely
    // radiates. The shading assumes Keplerian circular motion, which is only true
    // outside the ISCO - so the ISCO (which depends on spin) is the floor.
    const float isco = static_cast<float>(p.IscoRadius());
    if (din < isco) { din = isco; p.diskInnerRadius = din; }   // spin moved the ISCO
    if (ImGui::SliderFloat("Disk inner", &din, isco, 20.0f))  { p.diskInnerRadius = std::max(din, isco); }
    ImGui::SetItemTooltip("%s", "Floor = ISCO for the current spin. Inside it gas plunges instead of orbiting.");
    const float outMin = static_cast<float>(p.diskInnerRadius) + 2.0f;
    if (dout < outMin) { dout = outMin; p.diskOuterRadius = dout; }
    if (ImGui::SliderFloat("Disk outer", &dout, outMin, 60.0f)) { p.diskOuterRadius = std::max(dout, outMin); }
    ImGui::SetItemTooltip("%s", "Real disks reach 1e3..1e5 M; 60 M is a render-cost cap, not a physical one.");

    ImGui::SeparatorText("Disk look");
    ImGui::SliderFloat("Peak temperature (K)", &p.diskPeakTempK, 1500.0f, 40000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("%s", "Gas temperature at the emission peak. Real disks: ~1e4..1e5 K (quasars) up to ~1e7 K (X-ray binaries).\n"
        "Capped at 40000 K: beyond that the visible colour is the same saturated blue-white. Below ~1500 K it would not glow visibly.");
    ImGui::SliderFloat("Emission scale", &p.diskEmission, 0.1f, 20.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("%s", "Radiance of the hottest gas before Doppler boosting. An exposure choice, not a physical limit.");
    ImGui::SliderFloat("Disk thickness (H/r)", &p.diskThickness, 0.0f, 0.3f, "%.3f");
    ImGui::SetItemTooltip("%s", "0 = infinitely thin sheet. Above 0 the disk is a 3D plasma volume with scale height H = (H/r) r:\n"
        "rays integrate emission and absorption through it, so thin gas is translucent and the edge-on disk has depth.\n"
        "Thin accretion disks: ~0.01..0.1. Slower to render than the sheet.");
    ImGui::BeginDisabled(p.diskThickness <= 0.0f);
    ImGui::SliderFloat("Plasma scattering", &p.diskScattering, 0.0f, 1.0f, "%.2f");
    ImGui::SetItemTooltip("%s", "Volume only. Electron scattering versus absorption in the gas (Thomson vs Kramers opacity).\n"
        "0 = absorbing blackbody gas. Higher = hot inner gas scatters: same brightness, but its light comes out\n"
        "at a higher colour temperature (bluer, milkier), while the cool outer gas stays an amber blackbody.");
    ImGui::EndDisabled();
    ImGui::SliderFloat("Higher-order ring gain", &p.photonRingGain, 1.0f, 12.0f, "%.2fx", ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("%s", "Brightens disk light that has travelled around the hole. 1x keeps the physical emission model; higher values are an artistic exposure adjustment.");
    ImGui::SliderFloat("Structure contrast", &p.diskContrast, 0.0f, 1.0f);
    ImGui::SetItemTooltip("%s", "0 = featureless gas, 1 = full turbulent streaks and filaments.");
    ImGui::SliderFloat("Opacity", &p.diskOpacity, 0.0f, 2.0f);
    ImGui::SetItemTooltip("%s", "Optical thickness of the gas. 0 = fully transparent, 1 = default, 2 = nearly solid. It cannot be negative.");
    ImGui::SliderFloat("Shear winding", &p.diskWinding, 0.0f, 80.0f, "%.0f");
    ImGui::SetItemTooltip("%s", "How long differential rotation has been winding the gas, in radians of lag at the inner edge (26 = about 4 orbits).");
    ImGui::SliderFloat("Ring gap depth", &p.diskGapDepth, 0.0f, 1.0f);

    }
    if (PageIs(panel, "Objects")) {
    // No on/off checkboxes for the sun and the companion star; the brightness
    // slider is the switch (0 = none). The data model keeps the enable flag, so
    // timelines and scenarios that carry it still load the same.
    auto brightness = [&](const char* label, bool& on, float& radiance) {
        float v = on ? radiance : 0.0f;
        if (ImGui::SliderFloat(label, &v, 0.0f, 20000.0f, v > 0.0f ? "%.0f" : "off", ImGuiSliderFlags_Logarithmic))
        {
            on = v >= 1.0f;
            if (on) radiance = v;
        }
    };
    ImGui::SeparatorText("Nearby sun");
    ImGui::BeginDisabled(!p.skyProcedural);
    brightness("Sun brightness", p.sunEnabled, p.sunRadiance);
    ImGui::SetItemTooltip("%s", "Disc brightness relative to scene white; drag to the left end to remove the sun. An exposure choice:\n"
        "the real Sun outshines the night sky by ~1e9.\n"
        "A star close enough to show a disc. It is lensed as an extended source: arcs and rings of the same surface brightness.");
    ImGui::SliderFloat("Sun azimuth",   &p.sunAzimuthDeg,  -180.0f, 180.0f, "%.1f deg");
    ImGui::SliderFloat("Sun elevation", &p.sunElevationDeg, -89.0f,  89.0f, "%.1f deg");
    ImGui::SliderFloat("Sun diameter",  &p.sunDiameterDeg,  0.02f,  20.0f, "%.2f deg", ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("%s", "Angular diameter. 0.53 deg = the Sun from Earth; 0.02 deg = the Sun from the Kuiper belt.\n"
        "20 deg = a Sun-like star seen from ~3 stellar radii: closer than that a planet would be inside the corona.");
    ImGui::SliderFloat("Sun temperature (K)", &p.sunTempK, 2300.0f, 40000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("%s", "Photosphere temperature. 2300 K = the coolest red dwarfs, 5772 K = the Sun, ~40000 K = the hottest O stars.");
    ImGui::EndDisabled();

    ImGui::SeparatorText("Scene object (solid, lit)");
    ImGui::Checkbox("Object enabled", &p.objEnabled);
    ImGui::SetItemTooltip("%s", "A solid shape placed in the curved scene: lensed, occluded by the disk, lit by the sun and the disk's glow.");
    const char* shapes[] = {"Sphere", "Box", "Torus", "Capsule", "Imported mesh"};
    ImGui::Combo("Shape", &p.objShape, shapes, 5);
    ImGui::InputText("Mesh file", files.meshPath.data(), files.meshPath.size());
    if (ImGui::SmallButton("Browse mesh..."))
    {
        const std::string picked = OpenMeshFileDialog();
        if (!picked.empty()) { CopyTo(files.meshPath, picked); (void)cmds.Push(cmd::LoadSceneMesh{picked}); }
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Load mesh") && files.meshPath[0]) (void)cmds.Push(cmd::LoadSceneMesh{files.meshPath.data()});
    ImGui::SetItemTooltip("%s", ".obj, .gltf or .glb. Geometry only (no textures yet). The model is centred and scaled to the object size.");
    if (!files.meshStatus.empty()) ImGui::TextWrapped("%s", files.meshStatus.c_str());
    if (p.objShape == 4) ImGui::TextDisabled("While the camera moves the preview shows a sphere; the mesh appears in the final render.");
    ImGui::SliderFloat("Object size (M)", &p.objHalfSizeM, 0.1f, 8.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("%s", "Half-size in M. This is a PROP scale: 1 M at Sgr A* is ~6 million km. Real solid bodies are far below a pixel here.");
    {
        const float dMin = static_cast<float>(1.5 * p.OuterHorizon() / p.mass + 1.8 * p.objHalfSizeM);
        if (p.objDistanceM < dMin) { p.objDistanceM = dMin; }
        ImGui::SliderFloat("Object distance (M)", &p.objDistanceM, dMin, 200.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
        ImGui::SetItemTooltip("%s", "Floor keeps the whole object outside 1.5 horizon radii: nothing solid survives closer.");
    }
    ImGui::SliderFloat("Object azimuth",   &p.objAzimuthDeg,  -180.0f, 180.0f, "%.1f deg");
    ImGui::SliderFloat("Object elevation", &p.objElevationDeg, -89.0f,  89.0f, "%.1f deg");
    ImGui::SliderFloat("Object spin",      &p.objSpinDeg,     -180.0f, 180.0f, "%.1f deg");
    ImGui::SliderFloat("Object tilt",      &p.objTiltDeg,      -90.0f,  90.0f, "%.1f deg");
    ImGui::ColorEdit3("Object colour", p.objColor);

    ImGui::SeparatorText("Companion star (a body near the hole)");
    brightness("Star brightness", p.starEnabled, p.starRadiance);
    ImGui::SetItemTooltip("%s", "A star at a real position: rays hit it as a sphere, so it can pass in front of or behind the hole.\n"
        "Disc brightness relative to scene white; drag to the left end to remove the star.");
    ImGui::SliderFloat("Hole mass log10(M/Msun)", &p.bhLog10SolarMass, 5.0f, 10.0f, "%.2f");
    ImGui::SetItemTooltip("%s", "Sets the physical scale only. 6.6 = Sgr A*, 9.8 = M87*. Below ~1e5 Msun a star is thousands of M across;\n"
        "above ~1e8 Msun a Sun-like star is swallowed whole without being torn apart.");
    ImGui::SliderFloat("Star radius (Rsun)", &p.starRadiusSolar, 0.1f, 1000.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("%s", "0.1 = red dwarf, 1 = the Sun, ~10 = B star, 100..1000 = red giants / supergiants.");
    ImGui::SliderFloat("Star temperature (K)", &p.starTempK, 2300.0f, 40000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
    {
        const float dMin = static_cast<float>(p.StarMinDistanceM());
        if (p.starDistanceM < dMin) { p.starDistanceM = dMin; }
        ImGui::SliderFloat("Star distance (M)", &p.starDistanceM, dMin, std::max(dMin * 1.5f, 200.0f), "%.1f", ImGuiSliderFlags_Logarithmic);
        ImGui::SetItemTooltip("%s", "Floor = the tidal disruption radius (or the ISCO if larger). Any closer and the hole tears the star apart.");
    }
    ImGui::SliderFloat("Star azimuth",   &p.starAzimuthDeg,  -180.0f, 180.0f, "%.1f deg");
    ImGui::SliderFloat("Star elevation", &p.starElevationDeg, -89.0f,  89.0f, "%.1f deg");
    ui::Readout("Star radius %.4g M | tidal radius %.3g M", p.StarRadiusM(), p.StarTidalRadiusM());

    }
    if (PageIs(panel, "Sky")) {
    ImGui::SeparatorText("Generated sky");
    ImGui::BeginDisabled(!p.skyProcedural);
    ImGui::SliderFloat("Night-sky exposure (EV)", &p.skyExposureEV, -30.0f, 4.0f, "%.1f stops");
    ImGui::SetItemTooltip("%s", "Brightness of the stars RELATIVE to the sun and the disk, in stops (each stop = 2x).\n"
        "-22 = realistic: the Sun outshines a bright star ~5e10 times, so with the disk or sun correctly\n"
        "exposed the stars vanish, as in real photos from space. 0 = cinematic: everything visible at once.");
    if (ImGui::SmallButton("Realistic (-22)")) { p.skyExposureEV = BlackHoleParams::kRealisticSkyEV; }
    ImGui::SameLine();
    if (ImGui::SmallButton("Cinematic (0)"))   { p.skyExposureEV = 0.0f; }
    ImGui::EndDisabled();
    if (!p.skyProcedural) ImGui::TextDisabled("(texture sky: these apply to the generated sky only)");

    ImGui::SeparatorText("Physical starfield");
    ImGui::BeginDisabled(!p.skyProcedural);
    ImGui::TextWrapped("Every point of light is a real star at a real distance: the local stellar population, "
                       "from red dwarfs to O supergiants, in a model galaxy with 3D dust. Stars too far to draw "
                       "one by one add up to the Milky Way glow.");
    ImGui::InputInt("Seed", &p.starfieldSeed);
    ImGui::SliderFloat("Starfield glow", &p.starfieldGlowGain, 0.0f, 4.0f);
    ImGui::SliderFloat("Starfield dust", &p.starfieldDustGain, 0.0f, 4.0f);
    ImGui::SliderFloat("Draw reach", &p.starfieldReach, 1.0f, 8.0f, "%.1f cells");
    ImGui::SetItemTooltip("%s", "How far stars are drawn one by one before they merge into the glow (in grid cells of each\n"
        "luminosity band). Higher = more individual stars, slower.");
    {
        float pos[3] = {p.starfieldPcX, p.starfieldPcY, p.starfieldPcZ};
        if (ImGui::DragFloat3("Position (pc)", pos, 0.05f, -20000.0f, 20000.0f, "%.2f"))
        {
            p.starfieldPcX = pos[0]; p.starfieldPcY = pos[1]; p.starfieldPcZ = pos[2];
        }
    }
    ImGui::SetItemTooltip("%s", "Where the hole sits among the stars, in parsecs. Move it to travel between them.");
    ImGui::EndDisabled();
    }
    if (PageIs(panel, "Disk")) {
    ImGui::SeparatorText("Disk debug");
    const char* diskViews[] = {"Normal", "Redshift factor g (blue = blueshift)", "Relativistic shading OFF"};
    ImGui::Combo("Disk view", &p.diskDebug, diskViews, 3);
    {
        int od = p.diskDirection < 0 ? 1 : 0;
        const char* dirs[] = {"Counterclockwise (+Z)", "Clockwise"};
        if (ImGui::Combo("Orbit direction", &od, dirs, 2)) p.diskDirection = od == 1 ? -1 : 1;
        ImGui::SetItemTooltip("%s", "Which way the disk orbits, seen from above the spin axis (+Z). With the spin it decides\n"
            "prograde (turning with the hole: smaller ISCO) or retrograde (against it: larger ISCO).\n"
            "Moving the spin slider through 0 turns a prograde disk smoothly into a retrograde one.");
    }
    if (ImGui::SmallButton("Inner = ISCO")) { p.diskInnerRadius = p.IscoRadius(); }

    }
    if (PageIs(panel, "Camera")) {
    ImGui::SeparatorText("Camera observer");
    ImGui::SliderFloat("Hover", &p.cameraHover, 0.0f, 1.0f, "%.2f");
    ImGui::SetItemTooltip("%s", "Whose eyes the camera sees with. 0 = an observer falling freely inward (the default).\n"
        "1 = an observer hovering at fixed radius (ZAMO). Far from the hole they look the same; near the\n"
        "horizon the hovering camera sees the outside sky blueshifted and crushed into a small window.");
    ImGui::SliderFloat("Use flight velocity", &p.cameraVelocityBlend, 0.0f, 1.0f, "%.2f");
    ImGui::SetItemTooltip("%s", "Blend the observer above toward the camera's real 4-velocity from the timeline telemetry\n"
        "(trajectory sim). 1 = see exactly what the moving camera sees (aberration, Doppler).\n"
        "No effect without telemetry, or once the camera is moved off the timeline pose.");
    if (p.cameraVelocityBlend > 0.0f && p.cameraVel.x <= 0.0)
        ImGui::TextDisabled("(no 4-velocity at this pose: not applied)");
    ImGui::SliderFloat("Sky Doppler", &p.skyDoppler, 0.0f, 1.0f, "%.2f");
    ImGui::SetItemTooltip("%s", "Frequency shift of the starlight the camera receives, from its motion and from gravity.\n"
        "1 = physical: moving fast, the sky ahead turns bright and blue-white and the sky behind\n"
        "fades to black (each colour is shifted as a blackbody, T -> g T). 0 = the sky as authored.");

    }
    if (PageIs(panel, "Black Hole")) {
    ImGui::SeparatorText("Derived");
    ui::Readout("Horizon r+    : %.3f", p.OuterHorizon());
    ui::Readout("Influence r   : %.1f", p.InfluenceRadius());
    ui::Readout("ISCO r        : %.3f", p.IscoRadius());
    }

    ImGui::EndDisabled();
}

} // namespace bhr
