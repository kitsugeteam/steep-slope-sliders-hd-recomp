// SPDX-License-Identifier: GPL-3.0-only
// The sound kept in hand between the game, which makes a frame's worth at a time, and the sound card, which takes it by pieces
// of its own size, at times of its own. Too little in hand, and the card finds nothing: a click, and another each time.
// How much is needed is learnt from the card itself (Asked, on its thread): what it takes at once, and each time it was short.
// The sound is played a hair faster or slower (half a hundredth at most, not heard) so that what is in hand stays as wanted.
#pragma once

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <vector>

namespace port {

class SoundReserve {
public:
    static constexpr int kRate = 44100, kFrameBytes = 4;
    void Follow(SDL_AudioStream *stream) {
        m_stream = stream;
        SDL_SetAudioStreamGetCallback(stream, &SoundReserve::Asked, this);
    }
    // Before a frame's sound is put: silence first when the card was left short, or at the start
    void Before() {
        // (the game stood still, a screen of the program's own or a loading: the card was left short, but not by being late)
        const uint64_t now = SDL_GetTicksNS();
        const bool stood = m_before && now - m_before > 250'000'000ull;
        m_before = now;
        const int shorts = m_shorts.load();
        const bool first = m_wanted == 0;
        if (first) {
            m_wanted = 40;
        } else if (shorts != m_seen && !stood) {
            m_wanted = std::min(m_wanted + 20, 160);
            m_shortAt = now;
        } else if (m_wanted > 80 && now - m_shortAt > 20'000'000'000ull) { // (what made it late is over: no more delay than needed)
            m_wanted -= 10;
            m_shortAt = now;
        }
        const int piece = m_piece.load() * 1000 / (kRate * kFrameBytes);
        m_wanted = std::max(m_wanted, std::min(piece * 2, 160));
        const int held = Held();
        if (first || shorts != m_seen) {
            const int lacks = std::max(m_wanted - held, 0);
            const std::vector<int16_t> none(static_cast<size_t>(lacks) * kRate / 1000 * 2);
            if (!none.empty()) {
                SDL_PutAudioStreamData(m_stream, none.data(), static_cast<int>(none.size() * sizeof(int16_t)));
            }
            m_mean = m_wanted;
        }
        m_seen = m_shorts.load();
        m_mean += (held - m_mean) * 0.02;
        const double off = std::clamp((m_mean - m_wanted) / m_wanted, -1.0, 1.0);
        SDL_SetAudioStreamFrequencyRatio(m_stream, static_cast<float>(1.0 + off * 0.005));
    }
    int Held() const { // (ms)
        return SDL_GetAudioStreamQueued(m_stream) * 1000 / (kRate * kFrameBytes);
    }
    int Shorts() const { // (times the card was left short since the start)
        return m_shorts.load();
    }
    int Wanted() const {
        return m_wanted;
    }
    // (for the log: the largest piece taken and the longest time between two since the last call, in ms)
    void Pieces(double &largest, double &apart) {
        largest = m_largest.exchange(0) * 1000.0 / (kRate * kFrameBytes);
        apart = static_cast<double>(m_apart.exchange(0)) / 1e6;
    }

private:
    static void SDLCALL Asked(void *self, SDL_AudioStream *, int more, int all) {
        auto &me = *static_cast<SoundReserve *>(self);
        const uint64_t now = SDL_GetTicksNS();
        if (me.m_last) {
            me.m_apart = std::max<uint64_t>(me.m_apart.load(), now - me.m_last);
        }
        me.m_last = now;
        me.m_largest = std::max(me.m_largest.load(), all);
        me.m_piece = std::max(me.m_piece.load(), all);
        me.m_shorts += more > 0 ? 1 : 0;
    }
    SDL_AudioStream *m_stream = nullptr;
    std::atomic<int> m_shorts{0}, m_piece{0}, m_largest{0};
    std::atomic<uint64_t> m_apart{0};
    uint64_t m_before = 0, m_shortAt = 0;
    uint64_t m_last = 0; // (the card's thread only)
    int m_seen = 0, m_wanted = 0;
    double m_mean = 0;
};

} // namespace port
