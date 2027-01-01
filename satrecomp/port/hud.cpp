// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of satrecomp: https://github.com/tmcleroy/satrecomp
// The readout over the picture (hud.h).
#include "hud.h"

#include "game.h"
#include "system_font.h"
#include "../recomp-common/menu_console.h"
#include "../recomp-common/text.h"

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <utility>

namespace port {

namespace {
    std::string g_note;
    uint64_t g_noteSerial = 0;
    std::vector<satrecomp::HudLine> g_portLines;

    struct Rgba {
        uint8_t r, g, b, a;
    };
    constexpr Rgba kPanel{20, 22, 30, 215}, kWhite{255, 255, 255, 255};

    // A picture drawn on with alpha (what is under may itself be see-through)
    struct Layer {
        uint32_t *pixels;
        int width, height;

        void Put(int x, int y, Rgba c) const {
            uint32_t &pixel = pixels[static_cast<size_t>(y) * width + x];
            const uint32_t underAlpha = pixel >> 24, alpha = c.a + underAlpha * (255 - c.a) / 255;
            if (alpha == 0) {
                return;
            }
            const auto mix = [&](uint32_t under, uint32_t over) { return (over * c.a + under * underAlpha * (255 - c.a) / 255) / alpha; };
            pixel = (alpha << 24) | (mix((pixel >> 16) & 0xFF, c.b) << 16) | (mix((pixel >> 8) & 0xFF, c.g) << 8) | mix(pixel & 0xFF, c.r);
        }
        void Rect(float x, float y, float w, float h, Rgba c) const {
            const int x0 = std::max(0, static_cast<int>(x)), y0 = std::max(0, static_cast<int>(y));
            const int x1 = std::min(width, static_cast<int>(x + w)), y1 = std::min(height, static_cast<int>(y + h));
            for (int py = y0; py < y1; py++) {
                for (int px = x0; px < x1; px++) {
                    Put(px, py, c);
                }
            }
        }
        void Text(float x, float y, float dot, Rgba c, const std::string &s) const {
            for (size_t i = 0; i < s.size(); i++, x += recomp::text::kCharWidth * dot) {
                unsigned ch = static_cast<unsigned char>(s[i]);
                if (ch < 32 || ch > 126) {
                    ch = '?';
                }
                const uint8_t *glyph = recomp::text::kFont[ch - 32];
                for (int column = 0; column < 5; column++) {
                    for (int row = 0; row < 8; row++) {
                        if (glyph[column] & (1 << row)) {
                            Rect(x + column * dot, y + row * dot, dot, dot, c);
                        }
                    }
                }
            }
        }
        // (clipped to the box given, the panel a diagram's circle is on)
        void Circle(float cx, float cy, float radius, float line, bool filled, Rgba c, int left, int top, int right, int bottom) const {
            const int x0 = std::max(static_cast<int>(cx - radius - 1), left), x1 = std::min(static_cast<int>(cx + radius + 2), right);
            const int y0 = std::max(static_cast<int>(cy - radius - 1), top), y1 = std::min(static_cast<int>(cy + radius + 2), bottom);
            for (int py = y0; py < y1; py++) {
                for (int px = x0; px < x1; px++) {
                    const float dx = static_cast<float>(px) + 0.5f - cx, dy = static_cast<float>(py) + 0.5f - cy;
                    const float distance = std::sqrt(dx * dx + dy * dy);
                    if (distance <= radius && (filled || distance >= radius - line)) {
                        Put(px, py, c);
                    }
                }
            }
        }
    };
} // namespace

void SetHudNote(const std::string &text) {
    if (text != g_note) {
        g_note = text;
        g_noteSerial++;
    }
}
void SetHudPortLines(const std::vector<satrecomp::HudLine> &lines) {
    if (lines != g_portLines) {
        g_portLines = lines;
        g_noteSerial++;
    }
}
namespace {
    std::function<void(uint32_t *, int, int)> g_panel;
} // namespace

void SetHudPanel(std::function<void(uint32_t *pixels, int width, int height)> panel) {
    g_panel = std::move(panel);
    g_noteSerial++;
}

void HudPanelChanged() {
    g_noteSerial++;
}

namespace {
    const recomp::FrameTimeGraph *g_frameTime = nullptr;
    uint64_t g_frameTimeMade = 0; // (its bars when last told of)
} // namespace

void SetHudFrameTime(const recomp::FrameTimeGraph *graph) {
    const uint64_t made = graph ? graph->Made() : 0;
    if (graph != g_frameTime || made != g_frameTimeMade) {
        g_frameTime = graph;
        g_frameTimeMade = made;
        g_noteSerial++;
    }
}

namespace {
    float g_holdFilled = 0, g_holdStrength = 0;

