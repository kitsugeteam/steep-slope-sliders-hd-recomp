// SPDX-License-Identifier: GPL-3.0-only
// The Saturn's control pad as a diagram, for Set up buttons (button_panel.h): thick white lines over black, the outline
// doubled by a thinner line inside it. Drawn, at any size: no picture. Its measures are in the pad's own units, x from
// its middle (it is the same both sides), y from the top. Header only.
#pragma once

#include "menu_console.h"

#include <array>

namespace recomp::saturn_pad {

struct Point {
    float x, y;
};
struct Round {
    float x, y, r;
};
constexpr float kWidth = 1760, kHeight = 1025; // (the whole of it, L, R and the cable too)
constexpr float kHalf = kWidth / 2;

// The buttons: X Y Z L over A B C R, as the port's slots are (L and R: where their letters go, on the shoulders)
constexpr std::array<Round, 8> kButtons = {{{188, 478, 64}, {326, 402, 64}, {478, 358, 64}, {-684, 178, 0},
                                            {238, 662, 84}, {404, 572, 84}, {582, 508, 84}, {684, 178, 0}}};
constexpr Round kCross = {-480, 512, 172};      // its dish
constexpr float kArm = 142, kArmHalf = 50;      // the cross in it: from its middle to an arm's end, half an arm's width
constexpr float kStartX = 0, kStartY = 628, kStartW = 190, kStartH = 74;

namespace detail {
// The right half, from the top's middle down to the bottom's
inline const std::vector<Point> &HalfBody() {
    static const std::vector<Point> p = {{0, 138},   {85, 132},  {165, 115}, {245, 95},  {345, 87},  {445, 98},  {535, 130},  {625, 195},
                                         {705, 285}, {770, 390}, {820, 510}, {848, 630}, {856, 720}, {848, 806}, {822, 874},  {775, 933},
                                         {705, 980}, {620, 1003}, {545, 996}, {465, 965}, {365, 912}, {265, 862}, {165, 822}, {85, 802}, {0, 796}};
    return p;
}
inline const std::vector<Point> &Shoulder() {
    static const std::vector<Point> p = {{420, 110}, {455, 45}, {520, 18}, {610, 48}, {710, 128}, {790, 232}, {812, 290}, {775, 330}, {690, 330}, {560, 200}};
    return p;
}
// A smooth closed line through the points
inline std::vector<Point> Smooth(const std::vector<Point> &p) {
    std::vector<Point> out;
    const size_t n = p.size();
    for (size_t i = 0; i < n; i++) {
        const Point a = p[(i + n - 1) % n], b = p[i], c = p[(i + 1) % n], d = p[(i + 2) % n];
        for (int s = 0; s < 12; s++) {
            const float t = s / 12.0f, t2 = t * t, t3 = t2 * t;
            const auto one = [&](float w, float x, float y, float z) {
                return 0.5f * (2 * x + (y - w) * t + (2 * w - 5 * x + 4 * y - z) * t2 + (3 * x - w - 3 * y + z) * t3);
            };
            out.push_back({one(a.x, b.x, c.x, d.x), one(a.y, b.y, c.y, d.y)});
        }
    }
    return out;
}
inline std::vector<Point> Body() {
    std::vector<Point> all = HalfBody();
    for (size_t i = HalfBody().size() - 1; i-- > 1;) {
        all.push_back({-HalfBody()[i].x, HalfBody()[i].y});
    }
    return Smooth(all);
}
} // namespace detail

// The diagram without its buttons, made once for a size and kept: how white each pixel is, how much of it the pad covers
class Drawing {
public:
    // Its top left corner at x, y; `scale`: a unit's pixels
    void Draw(const text::Canvas &canvas, float x, float y, float scale, text::Color lines, text::Color body) {
        const int w = static_cast<int>(std::ceil(kWidth * scale)), h = static_cast<int>(std::ceil(kHeight * scale));
        if (w != m_w || h != m_h || scale != m_scale) {
            Make(w, h, scale);
        }
        const int left = static_cast<int>(std::lround(x)), top = static_cast<int>(std::lround(y));
        for (int py = std::max(0, -top); py < h && top + py < canvas.height; py++) {
            for (int px = std::max(0, -left); px < w && left + px < canvas.width; px++) {
                const size_t at = static_cast<size_t>(py) * w + px;
                if (m_body[at] == 255 && (m_line[at] == 0 || m_line[at] == 255)) { // (nearly all of it: one colour or the other)
                    const text::Color c = m_line[at] ? lines : body;
                    canvas.pixels[static_cast<size_t>(top + py) * canvas.width + left + px] = 0xFF000000u | c.b << 16 | c.g << 8 | c.r;
                    continue;
                }
                if (m_body[at]) {
                    menu_console::Put(canvas, left + px, top + py, body, m_body[at] / 255.0f);
                }
                if (m_line[at]) {
                    menu_console::Put(canvas, left + px, top + py, lines, m_line[at] / 255.0f);
                }
            }
        }
    }

private:
    // How far each pixel is from the closed line, up to `reach` (minus inside it)
    std::vector<float> Distance(const std::vector<Point> &line, float reach) const {
        std::vector<float> d(static_cast<size_t>(m_w) * m_h, reach);
        std::vector<uint8_t> in(d.size());
        const size_t n = line.size();
        std::vector<Point> p(n);
        for (size_t i = 0; i < n; i++) {
            p[i] = {(line[i].x + kHalf) * m_scale, line[i].y * m_scale};
        }
        for (size_t i = 0; i < n; i++) {
            const Point a = p[i], b = p[(i + 1) % n];
            const float dx = b.x - a.x, dy = b.y - a.y, len = std::max(dx * dx + dy * dy, 1e-6f);
            const int x0 = std::max(0, static_cast<int>(std::min(a.x, b.x) - reach)), x1 = std::min(m_w - 1, static_cast<int>(std::max(a.x, b.x) + reach));
            const int y0 = std::max(0, static_cast<int>(std::min(a.y, b.y) - reach)), y1 = std::min(m_h - 1, static_cast<int>(std::max(a.y, b.y) + reach));
            for (int y = y0; y <= y1; y++) {
                for (int x = x0; x <= x1; x++) {
                    const float qx = x + 0.5f - a.x, qy = y + 0.5f - a.y, t = std::clamp((qx * dx + qy * dy) / len, 0.0f, 1.0f);
                    float &at = d[static_cast<size_t>(y) * m_w + x];
                    at = std::min(at, std::hypot(qx - t * dx, qy - t * dy));
                }
            }
        }
        for (int y = 0; y < m_h; y++) {
            std::vector<float> cuts;
            for (size_t i = 0; i < n; i++) {
                const Point a = p[i], b = p[(i + 1) % n];
                if ((a.y > y + 0.5f) != (b.y > y + 0.5f)) {
                    cuts.push_back(a.x + (y + 0.5f - a.y) / (b.y - a.y) * (b.x - a.x));
                }
            }
            std::sort(cuts.begin(), cuts.end());
            for (size_t i = 0; i + 1 < cuts.size(); i += 2) {
                for (int x = std::max(0, static_cast<int>(std::ceil(cuts[i] - 0.5f))); x < m_w && x + 0.5f < cuts[i + 1]; x++) {
                    float &at = d[static_cast<size_t>(y) * m_w + x];
                    at = -at;
                }
            }
        }
        return d;
    }
    void Make(int w, int h, float scale) {
        m_w = w, m_h = h, m_scale = scale;
        m_line.assign(static_cast<size_t>(w) * h, 0);
        m_body.assign(m_line.size(), 0);
        // (no line thinner than a pixel, however small)
        const float thick = std::max(20 * scale, 2.0f), gap = std::max(11 * scale, 1.5f), thin = std::max(8 * scale, 1.0f);
        const float reach = thick + gap + thin + 2;
        const auto body = Distance(detail::Body(), reach);
        std::vector<Point> right = detail::Smooth(detail::Shoulder()), left = right;
        for (Point &q : left) {
            q.x = -q.x;
        }
        const auto rightD = Distance(right, reach), leftD = Distance(left, reach);
        const auto within = [](float d) { return std::clamp(0.5f - d, 0.0f, 1.0f); };
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                const size_t at = static_cast<size_t>(y) * w + x;
                const float ux = (x + 0.5f) / scale - kHalf, uy = (y + 0.5f) / scale;
                float line = 0, cover = 0;
                // The cable: three lines side by side, fading away upwards; the sleeve it leaves the pad by, in rings
                if (uy < 145) {
                    const float fade = std::clamp(uy / 45, 0.0f, 1.0f);
                    if (uy < 62) {
                        const float a = std::fabs(ux);
                        line = std::max(within((std::fabs(a - 25) - 5) * scale), within((a - 5) * scale)) * fade;
                    } else {
                        const float ring = std::fabs(std::fmod(uy - 62, 26.0f) - 9) - 8;
                        line = within(std::max(ring, std::fabs(ux) - 44 - (uy - 62) * 0.12f) * scale);
                    }
                    cover = std::max(cover, within((std::fabs(ux) - 50) * scale) * fade);
                }
                // L and R behind the body, a gap between
                const float shoulder = std::min(rightD[at], leftD[at]), s = within(shoulder);
                cover = std::max(cover, s);
                line = std::max(line * (1 - s), s - within(shoulder + thick * 0.7f));
                const float over = within(body[at] - gap);
                line *= 1 - over;
                cover = std::max(cover, over);
                const float d = body[at];
                line = std::max(line, within(d) - within(d + thick));
                line = std::max(line, within(d + thick + gap) - within(d + thick + gap + thin));
                // The cross's dish, doubled as the outline is
                const float dish = (std::hypot(ux - kCross.x, uy - kCross.y) - kCross.r) * scale;
                line = std::max(line, within(dish) - within(dish + thin * 1.2f));
                line = std::max(line, within(dish - gap - thin) - within(dish - gap));
                m_line[at] = static_cast<uint8_t>(std::lround(line * 255));
                m_body[at] = static_cast<uint8_t>(std::lround(cover * 255));
            }
        }
    }
    int m_w = 0, m_h = 0;
    float m_scale = 0;
    std::vector<uint8_t> m_line, m_body;
};

} // namespace recomp::saturn_pad
