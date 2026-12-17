// The display picture's export controls (App/State/ExportSettings.h): format and colour space
// combos, paper white and peak for the HDR colour spaces. Shared by the Renderer page (F12)
// and render mode's Save.

#include "App/State/ExportSettings.h"
#include "App/Ui/Panels.h"

#include <imgui.h>

#include <string>

namespace bhr {

bool DrawPictureExportControls(PictureExportSettings& s, bool screenshotOptions)
{
    bool changed = false;
    if (ImGui::BeginCombo("Picture format", std::string(image::Info(s.format).label).c_str()))
    {
        for (const image::PictureFormatInfo& f : image::AllPictureFormats())
        {
            const bool available = image::IsAvailable(f.id);
            ImGui::BeginDisabled(!available);
            if (ImGui::Selectable(std::string(f.label).c_str(), f.id == s.format))
            {
                s.format = f.id;
                changed = true;
            }
            ImGui::EndDisabled();
            if (!available)
                ImGui::SetItemTooltip("%s", std::string(image::Unsupported(f.id, image::ColorSpace::Srgb)).c_str());
        }
        ImGui::EndCombo();
    }
    if (ImGui::BeginCombo("Colour space", std::string(image::Info(s.color).label).c_str()))
    {
        for (const image::ColorSpaceInfo& c : image::AllColorSpaces())
        {
            const std::string_view why = image::Unsupported(s.format, c.id);
            ImGui::BeginDisabled(!why.empty());
            if (ImGui::Selectable(std::string(c.label).c_str(), c.id == s.color))
            {
                s.color = c.id;
                changed = true;
            }
            ImGui::EndDisabled();
            if (!why.empty())
                ImGui::SetItemTooltip("%s", std::string(why).c_str());
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("The renderer works in linear Rec.709: a wider gamut re-expresses the same colours, it adds none.");
    if (image::Info(s.color).hdr)
    {
        changed |= ImGui::SliderFloat("Paper white", &s.paperWhiteNits, static_cast<float>(kExportPaperWhite.lo),
                                      static_cast<float>(kExportPaperWhite.hi), "%.0f nits", ImGuiSliderFlags_Logarithmic);
        ImGui::SetItemTooltip("Nits of picture white (1.0). 203 is the BT.2408 reference.");
        changed |= ImGui::SliderFloat("Peak", &s.peakNits, static_cast<float>(kExportPeak.lo),
                                      static_cast<float>(kExportPeak.hi), "%.0f nits", ImGuiSliderFlags_Logarithmic);
        ImGui::SetItemTooltip("Brightest highlight the file declares (mastering display, content light level).");
    }
    if (screenshotOptions)
    {
        changed |= ImGui::Checkbox("HDR display: Rec.2020 PQ at its levels", &s.hdrFollowsDisplay);
        ImGui::SetItemTooltip("On an HDR output the screenshot's picture is Rec.2020 PQ at the display's paper white\n"
                              "and peak (PNG, or the chosen format when it carries PQ), so its highlights survive.");
    }
    if (changed)
        s = Sanitized(s);
    return changed;
}

} // namespace bhr