    void DrawHold(const Layer &layer) {
        const float u = static_cast<float>(layer.height) / 720.0f, x = std::round(21 * u);
        // (under a line of text already in that corner)
        const auto there = [](const satrecomp::HudLine &line) { return !line.text.empty() && line.x < 0.15f && line.y < 0.08f; };
        const bool taken = std::any_of(g_portLines.begin(), g_portLines.end(), there) || std::any_of(satrecomp::Hud().begin(), satrecomp::Hud().end(), there);
        const float top = std::round((taken ? 66 : 14) * u);
        const auto alpha = [](float of) { return static_cast<uint8_t>(std::lround(of * 255 * g_holdStrength)); };
        static const char kWord[] = "Settings";
        const uint8_t strong = alpha(0.85f), shade = alpha(0.65f);
        float wide = 0;
        const recomp::MenuFont *font = SystemFont();
        if (font && layer.height >= 400) {
            const float size = 16 * u, off = std::max(1.0f, std::round(1.5f * u));
            wide = font->Width(kWord, size);
            font->Draw(layer.pixels, layer.width, layer.height, x + off, top + off, size, static_cast<uint32_t>(shade) << 24, kWord);
            font->Draw(layer.pixels, layer.width, layer.height, x, top, size, static_cast<uint32_t>(strong) << 24 | 0xFCF6F6u, kWord);
        } else {
            const float dot = std::max(1.0f, std::round(2 * u));
            wide = recomp::text::TextWidth(kWord, dot);
            layer.Text(x + dot, top + dot, dot, {0, 0, 0, shade}, kWord);
            layer.Text(x, top, dot, {246, 246, 252, strong}, kWord);
        }
        wide = std::round(wide);
        const float y = top + std::round(22 * u), thick = std::max(1.0f, std::round(3 * u)), full = std::round(wide * g_holdFilled);
        layer.Rect(x + full, y, wide - full, thick, {0, 0, 0, alpha(0.35f)});
        layer.Rect(x, y, full, thick, {246, 246, 252, strong});
    }
} // namespace

void SetHudHold(float filled, float strength) {
    if (filled != g_holdFilled || strength != g_holdStrength) {
        g_holdFilled = filled;
        g_holdStrength = strength;
        g_noteSerial++;
    }
}
bool HudHoldShown() {
    return g_holdStrength > 0;
}

namespace {
    bool OverlayShown() {
        const satrecomp::Game &game = satrecomp::TheGame();
        return game.overlay && game.overlayShown && game.overlayShown();
    }

    struct Toast {
        std::string about, title, text;
        uint64_t from = 0; // (0: not shown yet)
    };
    constexpr uint64_t kToastTime = 5500, kToastShort = 3000, kToastFade = 200;
    std::deque<Toast> g_toasts;
    bool g_toastSound = false;
    int g_toastStrength = 0; // (of 8)

