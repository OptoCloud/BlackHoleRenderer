#pragma once

// App/Ui/PlaybackStrip.h - geometry of the timeline-playback strip (layout A, small): shown only
// while a timeline plays (App/UiShell PlaybackOverlayVisible). A thin event line at the
// bottom centre with the keys as events (named keys carry their name below the line), the
// playhead with T+ above it, and a row of small telemetry numerals (speed, altitude, tidal g)
// above that. Pure geometry, no ImGui: the app draws it, the tests measure it.

#include <functional>
#include <string>
#include <vector>

namespace bhr::playback {

struct StripInput
{
    float viewX = 0.0f, viewY = 0.0f, viewW = 1280.0f, viewH = 720.0f;
    float scale = 1.0f;
    double duration = 0.0;            // seconds
    double playhead = 0.0;
    std::vector<double>      keyTimes;
    std::vector<std::string> keyNames; // same length as keyTimes; "" = an unnamed key (no label)
    int cells = 0;                    // telemetry numerals to place (0..4)
    // Width of `text` at font size `size` (pixels). Defaults to 0.55 em per character.
    std::function<float(const std::string& text, float size)> textWidth;
};

struct StripLabel
{
    size_t key = 0;
    float  x = 0.0f, y = 0.0f;        // top-left
    float  w = 0.0f;
    bool   passed = false;            // the playhead is past this key
};

struct StripLayout
{
    float lineX0 = 0, lineX1 = 0, lineY = 0, lineThickness = 1;
    float keyRadius = 2, headRadius = 3.5f;
    std::vector<float> keyX;
    float headX = 0;
    // T+ readout, centred on headX, top at tplusY.
    float tplusY = 0, tplusSize = 10;
    // Event names below the line.
    float labelSize = 8.5f;
    std::vector<StripLabel> labels;
    // Telemetry numerals: value centred at cellX[i], top at valueY; caption below at captionY.
    std::vector<float> cellX;
    float valueY = 0, valueSize = 13, captionY = 0, captionSize = 8, cellWidth = 80;
    // Everything above, as one box (for the size checks).
    float top = 0, bottom = 0, left = 0, right = 0;
};

StripLayout LayoutStrip(const StripInput& in);

// "T+ 01:05.3"
std::string FormatTPlus(double seconds);

} // namespace bhr::playback
