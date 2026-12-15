#include "Renderer/BootScreen.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include <stb_easy_font.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#include <cmath>
#include <fstream>
#include <iterator>

namespace bhr::boot {

namespace {

constexpr uint32_t Rgba(uint32_t r, uint32_t g, uint32_t b) { return r | (g << 8) | (b << 16) | (0xFFu << 24); }

void Fill(std::vector<uint32_t>& px, uint32_t w, uint32_t h, int x0, int y0, int x1, int y1, uint32_t c)
{
    x0 = std::max(x0, 0); y0 = std::max(y0, 0);
    x1 = std::min(x1, static_cast<int>(w)); y1 = std::min(y1, static_cast<int>(h));
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            px[static_cast<size_t>(y) * w + static_cast<size_t>(x)] = c;
}

// One line of text at (x, y) in pixels, glyph pixels scaled by `scale`.
void Text(std::vector<uint32_t>& px, uint32_t w, uint32_t h, int x, int y, int scale, const std::string& text, uint32_t c)
{
    static char vbuf[64 * 1024];
    char line[256];
    std::snprintf(line, sizeof(line), "%s", text.c_str());
    const int quads = stb_easy_font_print(0.0f, 0.0f, line, nullptr, vbuf, sizeof(vbuf));
    struct V { float x, y, z; unsigned char col[4]; };
    const V* v = reinterpret_cast<const V*>(vbuf);
    for (int q = 0; q < quads; ++q)
    {
        float x0 = v[q * 4].x, y0 = v[q * 4].y, x1 = x0, y1 = y0;
        for (int k = 1; k < 4; ++k)
        {
            x0 = std::min(x0, v[q * 4 + k].x); x1 = std::max(x1, v[q * 4 + k].x);
            y0 = std::min(y0, v[q * 4 + k].y); y1 = std::max(y1, v[q * 4 + k].y);
        }
        Fill(px, w, h, x + static_cast<int>(x0 * scale), y + static_cast<int>(y0 * scale),
             x + static_cast<int>(x1 * scale + 0.5f), y + static_cast<int>(y1 * scale + 0.5f), c);
    }
}


// The UI's usual system fonts (the same candidates as UI/UiKit); smooth, anti-aliased text.
struct TtFont
{
    bool                       ok = false;
    std::vector<unsigned char> data;
    stbtt_fontinfo             info{};
};

const TtFont& Font()
{
    static const TtFont f = [] {
        TtFont t;
        for (const char* path : {"Fonts/ui.ttf", "C:/Windows/Fonts/segoeui.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                                 "/usr/share/fonts/TTF/DejaVuSans.ttf"})
        {
            std::ifstream in(path, std::ios::binary);
            if (!in) continue;
            t.data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            if (!t.data.empty() && stbtt_InitFont(&t.info, t.data.data(), stbtt_GetFontOffsetForIndex(t.data.data(), 0)))
            {
                t.ok = true;
                break;
            }
        }
        return t;
    }();
    return f;
}

float TtWidth(const TtFont& f, float size, const std::string& text)
{
    const float sc = stbtt_ScaleForPixelHeight(&f.info, size);
    float x = 0.0f;
    for (char ch : text)
    {
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&f.info, static_cast<unsigned char>(ch), &adv, &lsb);
        x += static_cast<float>(adv) * sc;
    }
    return x;
}

// Anti-aliased line, centred on cx, top at y, `v` = grey level 0..255.
void TtCentred(std::vector<uint32_t>& px, uint32_t w, uint32_t h, const TtFont& f, int cx, int y, float size,
               const std::string& text, int v)
{
    const float sc = stbtt_ScaleForPixelHeight(&f.info, size);
    int ascent = 0, descent = 0, gap = 0;
    stbtt_GetFontVMetrics(&f.info, &ascent, &descent, &gap);
    const float baseline = static_cast<float>(y) + static_cast<float>(ascent) * sc;
    float x = static_cast<float>(cx) - TtWidth(f, size, text) * 0.5f;
    std::vector<unsigned char> bmp;
    for (char ch : text)
    {
        const int cp = static_cast<unsigned char>(ch);
        const float fx = x - std::floor(x);
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        stbtt_GetCodepointBitmapBoxSubpixel(&f.info, cp, sc, sc, fx, 0.0f, &x0, &y0, &x1, &y1);
        const int bw = x1 - x0, bh = y1 - y0;
        if (bw > 0 && bh > 0)
        {
            bmp.assign(static_cast<size_t>(bw) * static_cast<size_t>(bh), 0);
            stbtt_MakeCodepointBitmapSubpixel(&f.info, bmp.data(), bw, bh, bw, sc, sc, fx, 0.0f, cp);
            for (int j = 0; j < bh; ++j)
                for (int i = 0; i < bw; ++i)
                {
                    const int dx = static_cast<int>(std::floor(x)) + x0 + i;
                    const int dy = static_cast<int>(baseline) + y0 + j;
                    if (dx < 0 || dy < 0 || dx >= static_cast<int>(w) || dy >= static_cast<int>(h)) continue;
                    const uint32_t a = bmp[static_cast<size_t>(j) * static_cast<size_t>(bw) + static_cast<size_t>(i)];
                    const uint32_t g = (static_cast<uint32_t>(v) * a + 127) / 255;     // over black
                    uint32_t& d = px[static_cast<size_t>(dy) * w + static_cast<size_t>(dx)];
                    const uint32_t old = d & 0xFFu;
                    const uint32_t nv = std::min<uint32_t>(255u, old + g);
                    d = Rgba(nv, nv, nv);
                }
        }
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&f.info, cp, &adv, &lsb);
        x += static_cast<float>(adv) * sc;
    }
}

} // namespace

void DrawScreen(std::vector<uint32_t>& px, uint32_t w, uint32_t h, const ScreenState& s)
{
    const uint32_t black = Rgba(0, 0, 0), white = Rgba(255, 255, 255), grey = Rgba(150, 150, 150);
    px.assign(static_cast<size_t>(w) * h, black);
    const int W = static_cast<int>(w), H = static_cast<int>(h);

    // Black and white: a bordered frame holding console-block segments (each a tall block, 1 wide
    // by 2 high like a terminal cell), 80% of the screen wide. The caption goes over it, the
    // name of the shader being built and a count under it.
    const int t = std::max(2, H / 540);                               // border thickness
    const int pad = 2 * t;                                            // frame to blocks
    const int blockH = std::max(16, H / 30);
    const int blockW = blockH / 2;
    const int gap = std::max(2, blockW / 3);
    const int pitch = blockW + gap;
    const int count = std::max(10, (W * 4 / 5 - 2 * (t + pad) + gap) / pitch);   // blocks that fit in 80% of the width
    const int innerW = count * pitch - gap;
    const int fw = innerW + 2 * (t + pad), fh = blockH + 2 * (t + pad);
    const int fx0 = (W - fw) / 2, fy0 = (H - fh) / 2;
    const int bx0 = fx0 + t + pad, by0 = fy0 + t + pad;
    const int bh = fh;                                                // (text placement below uses the frame)
    Fill(px, w, h, fx0, fy0, fx0 + fw, fy0 + fh, white);              // the border
    Fill(px, w, h, fx0 + t, fy0 + t, fx0 + fw - t, fy0 + fh - t, black);
    // Blocks are shared out by difficulty: each step owns a run of blocks proportional to its
    // weight. Built steps are white, the step being built is grey (at least one block).
    const int lit = std::clamp(static_cast<int>(s.before * static_cast<float>(count) + 0.5f), 0, count);
    const int cur = std::clamp(std::max(1, static_cast<int>(s.share * static_cast<float>(count) + 0.5f)), 0, count - lit);
    for (int i = 0; i < count; ++i)
    {
        const int x0 = bx0 + i * pitch;
        if (i < lit)
            Fill(px, w, h, x0, by0, x0 + blockW, by0 + blockH, white);                 // built
        else if (i < lit + cur)
            Fill(px, w, h, x0, by0, x0 + blockW, by0 + blockH, grey);                  // building now
    }
    const int topY = fy0;

    const std::string name = s.lines.empty() ? std::string() : s.lines.back();
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%d / ~%d", s.done, s.expected);
    const TtFont& f = Font();
    if (f.ok)
    {
        TtCentred(px, w, h, f, W / 2, topY - static_cast<int>(static_cast<float>(H) * 0.075f), static_cast<float>(H) / 26.0f,
                  "Compiling shaders", 255);
        TtCentred(px, w, h, f, W / 2, topY + bh + static_cast<int>(static_cast<float>(H) * 0.025f), static_cast<float>(H) / 34.0f,
                  name, 255);
        TtCentred(px, w, h, f, W / 2, topY + bh + static_cast<int>(static_cast<float>(H) * 0.085f), static_cast<float>(H) / 48.0f,
                  buf, 150);
    }
    else
    {
        // No system font found: the built-in blocky one.
        const int scale = std::max(2, H / 270);
        const int lineH = 12 * scale;
        auto centred = [&](int y, int sc, const std::string& text, uint32_t c) {
            char line[256];
            std::snprintf(line, sizeof(line), "%s", text.c_str());
            Text(px, w, h, (W - stb_easy_font_width(line) * sc) / 2, y, sc, text, c);
        };
        centred(topY - lineH * 2 - lineH / 2, scale + 1, "COMPILING SHADERS", white);
        centred(topY + bh + lineH / 2, scale + 1, name, white);
        centred(topY + bh + lineH / 2 + lineH * 2, scale, buf, grey);
    }
}

} // namespace bhr::boot
