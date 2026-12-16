#include "VR/PanelPointer.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace bhr::vrpanel {

namespace {

struct Nearest
{
    PanelId id = PanelId::Menu;
    Hit     hit;
};

// Nearest front hit among the panels this hand may point at.
std::optional<Nearest> FindPanel(const HandInput& in, std::span<const PanelView, kPanelCount> panels, int hand)
{
    std::optional<Nearest> best;
    if (!in.aimValid)
        return best;
    for (size_t i = 0; i < kPanelCount; ++i)
    {
        const PanelView& p = panels[i];
        if (!p.visible || !p.pointable || p.anchorHand == hand || p.pixelW == 0 || p.pixelH == 0)
            continue;
        if (const auto h = Intersect(ToPanelSpace(in.aim, p.trackingFromPanel), p.shape, false))
            if (!best || h->distance < best->hit.distance)
                best = Nearest{static_cast<PanelId>(i), *h};
    }
    return best;
}

DMat4 TrackingFrameAt(const PanelView& p, DVec2 uv)
{
    return p.trackingFromPanel * UvToPanelFrame(uv, p.shape);
}

void Tick(HandOutput& o, float seconds, float amplitude)
{
    if (amplitude > o.hapticAmplitude)
    {
        o.hapticSeconds = seconds;
        o.hapticAmplitude = amplitude;
    }
}

} // namespace

bool SchmittStep(bool wasDown, float value, bool digital, const Tuning& t)
{
    if (digital)
        return true;
    const float off = t.press * (1.0f - t.releaseFraction);
    return wasDown ? value >= off : value >= t.press;
}

HandOutput StepHand(HandState& st, const HandInput& in, std::span<const PanelView, kPanelCount> panels,
                    int hand, double dt, const Tuning& tune)
{
    HandOutput out;
    const bool wasDown = st.down;
    st.down = in.aimValid && SchmittStep(wasDown, in.trigger, in.triggerClick, tune);
    const bool pressEdge = st.down && !wasDown;

    // A panel that went away, or a pose that was lost, ends a press: the release is delivered
    // at the last pixel, never left held.
    const PanelView& capturedView = panels[static_cast<size_t>(st.capturedPanel)];
    const bool captureLost = st.captured && (!st.down || !capturedView.visible || !capturedView.pointable);

    const auto found = FindPanel(in, panels, hand);
    out.beamVisible = in.aimValid
        && std::any_of(panels.begin(), panels.end(), [&](const PanelView& p) { return p.visible && p.pointable && p.anchorHand != hand; });
    out.beamLength = tune.beamLengthM;

    if (st.captured)
    {
        out.onPanel = true;
        out.panel = st.capturedPanel;
        if (captureLost)
        {
            st.captured = false;
            out.pixel = st.lastPixel;
            out.left = out.right = false;           // the release level
            st.wheelAccum = 0.0f;
        }
        else
        {
            if (const auto h = Intersect(ToPanelSpace(in.aim, capturedView.trackingFromPanel), capturedView.shape, true))
            {
                out.uv = h->uv;
                st.lastPixel = UvToPixel(h->uv, capturedView.pixelW, capturedView.pixelH);
            }
            out.pixel = st.lastPixel;
            out.left = !st.rightButton;
            out.right = st.rightButton;
        }
        // The dot still follows a hit on the captured panel.
        if (found && found->id == st.capturedPanel)
        {
            out.hasHit = true;
            out.hitDistance = found->hit.distance;
            out.hitFrame = TrackingFrameAt(capturedView, found->hit.uv);
        }
        out.entered = false;
        st.hovering = found.has_value();
        if (found)
            st.hoveredPanel = found->id;
        return out;
    }

    if (!found)
    {
        st.hovering = false;
        st.wheelAccum = 0.0f;
        return out;
    }

    const PanelView& view = panels[static_cast<size_t>(found->id)];
    out.onPanel = out.hasHit = true;
    out.panel = found->id;
    out.uv = found->hit.uv;
    out.hitDistance = found->hit.distance;
    out.hitFrame = TrackingFrameAt(view, found->hit.uv);
    out.pixel = st.lastPixel = UvToPixel(found->hit.uv, view.pixelW, view.pixelH);
    out.entered = !st.hovering || st.hoveredPanel != found->id;
    st.hovering = true;
    st.hoveredPanel = found->id;
    if (out.entered)
        Tick(out, tune.hoverTickSeconds, tune.hoverTickAmplitude);
    if (out.hitDistance < tune.beamLengthM)
        out.beamLength = out.hitDistance;

    if (pressEdge)
    {
        st.captured = true;
        st.capturedPanel = found->id;
        st.rightButton = in.thumbTouch;
        out.left = !st.rightButton;
        out.right = st.rightButton;
        st.wheelAccum = 0.0f;
        Tick(out, tune.pressTickSeconds, tune.pressTickAmplitude);
        return out;
    }

    // Not pressing: the stick scrolls. The rate is per second, so it does not depend on the frame rate.
    if (!st.down)
    {
        const float y = in.stick.y;
        const float mag = std::abs(y);
        if (mag > tune.stickDead)
        {
            const float scaled = (mag - tune.stickDead) / (1.0f - tune.stickDead);
            st.wheelAccum += (y < 0.0f ? -1.0f : 1.0f) * scaled * tune.scrollRate * static_cast<float>(dt);
            const float whole = std::trunc(st.wheelAccum);
            out.wheel = static_cast<int>(whole);
            st.wheelAccum -= whole;
        }
        else
            st.wheelAccum = 0.0f;
    }
    return out;
}

int PickMouseOwner(const std::array<HandOutput, 2>& out, int previousOwner)
{
    const int prev = previousOwner & 1;
    const int other = 1 - prev;
    auto pressed = [&](int h) { return out[h].left || out[h].right; };
    if (pressed(prev))
        return prev;
    if (pressed(other))
        return other;
    if (out[other].entered && !out[prev].entered)
        return other;
    if (out[prev].onPanel)
        return prev;
    if (out[other].onPanel)
        return other;
    return prev;
}

} // namespace bhr::vrpanel
