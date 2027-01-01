// SPDX-License-Identifier: GPL-3.0-only
// The menu's button held (a gamepad's Select): held a second it opens the menu, or closes it, without waiting to be let
// go. Meanwhile, once it is no short press any more, a word and a bar that fills say so (hud.h, SetHudHold).
#pragma once

#include <algorithm>
#include <cstdint>
#include <utility>

namespace port {

class MenuHold {
public:
    static constexpr uint64_t kWhole = 1000, kShownFrom = 200, kFadeIn = 120, kTap = 350; // (milliseconds)

    // Each pass: the time, whether the button is down, and whether it may do anything now. True once per hold
    bool Step(uint64_t now, bool down, bool allowed) {
        if (!down) {
            m_tapped = m_tapped || (m_down && !m_spent && m_held < kTap);
            m_down = m_spent = false;
            m_held = 0;
            return false;
        }
        if (!m_down) {
            m_down = true;
            m_from = now;
        }
        if (!allowed) {
            m_spent = true; // (let go of first)
        }
        m_held = m_spent ? 0 : now - m_from;
        if (m_held < kWhole) {
            return false;
        }
        m_spent = true;
        m_held = 0;
        return true;
    }
    // A short press, let go of since the last call
    bool TakeTap() {
        return std::exchange(m_tapped, false);
    }
    // How much of the bar is filled, and how strongly the word and the bar show (0: not at all)
    float Filled() const {
        return m_held <= kShownFrom ? 0 : std::min(static_cast<float>(m_held - kShownFrom) / static_cast<float>(kWhole - kShownFrom), 1.0f);
    }
    float Strength() const {
        return m_held <= kShownFrom ? 0 : std::min(static_cast<float>(m_held - kShownFrom) / static_cast<float>(kFadeIn), 1.0f);
    }

private:
    bool m_down = false, m_spent = false, m_tapped = false;
    uint64_t m_from = 0, m_held = 0;
};

} // namespace port
