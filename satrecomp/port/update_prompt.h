// SPDX-License-Identifier: GPL-3.0-only
// Asked as the game starts, right after its makers' logos (runtime/game.h, Game::logosDone), when GitHub has a newer version
// (update.h): install it now, or later. In the menu's own look, as welcome.h; the game stands still meanwhile, and nothing is
// downloaded before the player says so. The same in every one of the Saturn ports. Header only.
#pragma once

#include "system_font.h"

#include "../recomp-common/menu.h"
#include "../recomp-common/menu_console.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace port {

class UpdatePrompt {
public:
    enum class Page { Ask, Loading, Failed };
    enum class Answer { None, Moved, Install, Leave };

    bool IsOpen() const {
        return m_from != 0;
    }
    // (asked once per start)
    bool Told() const {
        return m_told;
    }
    Page Shown() const {
        return m_page;
    }
    void Start(uint64_t now, unsigned held, const std::string &version, const std::string &own) {
        m_told = true;
        m_from = std::max<uint64_t>(now, 1);
        m_held = held;
        m_version = version;
        m_own = own;
        Show(Page::Ask, now);
    }
    void Show(Page page, uint64_t now) {
        m_page = page;
        m_pageFrom = now;
        m_choice = 0;
    }
    void Close() {
        m_from = 0;
    }
    // Each pass: the menu's buttons held (menu.h), and those pressed besides. What was held as it came, or comes in its first
    // half second (a button pressed to pass the logos), is no answer
    Answer Step(uint64_t now, unsigned held, unsigned pressed) {
        pressed |= held & ~m_held;
        m_held = held;
        if (now - m_pageFrom < kDeaf) {
            return Answer::None;
        }
        if (pressed & recomp::kMenuBack) {
            return Answer::Leave;
        }
        if (pressed & recomp::kMenuConfirm) {
            return Chosen();
        }
        const int to = pressed & recomp::kMenuLeft ? 0 : pressed & recomp::kMenuRight ? Buttons() - 1 : m_choice;
        return Choose(to);
    }
    // The mouse or a finger, at a place in the picture last drawn
    Answer Point(uint64_t now, float x, float y, bool click) {
        for (int i = 0; i < Buttons(); i++) {
            const Place at = Button(i, m_width, m_height);
            if (x >= at.x && x < at.x + at.w && y >= at.y && y < at.y + at.h) {
                const Answer moved = Choose(i);
                return click && now - m_pageFrom >= kDeaf ? Chosen() : moved;
            }
        }
        return Answer::None;
    }
    // True when the picture is not the one drawn before
    bool Draw(std::vector<uint32_t> &pixels, int width, int height, uint64_t now, int percent) {
        const uint32_t keep = static_cast<uint32_t>(std::min<uint64_t>(now - m_from, kFade) * 256 / kFade);
        const uint64_t key = keep | static_cast<uint64_t>(m_choice) << 12 | static_cast<uint64_t>(percent) << 16 | static_cast<uint64_t>(m_page) << 24;
        if (m_width == width && m_height == height && m_drawn == key && !pixels.empty()) {
            return false;
        }
        m_width = width;
        m_height = height;
        m_drawn = key;
        pixels.assign(static_cast<size_t>(width) * static_cast<size_t>(height), 0xFF000000u);
        Picture(recomp::text::Canvas{pixels.data(), width, height}, percent);
        if (keep < 256) {
            for (uint32_t &p : pixels) {
                p = 0xFF000000u | ((p & 0xFF00FF) * keep >> 8 & 0xFF00FF) | ((p & 0xFF00) * keep >> 8 & 0xFF00);
            }
        }
        return true;
    }

private:
    static constexpr uint64_t kFade = 300, kDeaf = 500;                            // (milliseconds)
    static constexpr float kWide = 620, kHigh = 330, kHead = 46, kEdge = 34, kButtonAt = 206, kButtonHigh = 50; // (in 720ths of the height)
    struct Place {
        float x, y, w, h;
    };

