// SPDX-License-Identifier: GPL-3.0-only
// The tabbed menu's window look drawn as a mid-nineties console's own settings screens: glowing bands over black, saturated
// panels in a lavender frame, a taupe and yellow cursor, shiny balls. What it is made of; the sizes and colours are
// menu_look.h's, the drawing menu.cpp's. All of it is drawn, at any size: no pictures. Header only.
#pragma once

#include "menu_look.h"

namespace recomp::menu_console {
using menu_look::Look;
using text::Canvas;
using text::Color;

inline Color Mix(Color a, Color b, float t) {
    const auto one = [t](uint8_t x, uint8_t y) { return static_cast<uint8_t>(std::lround(x + (y - x) * t)); };
    return {one(a.r, b.r), one(a.g, b.g), one(a.b, b.b), one(a.a, b.a)};
}

// (red and blue together, as one number: most of the picture is drawn over several times, in 4K at that)
inline uint32_t Blend(uint32_t under, uint32_t rb, uint32_t g, uint32_t a) {
    const uint32_t keep = 256 - a;
    return 0xFF000000u | (((under & 0xFF00FF) * keep + rb * a) >> 8 & 0xFF00FF) | (((under & 0xFF00) * keep + g * a) >> 8 & 0xFF00);
}
inline uint32_t Weight(float alpha) { // 0 to 255, as 0 to 256
    const uint32_t a = static_cast<uint32_t>(alpha + 0.5f);
    return a + (a >> 7);
}
inline void Put(const Canvas &canvas, int x, int y, Color c, float cover = 1) {
    const uint32_t a = Weight(c.a * std::clamp(cover, 0.0f, 1.0f));
    if (a) {
        uint32_t &at = canvas.pixels[static_cast<size_t>(y) * canvas.width + x];
        at = Blend(at, static_cast<uint32_t>(c.b) << 16 | c.r, static_cast<uint32_t>(c.g) << 8, a);
    }
}
// A row of one colour from x0 to x1
inline void Row(const Canvas &canvas, int x0, int x1, int y, Color c) {
    const uint32_t a = Weight(c.a), rb = static_cast<uint32_t>(c.b) << 16 | c.r, g = static_cast<uint32_t>(c.g) << 8;
    uint32_t *row = canvas.pixels + static_cast<size_t>(y) * canvas.width;
    for (int x = std::max(x0, 0); x < std::min(x1, canvas.width); x++) {
        row[x] = Blend(row[x], rb, g, a);
    }
}

// How much of the pixel is in the rectangle with corners rounded by r (smooth at the corners)
inline float Inside(float px, float py, float w, float h, float r) {
    const float dx = std::max({r - px, px - (w - r), 0.0f}), dy = std::max({r - py, py - (h - r), 0.0f});
    return dx > 0 && dy > 0 ? std::clamp(r - std::sqrt(dx * dx + dy * dy) + 0.5f, 0.0f, 1.0f) : 1.0f;
}

struct Box {
    int x, y, w, h;
    Box(float fx, float fy, float fw, float fh)
        : x(static_cast<int>(std::lround(fx))), y(static_cast<int>(std::lround(fy))), w(static_cast<int>(std::lround(fw))), h(static_cast<int>(std::lround(fh))) {}
};

// Every pixel of the box that is on the canvas: each(px, py, the pixel's middle from the box's corner)
template <typename Each>
inline void Over(const Canvas &canvas, const Box &box, Each each) {
    for (int py = std::max(box.y, 0); py < std::min(box.y + box.h, canvas.height); py++) {
        for (int px = std::max(box.x, 0); px < std::min(box.x + box.w, canvas.width); px++) {
            each(px, py, px - box.x + 0.5f, py - box.y + 0.5f);
        }
    }
}

// From `top` to `bottom` down the box, its corners rounded by r
inline void Shade(const Canvas &canvas, float x, float y, float w, float h, float r, Color top, Color bottom) {
    const Box box(x, y, w, h);
    r = std::min({r, box.w / 2.0f, box.h / 2.0f});
    const int corner = static_cast<int>(std::ceil(r));
    for (int row = std::max(0, -box.y); row < box.h && box.y + row < canvas.height; row++) {
        const Color c = Mix(top, bottom, (row + 0.5f) / box.h);
        const int ends = row < corner || row >= box.h - corner ? std::min(corner, box.w / 2) : 0;
        for (int i = 0; i < ends; i++) {
            const float cover = Inside(i + 0.5f, row + 0.5f, static_cast<float>(box.w), static_cast<float>(box.h), r);
            for (const int px : {box.x + i, box.x + box.w - 1 - i}) {
                if (px >= 0 && px < canvas.width) {
                    Put(canvas, px, box.y + row, c, cover);
                }
            }
        }
        Row(canvas, box.x + ends, box.x + box.w - ends, box.y + row, c);
    }
}

// A frame of thickness t inside the box; with `inner`, a thin dark line just inside it
inline void Frame(const Canvas &canvas, float x, float y, float w, float h, float r, float t, Color c, Color inner = {0, 0, 0, 0}, float line = 0) {
    const Box box(x, y, w, h);
    r = std::min({r, box.w / 2.0f, box.h / 2.0f});
    t = std::max(1.0f, std::round(t));
    const float bw = static_cast<float>(box.w), bh = static_cast<float>(box.h), full = t + (inner.a ? std::max(1.0f, std::round(line)) : 0);
    const auto within = [&](float fx, float fy, float by) {
        return fx < by || fy < by || fx > bw - by || fy > bh - by ? 0.0f : Inside(fx - by, fy - by, bw - 2 * by, bh - 2 * by, std::max(r - by, 0.0f));
    };
    const int edge = std::min(static_cast<int>(std::ceil(full + r)), box.w), deep = static_cast<int>(std::ceil(full));
    const auto each = [&](int px, int py, float fx, float fy) {
        const float in = within(fx, fy, t);
        if (inner.a) {
            Put(canvas, px, py, inner, in - within(fx, fy, full));
        }
        Put(canvas, px, py, c, Inside(fx, fy, bw, bh, r) - in);
    };
    for (int row = std::max(0, -box.y); row < box.h && box.y + row < canvas.height; row++) {
        // (its top and bottom rows whole, only the two ends of the others)
        const bool whole = row < deep || row >= box.h - deep || 2 * edge >= box.w;
        for (int i = 0; i < box.w; i++) {
            if (!whole && i == edge) {
                i = box.w - edge;
            }
            if (box.x + i >= 0 && box.x + i < canvas.width) {
                each(box.x + i, box.y + row, i + 0.5f, row + 0.5f);
            }
        }
    }
}

// Bands of light across the box: one every `period`, `high` high, of strength `one` and `two` in turn, fading over `fade`
// of the width at both ends
inline void Bands(const Canvas &canvas, float x, float y, float w, float h, Color c, float period, float high, float one, float two, float fade,
                  float from = 0) {
    const Box box(x, y, w, h);
    std::vector<float> across(static_cast<size_t>(std::max(box.w, 0)));
    for (int i = 0; i < box.w; i++) {
        const float at = (i + 0.5f) / box.w, s = std::clamp(std::min(at, 1 - at) / fade, 0.0f, 1.0f);
        across[static_cast<size_t>(i)] = s * s * (3 - 2 * s);
    }
    for (int row = std::max(0, -box.y); row < box.h && box.y + row < canvas.height; row++) {
        const float at = (row + 0.5f - from) / period, which = std::floor(at), off = std::fabs(at - which - 0.5f) * period;
        if (off >= high / 2) {
            continue;
        }
        const float glow = std::cos(off / high * 3.14159265f), light = glow * glow * (static_cast<int>(which) % 2 == 0 ? one : two);
        // (no corners to mind: the light is all but gone at the ends)
        const uint32_t rb = static_cast<uint32_t>(c.b) << 16 | c.r, g = static_cast<uint32_t>(c.g) << 8;
        const float strength = light * c.a;
        uint32_t *to = canvas.pixels + static_cast<size_t>(box.y + row) * canvas.width;
        for (int i = std::max(0, -box.x); i < box.w && box.x + i < canvas.width; i++) {
            to[box.x + i] = Blend(to[box.x + i], rb, g, Weight(strength * across[static_cast<size_t>(i)]));
        }
    }
}

// A panel of colour: from top to bottom, bands of light between its rows (the first `from` below its top), its frame
inline void Panel(const Canvas &canvas, const Look &look, float x, float y, float w, float h, Color top, Color bottom, Color band, float from) {
    const float u = look.u;
    Shade(canvas, x, y, w, h, 5 * u, top, bottom);
    Bands(canvas, x, y, w, h, band, look.rowHeight, look.rowHeight * 0.62f, 0.30f, 0.30f, 0.10f, from - look.rowHeight / 2);
    Frame(canvas, x, y, w, h, 5 * u, 2 * u, look.frame, look.frameInner, u);
}

// The bar of what is chosen
inline void Cursor(const Canvas &canvas, const Look &look, float x, float y, float w, float h, bool danger = false) {
    Shade(canvas, x, y, w, h, 4 * look.u, danger ? look.dangerFill : look.focusFill, danger ? look.dangerLow : look.focusLow);
    Frame(canvas, x, y, w, h, 4 * look.u, 2 * look.u, look.accent);
}

// A shiny ball
inline void Ball(const Canvas &canvas, float x, float y, float size, Color c) {
    const Box box(x, y, size, size);
    const float half = box.w / 2.0f;
    Over(canvas, box, [&](int px, int py, float fx, float fy) {
        const float dx = (fx - half) / half, dy = (fy - half) / half, d = std::sqrt(dx * dx + dy * dy);
        const float light = std::clamp(0.30f + 0.75f * (std::sqrt(std::max(1 - d * d, 0.0f)) * 0.75f - dx * 0.30f - dy * 0.45f), 0.0f, 1.25f);
        const float shine = 0.9f * std::exp(-((dx + 0.36f) * (dx + 0.36f) + (dy + 0.42f) * (dy + 0.42f)) / 0.055f);
        const float below = 0.22f * std::exp(-((dx - 0.25f) * (dx - 0.25f) + (dy - 0.55f) * (dy - 0.55f)) / 0.10f);
        const float rim = 1 - 0.65f * std::clamp((d - 0.86f) / 0.14f, 0.0f, 1.0f);
        const auto one = [&](uint8_t v) {
            float to = v * light;
            to += (255 - to) * shine;
            to += (255 - to) * below;
            return static_cast<uint8_t>(std::clamp(to * rim, 0.0f, 255.0f));
        };
        Put(canvas, px, py, {one(c.r), one(c.g), one(c.b), c.a}, (1 - d) * half + 0.5f);
    });
}

// A full arrow, to the left (dir -1) or the right (1), with its shadow
inline void Arrow(const Canvas &canvas, float x, float y, float size, int dir, Color c) {
    const float off = std::max(1.0f, size / 14);
    const Box box(x, y, size + off + 1, size + off + 1);
    const auto cover = [&](float fx, float fy) {
        int in = 0;
        for (int s = 0; s < 16; s++) {
            const float ax = (fx - 0.375f + 0.25f * (s & 3)) / size, ay = (fy - 0.375f + 0.25f * (s >> 2)) / size;
            const float along = dir < 0 ? (ax - 0.22f) / 0.56f : (0.78f - ax) / 0.56f; // (0 at the point, 1 at the back)
            in += along >= 0 && along <= 1 && std::fabs(ay - 0.5f) <= 0.38f * along;
        }
        return in / 16.0f;
    };
    Over(canvas, box, [&](int px, int py, float fx, float fy) {
        Put(canvas, px, py, {0, 0, 0, 150}, cover(fx - off, fy - off));
        Put(canvas, px, py, c, cover(fx, fy));
    });
}

// A star of five points: an achievement's
inline void Star(const Canvas &canvas, float x, float y, float size, Color c) {
    const float off = std::max(1.0f, size / 14);
    const Box box(x, y, size + off + 1, size + off + 1);
    // (its five axes, from the middle to the points; the edge goes from a point, at 0.5 from the middle, to a hollow, at 0.23)
    constexpr float kAxes[5][2] = {{0, -1}, {0.9510565f, -0.3090170f}, {0.5877853f, 0.8090170f}, {-0.5877853f, 0.8090170f}, {-0.9510565f, -0.3090170f}};
    constexpr float hx = 0.23f * 0.8090170f, hy = 0.23f * 0.5877853f;
    const auto cover = [&](float fx, float fy) {
        int in = 0;
        for (int s = 0; s < 16; s++) {
            const float ax = (fx - 0.375f + 0.25f * (s & 3)) / size - 0.5f, ay = (fy - 0.375f + 0.25f * (s >> 2)) / size - 0.54f;
            float px = -1; // (along the nearest axis, and aside from it)
            for (const auto &axis : kAxes) {
                px = std::max(px, ax * axis[0] + ay * axis[1]);
            }
            const float py = std::sqrt(std::max(ax * ax + ay * ay - px * px, 0.0f));
            in += (px - 0.5f) * hy - py * (hx - 0.5f) <= 0;
        }
        return in / 16.0f;
    };
    Over(canvas, box, [&](int px, int py, float fx, float fy) {
        Put(canvas, px, py, {0, 0, 0, 150}, cover(fx - off, fy - off));
        const float light = std::clamp(1.18f - 0.5f * fy / size, 0.0f, 1.15f); // (lighter at the top)
        const auto one = [&](uint8_t v) { return static_cast<uint8_t>(std::min(v * light, 255.0f)); };
        Put(canvas, px, py, {one(c.r), one(c.g), one(c.b), c.a}, cover(fx, fy));
    });
}

// A switch
inline void Switch(const Canvas &canvas, const Look &look, float x, float y, float w, float h, bool on, bool chosen) {
    const Color track = on ? look.trackOn : look.track;
    Shade(canvas, x, y, w, h, h / 2, track, track);
    Frame(canvas, x, y, w, h, h / 2, 1.5f * look.u, chosen ? look.accent : look.frame);
    const float ball = h - 4 * look.u;
    Ball(canvas, on ? x + w - ball - 2 * look.u : x + 2 * look.u, y + 2 * look.u, ball, on ? look.ballOn : look.ballOff);
}

} // namespace recomp::menu_console