    // At the top right, as one of the menu's panels (recomp-common/menu_console.h): its frame, its bands of light, the star on
    // a violet plate, and over it what it is about. It slides in from the side.
    void DrawToast(const Layer &layer, const Toast &toast) {
        namespace console = recomp::menu_console;
        const float u = static_cast<float>(layer.height) / 720.0f, strength = static_cast<float>(g_toastStrength) / 8.0f;
        const recomp::MenuFont *font = layer.height >= 400 ? SystemFont() : nullptr;
        const recomp::menu_look::Look look = recomp::menu_look::WindowLook(layer.width, layer.height, font != nullptr);
        const float plate = 58 * u, gap = 13 * u, head = 25 * u, most = 330 * u;
        const float titleDot = font ? 2.75f * u : look.dot, textDot = font ? 2.05f * u : look.dot, headDot = font ? 1.75f * u : look.dot;
        std::vector<uint32_t> pixels(1);
        const auto type = [&](const recomp::text::Canvas &canvas) { return recomp::menu_look::Type{canvas, font, {0, 0, 0, 170}, std::max(1.0f, std::round(1.5f * u))}; };
        const recomp::text::Canvas none{pixels.data(), 1, 1};
        std::vector<std::string> rows = type(none).Wrap(toast.text, textDot, most);
        rows.resize(std::min<size_t>(rows.size(), 3));
        const std::string title = type(none).Fit(toast.title, titleDot, most);
        float inner = std::max(type(none).Width(title, titleDot), 210 * u);
        for (const std::string &row : rows) {
            inner = std::max(inner, type(none).Width(row, textDot));
        }
        const float body = std::max(plate, 27 * u + 19 * u * static_cast<float>(rows.size())) + 2 * gap;
        const int w = static_cast<int>(std::lround(std::min(inner, most) + plate + 3 * gap)), h = static_cast<int>(std::lround(head + body));
        // (made apart, whole, then put over the picture as strong as it is now, its corners cut)
        pixels.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0xFF000000u);
        const recomp::text::Canvas to{pixels.data(), w, h};
        const float fw = static_cast<float>(w), fh = static_cast<float>(h);
        console::Shade(to, 0, 0, fw, fh, 0, look.list, look.listLow);
        console::Bands(to, 0, head, fw, body, look.listStreak, 30 * u, 19 * u, 0.42f, 0.24f, 0.16f);
        console::Shade(to, 0, 0, fw, head, 0, look.plate, look.plateLow);
        console::Bands(to, 0, 0, fw, head, look.streak, head, head * 0.8f, 0.55f, 0.55f, 0.30f);
        to.Fill(0, head, fw, std::max(1.0f, std::round(1.5f * u)), look.frame);
        console::Frame(to, 0, 0, fw, fh, 6 * u, 2 * u, look.frame, look.frameInner, u);
        type(to).Draw(gap, (head - 7 * headDot) / 2 - u, headDot, look.value, toast.about);
        const float top = head + (body - plate) / 2;
        console::Shade(to, gap, top, plate, plate, 5 * u, look.plate, look.plateLow);
        console::Frame(to, gap, top, plate, plate, 5 * u, 1.5f * u, look.frame, look.frameInner, u);
        console::Star(to, gap + 9 * u, top + 8 * u, plate - 18 * u, {255, 206, 48, 255});
        const float left = plate + 2 * gap, high = 25 * u + 19 * u * static_cast<float>(rows.size());
        float y = head + (body - high) / 2;
        type(to).Draw(left, y, titleDot, look.accent, title);
        y += 26 * u;
        for (const std::string &row : rows) {
            type(to).Draw(left, y, textDot, look.textColor, row);
            y += 19 * u;
        }
        const int x0 = static_cast<int>(std::lround(static_cast<float>(layer.width) - fw - 26 * u + (1 - strength) * 46 * u)), y0 = static_cast<int>(std::lround(24 * u));
        for (int py = 0; py < h && y0 + py < layer.height; py++) {
            for (int px = std::max(0, -x0); px < w && x0 + px < layer.width; px++) {
                const uint32_t c = pixels[static_cast<size_t>(py) * static_cast<size_t>(w) + static_cast<size_t>(px)];
                const float cover = console::Inside(static_cast<float>(px) + 0.5f, static_cast<float>(py) + 0.5f, fw, fh, 6 * u) * strength;
                layer.Put(x0 + px, y0 + py, {static_cast<uint8_t>(c), static_cast<uint8_t>(c >> 8), static_cast<uint8_t>(c >> 16), static_cast<uint8_t>(std::lround(cover * 250))});
            }
        }
    }
} // namespace

