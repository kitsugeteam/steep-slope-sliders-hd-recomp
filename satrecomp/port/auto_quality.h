// SPDX-License-Identifier: GPL-3.0-only
// What keeps the game at full speed, and so its sound whole, on a slower machine. The picture's Resolution on Automatic: as
// fine as the screen and with smooth edges, and a step less each time the graphics card is seen not to keep up for a while.
// Smooth edges are given up last: without them the picture looks made of blocks, far more than with fewer lines.
// When it is the processor, the frames run ahead (Port::RunAhead) are left out. What was settled on is kept in settings.ini,
// for that screen's size. After a minute at full speed, and at the next start, one step finer is tried (a loading, or something
// else, may have kept the machine busy), until a step so taken back has had to be given up twice.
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
            if (m_level && m_failed < 2) {
                m_level = Finer(m_level);
                m_climbed = true;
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
        if (screenLines > 0 && screenLines != m_screen) {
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
        m_good = m_slow || share < 0.985 ? 0 : m_good + 1;
        if (picture && m_level && m_failed < 2 && m_good >= 60) {
            m_level = Finer(m_level);
            m_climbed = true;
            m_good = m_warm = 0;
            fprintf(stderr, "speed: a minute at full speed: %u lines, edges %d from here\n", kSteps[m_level].lines, kSteps[m_level].edges);
            Keep();
            return;
        }
        if (m_slow < (share < 0.6 || m_stepped ? 2 : 3)) {
            return;
        }
        int to = m_level;
        do { // (a step that is no smaller on this screen is passed by; one seen not to be enough too, but for a step so taken back)
            to++;
        } while (to <= kLast && (Same(to) || (!m_climbed && kCost[to] > Cost() * share && to < kLast && to < m_level + 2)));
        const bool canShrink = picture && to <= kLast;
        // (busy most of the frame: a smaller picture would not help)
        if (ahead && !m_plain && (work > 0.75 || !canShrink)) {
            m_plain = true;
            fprintf(stderr, "speed: %.0f%% of full speed, the processor busy %.0f%% of a frame: no frames run ahead from here\n", share * 100, work * 100);
        } else if (canShrink && work <= 0.75) { // (the processor the cause: a smaller picture would only be a worse one)
            m_level = to;
            m_failed += m_climbed ? 1 : 0;
            fprintf(stderr, "speed: %.0f%% of full speed, the processor busy %.0f%% of a frame: at most %u lines, edges %d from here\n", share * 100, work * 100,
                    kSteps[to].lines, kSteps[to].edges);
        } else {
            return;
        }
        m_slow = 0;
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
    int m_level = 0, m_screen = 0, m_frames = 0, m_slow = 0, m_warm = 0, m_failed = 0, m_good = 0;
    bool m_climbed = false, m_stepped = false, m_plain = false;
    uint64_t m_from = 0, m_last = 0;
    double m_work = 0;
};

} // namespace port
