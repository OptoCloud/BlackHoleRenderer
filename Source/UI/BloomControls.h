#pragma once

// UI/BloomControls.h - the bloom, lens and camera widgets of the post grade, shared by the app's
// post panel and FlareLab so both show the same model choice and the same sliders.
// Header-only: needs ImGui and PostProcessCore, nothing else.

#include "PostProcessCore/PostProcessCore.h"

#include <imgui.h>

namespace bhr::ui {

// Returns true when a setting changed.
inline bool BloomControls(post::PostProcessSettings& s)
{
    using Mode = post::PostProcessSettings::BloomMode;
    bool ch = ImGui::Checkbox("Bloom", &s.bloomEnable);
    const char* modes[] = {"Bright-pass pyramid", "Lens (PSF convolution)"};
    int m = static_cast<int>(s.bloomMode);
    if (ImGui::Combo("Bloom model", &m, modes, IM_ARRAYSIZE(modes)))
    {
        s.bloomMode = static_cast<Mode>(m);
        ch = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Lens: the whole image convolved with the lens point spread function, a glare halo plus\n"
                          "the aperture's diffraction spikes (Diffraction strength). Bright shapes get the same\n"
                          "starburst a star does, and the lens flare then draws ghosts only.\n"
                          "Pyramid: the classic bright-pass blur.");
    ch |= ImGui::SliderFloat("Intensity", &s.bloomIntensity, 0.0f, 0.5f);
    if (s.bloomMode == Mode::Lens)
    {
        ch |= ImGui::SliderFloat("Halo radius", &s.bloomHaloRadius, 0.0005f, 0.03f, "%.4f",
                                 ImGuiSliderFlags_Logarithmic);
        ch |= ImGui::SliderFloat("Diffraction strength", &s.diffractionStrength, 0.0f, 20.0f, "%.2f",
                                 ImGuiSliderFlags_Logarithmic);
    }
    else
    {
        ch |= ImGui::SliderFloat("Threshold", &s.bloomThreshold, 0.0f, 4.0f);
        ch |= ImGui::SliderFloat("Knee",      &s.bloomKnee,      0.0f, 1.0f);
        ch |= ImGui::SliderFloat("Scatter",   &s.bloomScatter,   0.0f, 1.0f);
    }
    return ch;
}

// Spike softness and dirt on the front element (both dirt kinds opt-in). Returns true on change.
inline bool LensDirtControls(post::PostProcessSettings& s)
{
    bool ch = ImGui::SliderFloat("Spike softness", &s.diffractionSoftness, 0.0f, 0.12f, "%.3f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Aberration and sensor blur of the diffraction spikes, growing away from the source.\n"
                          "0 = an ideal lens: needle-sharp rays all the way out.");
    ch |= ImGui::Checkbox("Lens dust", &s.lensDustEnable);
    if (s.lensDustEnable)
        ch |= ImGui::SliderFloat("Dust amount", &s.lensDust, 0.05f, 3.0f, "%.2f");
    ch |= ImGui::Checkbox("Fingerprint smudge", &s.lensSmudgeEnable);
    if (s.lensSmudgeEnable)
        ch |= ImGui::SliderFloat("Smudge strength", &s.lensSmudge, 0.05f, 3.0f, "%.2f");
    if (s.lensDustEnable || s.lensSmudgeEnable)
    {
        int seed = static_cast<int>(s.lensDirtSeed);
        if (ImGui::SliderInt("Dirt pattern", &seed, 0, 99)) { s.lensDirtSeed = static_cast<uint32_t>(seed); ch = true; }
    }
    return ch;
}

// The camera's own optics and sensor: lateral colour, vignetting, sensor noise.
// Returns true on change.
inline bool CameraRealismControls(post::PostProcessSettings& s)
{
    bool ch = ImGui::SliderFloat("Lateral CA (px)", &s.lateralCA, 0.0f, 6.0f, "%.2f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Lateral colour of the lens: red imaged slightly larger than blue, so edges grow\n"
                          "red/blue fringes toward the corners. The R-B split at the corner, in pixels\n"
                          "at 1080 rows. Real lenses: about 0.5-3.");
    ch |= ImGui::SliderFloat("Vignetting", &s.vignette, 0.0f, 1.0f, "%.2f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Natural cos^4 light falloff toward the corners for this field of view\n"
                          "(1 = the full law). Wide lenses darken more.");
    ch |= ImGui::Checkbox("Sensor noise", &s.sensorNoiseEnable);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("A digital sensor's noise: photon shot noise (grows with the square root of the\n"
                          "signal, per colour channel) plus read noise. The digital counterpart of grain.");
    if (s.sensorNoiseEnable)
    {
        ch |= ImGui::SliderFloat("ISO gain", &s.sensorGain, 1.0f, 64.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
        ch |= ImGui::SliderFloat("Read noise (e-)", &s.sensorReadNoise, 0.0f, 20.0f, "%.1f");
    }
    ch |= ImGui::SliderFloat("Crack shear", &s.crackShear, 0.0f, 10.0f, "%.2f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Camera failure style: how far the fragments of a cracked front element shift\n"
                          "their images against each other (x). Default 2.5.");
    {
        int site = static_cast<int>(s.crackSite);
        const char* sites[] = {"Lens element", "Cover glass"};
        if (ImGui::Combo("Cracked glass", &site, sites, 2))
        {
            s.crackSite = static_cast<post::PostProcessSettings::CrackSite>(site);
            ch = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Camera failure style: which glass cracks under tidal stress.\n"
                              "Lens element: near the aperture, no visible line; each piece forms\n"
                              "its own displaced copy of the frame, plus flare from the crack faces.\n"
                              "Cover glass: flat glass over the sensor; soft crack lines where the\n"
                              "image steps.");
    }
    return ch;
}

// The ghost source choice, shown under the ghost checkbox. Returns true on change.
inline bool GhostSourceControl(post::PostProcessSettings& s)
{
    using Src = post::PostProcessSettings::GhostSource;
    const char* srcs[] = {"Point lights", "Whole image"};
    int g = static_cast<int>(s.ghostSource);
    bool ch = false;
    if (ImGui::Combo("Ghost source", &g, srcs, IM_ARRAYSIZE(srcs)))
    {
        s.ghostSource = static_cast<Src>(g);
        ch = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Whole image: every ghost of the lens applied to the whole picture, flipped and scaled\n"
                          "through the centre and blurred by the iris. A star gets crisp iris blobs, the disk a\n"
                          "faint mirrored veil. Point lights: ghosts of the listed point lights only.");
    return ch;
}

} // namespace bhr::ui