void AddAchievementToast(const std::string &title, const std::string &text) {
    g_toasts.push_back({"ACHIEVEMENT UNLOCKED", title, text, 0});
}
void AddUpdateToast(const std::string &title, const std::string &text) {
    g_toasts.push_back({"NEW VERSION", title, text, 0});
}
bool TakeAchievementSound() {
    return std::exchange(g_toastSound, false);
}
void StepHudToasts() {
    if (g_toasts.empty()) {
        return;
    }
    const uint64_t now = SDL_GetTicks();
    if (!g_toasts.front().from) {
        g_toasts.front().from = now + 1;
        g_toastSound = true;
    }
    const uint64_t since = now + 1 - g_toasts.front().from;
    const uint64_t time = g_toasts.size() > 1 ? kToastShort : kToastTime; // (others wait)
    int strength = 0;
    if (since < time) {
        strength = static_cast<int>(std::min<uint64_t>(8, 1 + std::min(since, time - since) * 8 / kToastFade));
    } else {
        g_toasts.pop_front();
    }
    if (strength != g_toastStrength) {
        g_toastStrength = strength;
        g_noteSerial++;
    }
}
bool HudToastShown() {
    return g_toastStrength > 0 && !g_toasts.empty();
}

uint64_t HudShownSerial() {
    const satrecomp::Game &game = satrecomp::TheGame();
    const uint64_t overlay = OverlayShown() && game.overlaySerial ? game.overlaySerial() | 1 : 0;
    return (satrecomp::HudSerial() + g_noteSerial) ^ overlay * 0x9E3779B97F4A7C15ull;
}
bool HudShows() {
    return OverlayShown() || g_panel || HudToastShown() || g_holdStrength > 0 || g_frameTime || !g_note.empty() || !g_portLines.empty() || !satrecomp::Hud().empty() || !satrecomp::HudCircles().empty() || satrecomp::TheHudDiagram().width > 0;
}

