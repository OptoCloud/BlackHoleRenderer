#include "App/Ui/PlaybackStrip.h"
#include "Utils/Format.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>

namespace bhr::playback {

std::string FormatTPlus(double seconds)
{
    seconds = std::max(0.0, seconds);
    const int mins = static_cast<int>(seconds) / 60;
    char buf[32];
    FormatTo(buf, "T+ {:02}:{:04.1f}", mins, seconds - mins * 60.0);
    return buf;
}

StripLayout LayoutStrip(const StripInput& in)
{
    const float sc = in.scale;
    auto width = [&](const std::string& t, float size) {
        return in.textWidth ? in.textWidth(t, size) : 0.55f * size * static_cast<float>(t.size());
    };
    StripLayout L;
    // A third of the width at most, 520 px (scaled) at most, on a line 30 px above the bottom.
    const float w = std::min(in.viewW * 0.34f, 520.0f * sc);
    L.lineX0 = in.viewX + (in.viewW - w) * 0.5f;
    L.lineX1 = L.lineX0 + w;
    L.lineY = in.viewY + in.viewH - 30.0f * sc;
    L.lineThickness = std::max(1.0f, sc);
    L.keyRadius = 2.0f * sc;
    L.headRadius = 3.5f * sc;
    const double dur = std::max(in.duration, 1e-6);
    auto xAt = [&](double t) { return L.lineX0 + w * static_cast<float>(std::clamp(t / dur, 0.0, 1.0)); };
    for (double t : in.keyTimes) L.keyX.push_back(xAt(t));
    L.headX = xAt(in.playhead);

    L.tplusSize = 10.5f * sc;
    L.tplusY = L.lineY - 16.0f * sc;

    // Event names: small, below the line. The keys nearest the playhead get theirs first; a
    // name that would touch one already placed is left out, so the line never gets crowded.
    L.labelSize = 8.5f * sc;
    const float labelY = L.lineY + 5.0f * sc;
    const float pad = 8.0f * sc;
    std::vector<size_t> order(in.keyTimes.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return std::abs(in.keyTimes[a] - in.playhead) < std::abs(in.keyTimes[b] - in.playhead);
    });
    for (size_t k : order)
    {
        if (k >= in.keyNames.size() || in.keyNames[k].empty()) continue;
        StripLabel lab;
        lab.key = k;
        lab.w = width(in.keyNames[k], L.labelSize);
        lab.x = std::clamp(L.keyX[k] - lab.w * 0.5f, L.lineX0, std::max(L.lineX0, L.lineX1 - lab.w));
        lab.y = labelY;
        lab.passed = in.keyTimes[k] <= in.playhead;
        bool clear = true;
        for (const StripLabel& o : L.labels)
            if (lab.x < o.x + o.w + pad && o.x < lab.x + lab.w + pad) { clear = false; break; }
        if (clear) L.labels.push_back(lab);
    }
    std::sort(L.labels.begin(), L.labels.end(), [](const StripLabel& a, const StripLabel& b) { return a.x < b.x; });

    // Telemetry numerals, centred above the line, clear of the T+ readout.
    L.valueSize = 13.0f * sc;
    L.captionSize = 8.0f * sc;
    L.cellWidth = 80.0f * sc;
    L.valueY = L.lineY - 50.0f * sc;
    L.captionY = L.valueY + L.valueSize + 3.0f * sc;
    const int n = std::clamp(in.cells, 0, 4);
    const float mid = (L.lineX0 + L.lineX1) * 0.5f;
    for (int i = 0; i < n; ++i)
        L.cellX.push_back(mid + L.cellWidth * (static_cast<float>(i) - static_cast<float>(n - 1) * 0.5f));

    // Bounding box of everything drawn.
    L.left = L.lineX0 - L.headRadius;
    L.right = L.lineX1 + L.headRadius;
    L.top = n > 0 ? L.valueY : L.tplusY;
    L.bottom = L.labels.empty() ? L.lineY + L.headRadius : labelY + L.labelSize * 1.3f;
    const float tw = width(FormatTPlus(in.playhead), L.tplusSize);
    L.left = std::min(L.left, L.headX - tw * 0.5f);
    L.right = std::max(L.right, L.headX + tw * 0.5f);
    if (n > 0)
    {
        L.left = std::min(L.left, L.cellX.front() - L.cellWidth * 0.5f);
        L.right = std::max(L.right, L.cellX.back() + L.cellWidth * 0.5f);
    }
    return L;
}

} // namespace bhr::playback
