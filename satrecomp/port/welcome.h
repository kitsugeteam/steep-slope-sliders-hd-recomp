// SPDX-License-Identifier: GPL-3.0-only
// Told once as the game starts, right after its makers' logos (runtime/game.h, Game::logosDone): Select, held, opens the
// settings. In the menu's own look (recomp-common/menu_console.h). The game stands still meanwhile; any button goes on.
// The same in every one of the Saturn ports: only the game's name changes. Header only.
#pragma once

#include "system_font.h"

#include "../recomp-common/menu_console.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace port {

class Welcome {
public:
    static constexpr uint64_t kLasts = 6000, kFade = 300; // (milliseconds)

    bool IsOpen() const {
        return m_from != 0;
    }
    bool Told() const {
        return m_told;
    }
    void Start(uint64_t now) {
        m_told = true;
        m_from = std::max<uint64_t>(now, 1);
        m_until = m_from + kLasts;
    }
    // A button: it goes, fading
    void Leave(uint64_t now) {
        m_until = std::min(m_until, std::max(now, m_from + kFade) + kFade);
    }
    // Select is being held: it stays until that is over
    void Stay(uint64_t now) {
        m_until = std::max(m_until, now + 2 * kFade);
    }
    void Close() {
        m_from = 0;
    }
    bool Over(uint64_t now) const {
        return now >= m_until;
    }

    // `filled`: how long Select has been held, 0 to 1 (whole: the menu opens)
    void Draw(std::vector<uint32_t> &pixels, int width, int height, uint64_t now, float filled) {
        namespace console = recomp::menu_console;
        if (m_width != width || m_height != height) {
            m_width = width;
            m_height = height;
            m_still.assign(static_cast<size_t>(width) * static_cast<size_t>(height), 0xFF000000u);
            Still(recomp::text::Canvas{m_still.data(), width, height});
        }
        pixels = m_still;
        const recomp::text::Canvas to{pixels.data(), width, height};
        const recomp::menu_look::Look look = recomp::menu_look::WindowLook(width, height, Font(height) != nullptr);
        const float u = look.u, x = Left(width, u) + kEdge * u, y = Top(height, u) + kBarAt * u, w = (kWide - 2 * kEdge) * u;
        console::Shade(to, x, y, w, 14 * u, 7 * u, look.track, look.track);
        if (filled > 0) {
            console::Shade(to, x + 2 * u, y + 2 * u, std::max(10 * u, (w - 4 * u) * std::min(filled, 1.0f)), 10 * u, 5 * u, look.accent, look.changed);
        }
        console::Frame(to, x, y, w, 14 * u, 7 * u, 1.5f * u, look.frame, look.frameInner, u);
        const uint64_t in = now - m_from, left = m_until > now ? m_until - now : 0;
        const uint32_t keep = static_cast<uint32_t>(std::min<uint64_t>({in, left, kFade}) * 256 / kFade);
        if (keep < 256) {
            for (uint32_t &p : pixels) {
                p = 0xFF000000u | ((p & 0xFF00FF) * keep >> 8 & 0xFF00FF) | ((p & 0xFF00) * keep >> 8 & 0xFF00);
            }
        }
    }

private:
    static constexpr float kWide = 620, kHigh = 330, kHead = 46, kEdge = 34, kBarAt = 232; // (in 720ths of the height)

    static float Left(int width, float u) {
        return std::round((static_cast<float>(width) - kWide * u) / 2);
    }
    static float Top(int height, float u) {
        return std::round((static_cast<float>(height) - kHigh * u) / 2);
    }
    static const recomp::MenuFont *Font(int height) {
        return height >= 400 ? SystemFont() : nullptr;
    }
    // What does not move
    static void Still(const recomp::text::Canvas &to) {
        namespace console = recomp::menu_console;
        const recomp::MenuFont *font = Font(to.height);
        const recomp::menu_look::Look look = recomp::menu_look::WindowLook(to.width, to.height, font != nullptr);
        const float u = look.u, x = Left(to.width, u), y = Top(to.height, u), w = kWide * u, h = kHigh * u, middle = x + w / 2;
        const recomp::menu_look::Type type{to, font, {0, 0, 0, 170}, std::max(1.0f, std::round(1.5f * u))};
        const auto dot = [&](float size) { return font ? size * u : look.dot; };
        const auto centred = [&](float at, float size, recomp::text::Color c, const std::string &s) { type.Draw(middle - type.Width(s, size) / 2, at, size, c, s); };
        const float full = static_cast<float>(to.width), high = static_cast<float>(to.height);
        console::Bands(to, 0, 0, full, high, look.streak, 74 * u, 46 * u, 0.30f, 0.16f, 0.10f);
        console::Shade(to, x, y, w, h, 8 * u, look.list, look.listLow);
        console::Bands(to, x, y + kHead * u, w, h - kHead * u, look.listStreak, 42 * u, 27 * u, 0.42f, 0.24f, 0.16f);
        console::Shade(to, x, y, w, kHead * u, 8 * u, look.plate, look.plateLow);
        console::Bands(to, x, y, w, kHead * u, look.streak, kHead * u, kHead * u * 0.8f, 0.55f, 0.55f, 0.30f);
        to.Fill(x, y + kHead * u, w, std::max(1.0f, std::round(1.5f * u)), look.frame);
        console::Frame(to, x, y, w, h, 8 * u, 2 * u, look.frame, look.frameInner, u);
        centred(y + 14 * u, dot(2.7f), look.value, "SETTINGS");
        // HOLD, and the button as the gamepad has it
        const float big = dot(5.6f), key = dot(4.4f), gap = 22 * u, row = y + 86 * u, keyHigh = 58 * u;
        const float keyWide = type.Width("SELECT", key) + 56 * u, all = type.Width("HOLD", big) + gap + keyWide, from = middle - all / 2;
        type.Draw(from, row + (keyHigh - 7 * big) / 2, big, look.accent, "HOLD");
        const float at = from + type.Width("HOLD", big) + gap;
        console::Shade(to, at, row, keyWide, keyHigh, keyHigh / 2, look.chrome, look.chromeLow);
        console::Frame(to, at, row, keyWide, keyHigh, keyHigh / 2, 2 * u, look.frame, look.frameInner, u);
        const recomp::menu_look::Type ink{to, font};
        ink.Draw(at + (keyWide - ink.Width("SELECT", key)) / 2, row + (keyHigh - 7 * key) / 2, key, look.onAccent, "SELECT");
        centred(y + 172 * u, dot(3.2f), look.textColor, "for one second to open the settings.");
        centred(y + 268 * u, dot(2.2f), look.dim, "On a keyboard, press Esc.  Any other button: start the game.");
    }

    bool m_told = false;
    uint64_t m_from = 0, m_until = 0;
    int m_width = 0, m_height = 0;
    std::vector<uint32_t> m_still;
};

} // namespace port