void DrawHud(uint32_t *pixels, int width, int height) {
    const Layer layer{pixels, width, height};
    if (OverlayShown()) {
        satrecomp::TheGame().overlay(pixels, width, height);
    }
    // A font dot is a pixel of a 240-line picture
    const float d = std::max(static_cast<float>(height) / 240.0f, 1.0f);
    const float thin = std::max(d * 0.6f, 1.0f); // (an outline's width)

    // Circles over the picture (see-through where filled, so that what they lie over still shows)
    for (const satrecomp::HudCircle &circle : satrecomp::HudCircles()) {
        layer.Circle(circle.x * static_cast<float>(width), circle.y * static_cast<float>(height), std::max(circle.radius * static_cast<float>(height), 1.5f), thin,
                     circle.filled, {circle.r, circle.g, circle.b, static_cast<uint8_t>(circle.filled ? 120 : 255)}, 0, 0, width, height);
    }

    // The diagram, on its panel
    const satrecomp::HudDiagram &diagram = satrecomp::TheHudDiagram();
    const int diagramWidth = static_cast<int>(diagram.width * static_cast<float>(height)), diagramHeight = static_cast<int>(diagram.height * static_cast<float>(height));
    if (diagramWidth > 0 && diagramHeight > 0 && diagramWidth <= width && diagramHeight <= height) {
        const int at = static_cast<int>(diagram.x * static_cast<float>(width));
        const int left = std::clamp(diagram.align < 0 ? at : diagram.align > 0 ? at - diagramWidth : at - diagramWidth / 2, 0, width - diagramWidth);
        const int top = std::clamp(static_cast<int>(diagram.y * static_cast<float>(height)), 0, height - diagramHeight);
        layer.Rect(static_cast<float>(left), static_cast<float>(top), static_cast<float>(diagramWidth), static_cast<float>(diagramHeight), kPanel);
        const float sx = static_cast<float>(diagramWidth) / diagram.unitsWide, sy = static_cast<float>(diagramHeight) / diagram.unitsHigh;
        for (const satrecomp::HudCircle &circle : diagram.circles) {
            layer.Circle(static_cast<float>(left) + circle.x * sx, static_cast<float>(top + diagramHeight) - circle.y * sy, std::max(circle.radius * sx, 1.0f), thin, circle.filled,
                         {circle.r, circle.g, circle.b, 255}, left, top, left + diagramWidth, top + diagramHeight);
        }
    }

    // The lines, each on a panel of its own
    std::vector<satrecomp::HudLine> lines = satrecomp::Hud();
    if (!g_note.empty()) {
        lines.push_back({0.5f, 0.02f, 0, g_note});
    }
    lines.insert(lines.end(), g_portLines.begin(), g_portLines.end());
    const float pad = 3 * d;
    for (const satrecomp::HudLine &line : lines) {
        if (line.text.empty()) {
            continue;
        }
        const float w = recomp::text::TextWidth(line.text.c_str(), d) + 2 * pad, h = 8 * d + 2 * pad;
        const float at = line.x * static_cast<float>(width);
        const float x = std::clamp(line.align < 0 ? at : line.align > 0 ? at - w : at - w / 2, 0.0f, std::max(static_cast<float>(width) - w, 0.0f));
        const float y = std::clamp(line.y * static_cast<float>(height), 0.0f, std::max(static_cast<float>(height) - h, 0.0f));
        layer.Rect(x, y, w, h, kPanel);
        layer.Text(x + pad, y + pad, d, kWhite, line.text);
    }
    if (g_frameTime) {
        // (drawn small, then each of its dots as large as the lines' and its box as see-through as theirs)
        constexpr int kW = recomp::FrameTimeGraph::kSmallWidth, kH = recomp::FrameTimeGraph::kSmallHeight;
        constexpr uint32_t kBehind = 0xFF000000u | kPanel.b << 16 | kPanel.g << 8 | kPanel.r;
        std::vector<uint32_t> dots(static_cast<size_t>(kW) * kH, kBehind);
        g_frameTime->DrawSmall({dots.data(), kW, kH}, 0, 0, 255);
        const float left = static_cast<float>(width) - (kW + 2) * d, top = 2 * d;
        for (int y = 0; y < kH; y++) {
            for (int x = 0; x < kW; x++) {
                const uint32_t c = dots[static_cast<size_t>(y) * kW + static_cast<size_t>(x)];
                // (from edge to edge in whole pixels, so that no two dots lie over each other or leave a gap)
                const float x0 = std::floor(left + static_cast<float>(x) * d), x1 = std::floor(left + static_cast<float>(x + 1) * d);
                const float y0 = std::floor(top + static_cast<float>(y) * d), y1 = std::floor(top + static_cast<float>(y + 1) * d);
                layer.Rect(x0, y0, x1 - x0, y1 - y0,
                           c == kBehind ? kPanel : Rgba{static_cast<uint8_t>(c), static_cast<uint8_t>(c >> 8), static_cast<uint8_t>(c >> 16), 255});
            }
        }
    }
    if (g_holdStrength > 0) {
        DrawHold(layer);
    }
    if (HudToastShown()) {
        DrawToast(layer, g_toasts.front());
    }
    if (g_panel) {
        g_panel(pixels, width, height); // (over the rest)
    }
}

} // namespace port
