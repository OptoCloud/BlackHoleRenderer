#pragma once

// Universe/NearStarGate.h - when the near-star buffer has to be rebuilt.
//
// The buffer holds the stars around the observer at a reference position x_ref, positions
// relative to x_ref (small numbers, exact in float32). While the observer stays within `budget`
// of x_ref the buffer stays valid: the shader subtracts the displacement (`shift`) from every
// star position, so parallax is exact, and only the candidate set (which direction bin a star
// is in, which stars are inside the ball) goes stale. No star is closer than the NEAREST one of
// the build, so no star's direction moves by more than displacement / nearest (`DriftRad`); the
// shader widens the bins a ray reads by that angle, which is at most half of kBinEps (the
// close-list rule of the design, with the close list empty by construction).
//
// The ball is built `margin` larger than the radius the shader draws, and the shader drops
// stars beyond that radius from the current position, so every star inside the drawn ball at
// any observer position within the budget is in the buffer, and a star is never drawn twice
// with the hashed stars.
//
// When the budget is exceeded, the star set changes (seed, galaxy size, density, frame matrix)
// or the camera is not finite, the gate says rebuild, and a rebuild has shift 0: the result is
// then identical to rebuilding every frame.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "Universe/StarStaleness.h"
#include "Utils/Math.h"

namespace bhr::universe {

class NearStarGate
{
public:
    // The inputs that define the star set (not the position).
    struct Set
    {
        uint64_t   seed = 0;
        double     radiusPc = 0.0;
        double     densityMul = 1.0;
        glm::dmat3 modelToTier{1.0};
        bool operator==(const Set& o) const
        {
            return seed == o.seed && radiusPc == o.radiusPc && densityMul == o.densityMul &&
                   modelToTier == o.modelToTier;
        }
    };

    // The extra radius a build covers: the shell-0 list budget (the most the gate allows).
    static double Margin() { return stale::ShellBudgetPc(0, true); }

    // The displacement allowed for a build whose nearest star is `nearestPc` away.
    static double Budget(double nearestPc)
    {
        const double d = std::isfinite(nearestPc) && nearestPc > 0.0 ? nearestPc : 0.0;
        return std::min(Margin(), stale::kBudgetShare * stale::kBinEps * d);
    }

    // True when the stars must be built for this set and camera (model frame, pc).
    bool NeedsBuild(const Set& set, const DVec3& camModelPc) const
    {
        if (!m_valid || !(set == m_set))
            return true;
        if (!std::isfinite(camModelPc.x) || !std::isfinite(camModelPc.y) || !std::isfinite(camModelPc.z))
            return true;
        const DVec3 d = camModelPc - m_ref;
        return !(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) <= m_budget);
    }

    // Records a build at `camModelPc`; `nearestPc` the nearest star's distance in it (infinity: none).
    void Built(const Set& set, const DVec3& camModelPc, double nearestPc)
    {
        m_nearest = std::isfinite(nearestPc) && nearestPc > 0.0 ? nearestPc : 0.0;
        m_set    = set;
        m_ref    = camModelPc;
        m_budget = Budget(nearestPc);
        m_valid  = true;
    }

    // Forget the build (the buffer was dropped).
    void Reset() { m_valid = false; }

    // The observer's displacement from the build, in the tier frame (pc): the shader subtracts
    // it from the stored star positions.
    DVec3 Shift(const DVec3& camModelPc) const
    {
        return m_valid ? m_set.modelToTier * (camModelPc - m_ref) : DVec3(0.0);
    }

    // The most any star's direction (as seen from `camModelPc`) can differ from the direction it was
    // binned at: displacement / nearest distance. The shader widens the bins a ray reads by it.
    double DriftRad(const DVec3& camModelPc) const
    {
        if (!m_valid || m_nearest <= 0.0)
            return 0.0;
        const DVec3 d = camModelPc - m_ref;
        return std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) / m_nearest;
    }

    double BudgetPc() const { return m_budget; }
    bool   Valid() const { return m_valid; }

private:
    Set   m_set;
    DVec3 m_ref{0.0};
    double m_budget = 0.0;
    double m_nearest = 0.0;
    bool  m_valid = false;
};

} // namespace bhr::universe
