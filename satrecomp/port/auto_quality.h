// SPDX-License-Identifier: GPL-3.0-only
// What keeps the game at full speed, and so its sound whole, on a slower machine. The picture's Resolution on Automatic: as
// fine as the screen and with smooth edges, and a step less each time the graphics card is seen not to keep up for a while.
// When it is the processor, the frames run ahead (Port::RunAhead) are left out. What was settled on is kept in settings.ini,
// for that screen's size.
#pragma once

#include "../recomp-common/settings.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

namespace port {

struct Quality {
    uint32_t lines; // the most lines the picture is drawn with (0: the screen's)
    bool fine;      // smooth edges
};

class AutoQuality {
public:
    void Load(const std::string &settingsPath) {
        m_path = settingsPath;
        if (!m_path.empty()) {
            recomp::Ini settings(m_path);
            settings.load();
            m_level = std::clamp(atoi(settings.get("picture", "auto_step").c_str()), 0, kLast);
            m_plain = atoi(settings.get("picture", "auto_plain").c_str()) != 0;
            m_screen = atoi(settings.get("picture", "auto_screen").c_str());
        }
    }
    // As the player chose Automatic again: from the finest
    void Again() {
        if (m_level) {
            m_level = 0;
            Keep();
        }
        Rest();
    }
    Quality Now(int screenLines) {
        if (screenLines > 0 && screenLines != m_screen) {
            m_screen = screenLines;
            m_level = 0;
            Rest();
        }
        return kSteps[m_level];
    }
    // The processor cannot keep up with the frames run ahead
    bool Plain() const {
        return m_plain;
    }
    void SetPlain(bool plain) {
        if (plain != m_plain) {
            m_plain = plain;
            Keep();
        }
    }
    // The menu open, the game stopped: what follows is counted anew
    void Rest() {
        m_from = 0;
        m_slow = 0;
        m_warm = 0;
    }
    // A frame shown at `now`, of `frameNs`, that took the processor `workNs`; `picture`: the resolution may go down
    void Frame(uint64_t now, double frameNs, double workNs, bool picture, bool ahead) {
        if (!m_from || now - m_last > 1'500'000'000ull) {
            m_from = m_last = now;
            m_frames = 0;
            m_work = 0;
            return;
        }
        m_last = now;
        m_frames++;
        m_work += std::min(workNs, 1.5 * frameNs); // (one long wait, a file read, says nothing of the rest)
        const double passed = static_cast<double>(now - m_from);
        if (passed < 1e9) {
            return;
        }
        const double share = m_frames * frameNs / passed; // (1: at full speed)
        const double work = m_work / m_frames / frameNs;
        m_from = 0;
        if (m_warm < 2) { // (the first seconds, after a start or a stop, are not the machine's usual ones)
            m_warm++;
            return;
        }
        m_slow = share < 0.96 ? m_slow + 1 : 0;
        if (m_slow < (share < 0.6 || m_stepped ? 2 : 3)) {
            return;
        }
        int to = m_level;
        do { // (a step that is no smaller on this screen is passed by)
            to++;
        } while (to <= kLast && ((kSteps[to].lines && static_cast<int>(kSteps[to].lines) * 11 / 10 >= m_screen) || (share < 0.35 && to < kLast && to < m_level + 2)));
        const bool canShrink = picture && to <= kLast;
        // (busy most of the frame: a smaller picture would not help)
        if (ahead && !m_plain && (work > 0.75 || !canShrink)) {
            m_plain = true;
            fprintf(stderr, "speed: %.0f%% of full speed, the processor busy %.0f%% of a frame: no frames run ahead from here\n", share * 100, work * 100);
        } else if (canShrink && work <= 0.75) { // (the processor the cause: a smaller picture would only be a worse one)
            m_level = to;
            fprintf(stderr, "speed: %.0f%% of full speed, the processor busy %.0f%% of a frame: at most %u lines%s from here\n", share * 100, work * 100, kSteps[to].lines,
                    kSteps[to].fine ? "" : ", edges as they are");
        } else {
            return;
        }
        m_slow = 0;
        m_stepped = true;
        Keep();
    }

private:
    static constexpr Quality kSteps[] = {{0, true}, {0, false}, {1080, false}, {900, false}, {720, false}, {540, false}};
    static constexpr int kLast = 5;
    void Keep() const {
        if (m_path.empty()) {
            return;
        }
        recomp::Ini settings(m_path);
        settings.load();
        settings.set("picture", "auto_step", std::to_string(m_level));
        settings.set("picture", "auto_plain", m_plain ? "1" : "0");
        settings.set("picture", "auto_screen", std::to_string(m_screen));
        settings.save();
    }
    std::string m_path;
    int m_level = 0, m_screen = 0, m_frames = 0, m_slow = 0, m_warm = 0;
    bool m_stepped = false, m_plain = false;
    uint64_t m_from = 0, m_last = 0;
    double m_work = 0;
};

} // namespace port