    int Buttons() const {
        return m_page == Page::Ask ? 2 : 1;
    }
    Answer Chosen() const {
        return m_page == Page::Ask && m_choice == 0 ? Answer::Install : Answer::Leave;
    }
    Answer Choose(int to) {
        if (to == m_choice) {
            return Answer::None;
        }
        m_choice = to;
        return Answer::Moved;
    }
    static const recomp::MenuFont *Font(int height) {
        return height >= 400 ? SystemFont() : nullptr;
    }
    Place Button(int i, int width, int height) const {
        const float u = recomp::menu_look::WindowLook(width, height, Font(height) != nullptr).u, gap = 20 * u, wide = 266 * u;
        const float all = static_cast<float>(Buttons()) * wide + static_cast<float>(Buttons() - 1) * gap;
        return {std::round((static_cast<float>(width) - all) / 2 + static_cast<float>(i) * (wide + gap)), std::round((static_cast<float>(height) - kHigh * u) / 2 + kButtonAt * u), wide,
                kButtonHigh * u};
    }
    void Picture(const recomp::text::Canvas &to, int percent) const {
        namespace console = recomp::menu_console;
        const recomp::MenuFont *font = Font(to.height);
        const recomp::menu_look::Look look = recomp::menu_look::WindowLook(to.width, to.height, font != nullptr);
        const float u = look.u, w = kWide * u, h = kHigh * u, full = static_cast<float>(to.width), high = static_cast<float>(to.height);
        const float x = std::round((full - w) / 2), y = std::round((high - h) / 2), middle = x + w / 2;
        const recomp::menu_look::Type type{to, font, {0, 0, 0, 170}, std::max(1.0f, std::round(1.5f * u))}, ink{to, font};
        const auto dot = [&](float size) { return font ? size * u : look.dot; };
        const auto centred = [&](float at, float size, recomp::text::Color c, const std::string &s) { type.Draw(middle - type.Width(s, size) / 2, at, size, c, s); };
        console::Bands(to, 0, 0, full, high, look.streak, 74 * u, 46 * u, 0.30f, 0.16f, 0.10f);
        console::Shade(to, x, y, w, h, 8 * u, look.list, look.listLow);
        console::Bands(to, x, y + kHead * u, w, h - kHead * u, look.listStreak, 42 * u, 27 * u, 0.42f, 0.24f, 0.16f);
        console::Shade(to, x, y, w, kHead * u, 8 * u, look.plate, look.plateLow);
        console::Bands(to, x, y, w, kHead * u, look.streak, kHead * u, kHead * u * 0.8f, 0.55f, 0.55f, 0.30f);
        to.Fill(x, y + kHead * u, w, std::max(1.0f, std::round(1.5f * u)), look.frame);
        console::Frame(to, x, y, w, h, 8 * u, 2 * u, look.frame, look.frameInner, u);
        centred(y + 14 * u, dot(2.7f), look.value, "UPDATE");
        std::string foot;
        const char *buttons[2] = {"Update now", "Later"};
        if (m_page == Page::Ask) {
            centred(y + 72 * u, dot(4.2f), look.accent, "VERSION " + m_version + " IS OUT");
            centred(y + 122 * u, dot(2.9f), look.textColor, "You have version " + m_own + ". Install the new one now?");
            centred(y + 158 * u, dot(2.2f), look.dim, "The game closes, updates itself and starts again. Your saves are kept.");
            foot = "Left/Right: choose   A or Enter: confirm   B or Backspace: later";
        } else if (m_page == Page::Loading) {
            centred(y + 72 * u, dot(3.6f), look.accent, "DOWNLOADING VERSION " + m_version);
            centred(y + 118 * u, dot(2.9f), look.textColor, std::to_string(percent) + "%");
            const float bx = x + kEdge * u, by = y + 158 * u, bw = (kWide - 2 * kEdge) * u;
            console::Shade(to, bx, by, bw, 14 * u, 7 * u, look.track, look.track);
            if (percent > 0) {
                console::Shade(to, bx + 2 * u, by + 2 * u, std::max(10 * u, (bw - 4 * u) * static_cast<float>(std::min(percent, 100)) / 100), 10 * u, 5 * u, look.accent, look.changed);
            }
            console::Frame(to, bx, by, bw, 14 * u, 7 * u, 1.5f * u, look.frame, look.frameInner, u);
            buttons[0] = "Play meanwhile";
            foot = "Once downloaded, the game closes, updates itself and starts again.";
        } else {
            centred(y + 78 * u, dot(3.6f), look.accent, "THE UPDATE DID NOT WORK");
            centred(y + 124 * u, dot(2.7f), look.textColor, "GitHub could not be reached, or the file was not whole.");
            centred(y + 158 * u, dot(2.2f), look.dim, "Nothing was changed. The settings, Game page, can try again.");
            buttons[0] = "Start the game";
            foot = "A or Enter: go on";
        }
        for (int i = 0; i < Buttons(); i++) {
            const Place at = Button(i, to.width, to.height);
            const bool chosen = i == m_choice;
            console::Shade(to, at.x, at.y, at.w, at.h, at.h / 2, chosen ? look.chrome : look.track, chosen ? look.chromeLow : look.track);
            console::Frame(to, at.x, at.y, at.w, at.h, at.h / 2, (chosen ? 3 : 1.5f) * u, chosen ? look.accent : look.frame, look.frameInner, u);
            const float size = dot(3.2f);
            (chosen ? ink : type).Draw(at.x + (at.w - type.Width(buttons[i], size)) / 2, at.y + (at.h - 7 * size) / 2, size, chosen ? look.onAccent : look.textColor, buttons[i]);
        }
        centred(y + 284 * u, dot(2.0f), look.dim, foot);
    }

    bool m_told = false;
    Page m_page = Page::Ask;
    int m_choice = 0, m_width = 0, m_height = 0;
    unsigned m_held = 0;
    uint64_t m_from = 0, m_pageFrom = 0, m_drawn = ~0ull;
    std::string m_version, m_own;
};

} // namespace port
