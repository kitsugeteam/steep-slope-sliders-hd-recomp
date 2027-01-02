// SPDX-License-Identifier: GPL-3.0-only
// When in its time a frame is shown. A game that draws every second or third field leaves most of the work to one frame in two:
// shown as soon as it is done, one comes late and the next early, and what moves seems to tremble though none is missed. Each is
// shown as long after its start as the longest of the last ones took, so that they come evenly.
#pragma once

#include <algorithm>
#include <cstdint>

namespace port {

class EvenShow {
public:
    // A frame ready, `took` after it was to start: how long after its start to show it (ns)
    double Ready(double took, double frameNs) {
        m_took[m_at++ % kLast] = std::max(took, 0.0);
        const int count = static_cast<int>(std::min<uint64_t>(m_at, kLast));
        double sorted[kLast];
        std::copy(m_took, m_took + count, sorted);
        // (the longest few in a hundred left out: a file read, a loading)
        const int place = count * 94 / 100 - (count == kLast ? 0 : 1);
        std::nth_element(sorted, sorted + std::max(place, 0), sorted + count);
        // (not the whole of the frame: the next one has to start in time)
        const double wanted = std::min(sorted[std::max(place, 0)] + 0.3e6, frameNs * 0.94);
        // (little by little: a change all at once would be seen)
        m_hold = std::clamp(wanted, m_hold - 0.02e6, m_hold + 0.25e6);
        return m_hold;
    }
    void Rest() {
        m_at = 0;
    }
    double Hold() const {
        return m_hold;
    }

private:
    static constexpr int kLast = 96;
    double m_took[kLast] = {}, m_hold = 0;
    uint64_t m_at = 0;
};

} // namespace port
