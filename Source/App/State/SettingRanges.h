#pragma once

// App/State/SettingRanges.h - valid ranges of the job, pacing and VR settings, shared by every
// slider that shows them and by the settings loader (App/UserSettings.h).

namespace bhr {

struct ValueRange { double lo, hi; };

inline constexpr ValueRange kGpuShare     {0.3, 1.0};      // GUI floor; --duty / BHR_BG_DUTY may go to 0.05
inline constexpr ValueRange kJobBudgetMs  {20.0, 1000.0};  // per submission; the Windows GPU watchdog is 2 s
inline constexpr ValueRange kLiveBudgetMs {8.0, 250.0};
inline constexpr ValueRange kPreviewSteps {64.0, 4096.0};

inline constexpr ValueRange kIdleRefineDelay{0.2, 60.0};
inline constexpr ValueRange kVrSteps       {8, 192};
inline constexpr ValueRange kVrWeakField   {0, 1e6};   // fixed radius; automatic is a separate choice
inline constexpr ValueRange kVrWorldScale  {0.01, 100.0};
inline constexpr ValueRange kVrPanelWidth  {0.6, 3.0};
inline constexpr ValueRange kVrPanelDist   {0.8, 4.0};
inline constexpr ValueRange kVrTurnRate    {10.0, 360.0};

} // namespace bhr
