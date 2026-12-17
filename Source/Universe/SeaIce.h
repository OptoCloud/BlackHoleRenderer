#pragma once

#include <algorithm>
#include <cmath>

namespace bhr::universe::detail {

// One thickness category. Volume is cubic metres of ice per square metre
// of ocean, including the open portion of the cell.
struct SeaIce
{
    double cover = 0;
    double volume = 0;
    static constexpr double freezing = -1.8;
    static constexpr double latent = 917.*334000.; // J/m3
    static constexpr double waterHeat = 1025.*3990.; // J/(m3 K)

    double Thickness() const { return cover>0 ? volume/cover : 0; }

    // Convert mixed layer heat to latent heat, retaining any excess energy
    // after complete melt. New frazil spreads over open water first.
    void Equilibrate(double& temperature,double depth)
    {
        const double conversion = waterHeat*depth/latent;
        const double change = std::max(-volume,(freezing-temperature)*conversion);
        if (change>0)
            cover = std::min(1.,cover+change/0.25);
        else if (volume>0)
            cover *= std::sqrt((volume+change)/volume);
        volume += change;
        temperature += change/conversion;
    }

    // Local extension opens leads. The displaced ice remains in the cell
    // in thicker floes, with thick pack resisting further deformation.
    void OpenLeads(double strain)
    {
        cover *= std::exp(-strain/(1.+Thickness()));
    }
};

} // namespace bhr::universe::detail
