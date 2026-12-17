#pragma once

#include "App/State/SettingRanges.h"
#include "App/State/VrSettings.h"
#include "App/UserSettings.h"

namespace bhr {

inline void AppendVrSettingsRows(std::vector<settings::Row>& rows, VrSettings& vr)
{
    rows.insert(rows.end(), {
        {"vr", "maxSteps", &vr.maxSteps, kVrSteps.lo, kVrSteps.hi},
        {"vr", "weakFieldM", &vr.weakFieldM, kVrWeakFieldAuto, kVrWeakField.hi},
        {"vr", "foveated", &vr.foveated},
        {"vr", "foveaInnerDeg", &vr.foveaInnerDeg, 0.0, 60.0},
        {"vr", "foveaWidthDeg", &vr.foveaWidthDeg, 1.0, 60.0},
        {"vr", "foveaEdge", &vr.foveaEdge, 0.05, 1.0},
        {"vr", "turnRate", &vr.turnRate, kVrTurnRate.lo, kVrTurnRate.hi},
        {"vr", "hudFov", &vr.hudFovDeg, 40.0, 160.0},
        {"vr", "panel", &vr.panelEnabled}, {"vr", "hudInHeadset", &vr.hudInHeadset},
        {"vr", "mirrorBoth", &vr.mirrorBoth},
        {"vr", "worldScale", &vr.worldScale, kVrWorldScale.lo, kVrWorldScale.hi},
        {"vr", "panelWidthM", &vr.panelWidthM, kVrPanelWidth.lo, kVrPanelWidth.hi},
        {"vr", "panelDistM", &vr.panelDistM, kVrPanelDist.lo, kVrPanelDist.hi},
    });
}

} // namespace bhr
