// SPDX-License-Identifier: GPL-3.0-only
// What keeps the game at full speed, and so its sound whole, on a slower machine. The picture's Resolution on Automatic: as
// fine as the screen and with smooth edges, and a step less each time the graphics card is seen not to keep up for a while.
// Smooth edges are given up last: without them the picture looks made of blocks, far more than with fewer lines.
// When it is the processor, the frames run ahead (Port::RunAhead) are left out. What was settled on is kept in settings.ini,
// for that screen's size. After a minute at full speed one step finer is tried (a loading, or something else, may have kept the
// machine busy); once one so taken back has had to be given up, no more.
// The sound is what tells best: at 97% of full speed the picture looks right, and the sound runs out every second or two.
#pragma once

#include "../recomp-common/settings.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

namespace port {

struct Quality {
    uint32_t lines; // the most lines the picture is drawn with (0: the screen's)
    int edges;      // smooth edges: 2 whole, 1 lighter (hardly seen, a quarter less work), 0 none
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
            m_failed = std::max(atoi(settings.get("picture", "auto_failed").c_str()), 0);
            if (atoi(settings.get("picture", "auto_rule").c_str()) != kRule) { // (settled by a version that drew more slowly)
                m_level = m_failed = 0;
                m_plain = false;
            }
        }
    }
    // As the player chose Automatic again: from the finest
    void Again() {
        if (m_level || m_failed) {
            m_level = m_failed = 0;
            Keep();
        }
        m_climbed = false;
        Rest();
    }
    Quality Now(int screenLines) {
        // (for a second at least: at the start the window is not yet as large as the screen, and what was settled would be lost)
        m_other = screenLines > 0 && screenLines != m_screen ? m_other + 1 : 0;
        if (m_other > 60 || (m_other && !m_screen)) {
            m_other = 0;
            m_screen = screenLines;
            m_level = m_failed = 0;
            m_climbed = false;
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
        m_good = 0;
        m_dry = -1;
    }
    // A frame shown at `now`, of `frameNs`, that took the processor `workNs`; `picture`: the resolution may go down;
    // `waitNs`: how long showing it waited, which is for the graphics card when that cannot keep up;
    // `dry`: how often the sound has run out since the start
    void Frame(uint64_t now, double frameNs, double workNs, double waitNs, bool picture, bool ahead, int dry) {
        if (!m_from || now - m_last > 1'500'000'000ull) {
            m_from = m_last = now;
            m_frames = 0;
            m_work = m_wait = 0;
            m_dry = -1;
            return;
        }
        m_last = now;
        m_frames++;
        m_work += std::min(workNs, 1.5 * frameNs); // (one long wait, a file read, says nothing of the rest)
        m_wait += std::min(waitNs, 1.5 * frameNs);
        const double passed = static_cast<double>(now - m_from);
        if (passed < 1e9) {
            return;
        }
        const double share = m_frames * frameNs / passed; // (1: at full speed)
        const double work = m_work / m_frames / frameNs;
        const bool card = m_wait / m_frames / frameNs > 0.3; // (the graphics card the cause, before the speed even falls)
        m_from = 0;
        if (m_warm < 2) { // (the first seconds, after a start or a stop, are not the machine's usual ones)
            m_warm++;
            return;
        }
        const bool out = m_dry >= 0 && dry > m_dry;
        m_dry = dry;
        // (a second in three is enough to be heard: a good one only takes away a part of a bad one)
        m_slow = out || card || share < 0.985 ? m_slow + 1 : std::max(m_slow - 0.34, 0.0);
        m_good = m_slow > 0 ? 0 : m_good + 1;
        if (picture && m_level && !m_failed && m_good >= 60) {
            m_level = Finer(m_level);
            m_climbed = true;
            m_good = m_warm = 0;
            m_dry = -1;
            fprintf(stderr, "speed: a minute at full speed: %u lines, edges %d from here\n", kSteps[m_level].lines, kSteps[m_level].edges);
            Keep();
            return;
        }
        if (m_slow < (share < 0.9 || card || m_stepped ? 2 : 3)) {
            return;
        }
        int to = m_level;
        // (half as much to draw: what comes later in the run is heavier, and one step at a time was a stutter each time)
        do { // (a step that is no smaller on this screen is passed by; one seen not to be enough too, but for a step so taken back)
            to++;
        } while (to <= kLast && (Same(to) || (!m_climbed && kCost[to] > Cost() * share * 0.5 && to < kLast - 1)));
        const bool canShrink = picture && to <= kLast;
        // (busy for half of the frame: a smaller picture alone would not help, and a handheld's two share the same power)
        if (ahead && !m_plain && ((work > 0.5 && !card) || !canShrink)) {
            m_plain = true;
            fprintf(stderr, "speed: %.0f%% of full speed, the processor busy %.0f%% of a frame: no frames run ahead from here\n", share * 100, work * 100);
        } else if (canShrink && (work <= 0.75 || to < kLast)) { // (the processor the likely cause: no use in the worst picture)
            m_level = to;
            m_failed += m_climbed ? 1 : 0;
            fprintf(stderr, "speed: %.0f%% of full speed, the processor busy %.0f%% of a frame: at most %u lines, edges %d from here\n", share * 100, work * 100,
                    kSteps[to].lines, kSteps[to].edges);
        } else {
            return;
        }
        m_slow = 0;
        m_warm = 1;
        m_dry = -1;
        m_stepped = true;
        Keep();
    }

private:
    static constexpr Quality kSteps[] = {{0, 2}, {1080, 2}, {900, 1}, {720, 1}, {720, 0}, {540, 0}};
    static constexpr double kCost[] = {1.25, 1, 0.65, 0.39, 0.25, 0.16}; // (the card's time)
    static constexpr int kLast = 5, kRule = 3; // (kRule: another number when the steps or what they cost change)
    bool Same(int step) const { // (no smaller than the screen)
        // (1080 on a screen of 1920 x 1200: what is drawn there is no higher)
        return kSteps[step].lines && kSteps[step].edges == 2 && static_cast<int>(kSteps[step].lines) * 10 / 9 >= m_screen;
    }
    double Cost() const {
        return m_level ? kCost[m_level] : std::max(m_screen / 1080.0 * m_screen / 1080.0, 1.0);
    }
    int Finer(int step) const {
        do {
            step--;
        } while (step > 0 && Same(step));
        return step;
    }
    void Keep() const {
        if (m_path.empty()) {
            return;
        }
        recomp::Ini settings(m_path);
        settings.load();
        settings.set("picture", "auto_step", std::to_string(m_level));
        settings.set("picture", "auto_plain", m_plain ? "1" : "0");
        settings.set("picture", "auto_screen", std::to_string(m_screen));
        settings.set("picture", "auto_failed", std::to_string(m_failed));
        settings.set("picture", "auto_rule", std::to_string(kRule));
        settings.save();
    }
    std::string m_path;
    int m_level = 0, m_screen = 0, m_frames = 0, m_warm = 0, m_failed = 0, m_good = 0, m_dry = -1, m_other = 0;
    bool m_climbed = false, m_stepped = false, m_plain = false;
    uint64_t m_from = 0, m_last = 0;
    double m_work = 0, m_wait = 0, m_slow = 0;
};

} // namespace port
