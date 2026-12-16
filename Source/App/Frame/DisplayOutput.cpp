#include "App/Frame/DisplayOutput.h"

#include "Platform/Window.h"
#include "Renderer/Renderer.h"
#include "PostProcessCore/DisplayEncode.h"
#include "Utils/Log.h"

namespace bhr {

namespace {

const DisplayEnv& Env()
{
    static const DisplayEnv env = ReadDisplayEnv();
    return env;
}

} // namespace

DisplaySettings EffectiveDisplaySettings(const DisplaySettings& s) { return ApplyDisplayEnv(s, Env()); }

bool DisplayModeFromEnv() { return Env().mode.has_value(); }

void UpdateDisplayOutput(const DisplayOutputCtx& c)
{
    DisplayOutputState& st = c.state;
    const DisplaySettings s = EffectiveDisplaySettings(c.settings);
    const OutputModeSetting setting = c.vrActive ? OutputModeSetting::Sdr8 : s.mode;
    const bool changed = !st.polled || setting != st.lastSetting || c.vrActive != st.lastVr;

    if (changed || c.now >= st.nextPoll)
    {
        st.nextPoll = c.now + 1.0;
        if (changed)
            st.hysteresis = OutputModeHysteresis{};   // a new setting applies at once
        st.display = DisplayForWindow(c.window.NativeHandle());
        const OutputChoice detected = ChooseOutputMode(setting, st.display ? &*st.display : nullptr,
                                                       c.renderer.SurfaceFormats());
        if (st.hysteresis.Feed(detected))
        {
            st.choice = *st.hysteresis.Current();
            LOG_INFO("Display: {} -> {} ({})", st.display ? st.display->name : std::string("unknown monitor"),
                     ToString(st.choice.mode), st.choice.reason);
            c.renderer.RequestOutput(st.choice);
        }
        st.lastSetting = setting;
        st.lastVr      = c.vrActive;
        st.polled      = true;
        const DisplayInfo* d = st.display ? &*st.display : nullptr;
        c.renderer.SetDisplayLuminance(PeakNits(s, d), d ? d->minNits : 0.0f);
    }
    const float paperWhite = PaperWhiteNits(s, st.display ? &*st.display : nullptr);
    c.renderer.SetOutputWhite(paperWhite, paperWhite * s.uiWhite);
    // The highlight room above paper white of an HDR output (VR and the SDR modes have none).
    st.headroom = !c.vrActive && IsHdr(c.renderer.GetOutputMode())
                      ? post::DisplayHeadroom(PeakNits(s, st.display ? &*st.display : nullptr), paperWhite)
                      : 1.0f;
}

} // namespace bhr
