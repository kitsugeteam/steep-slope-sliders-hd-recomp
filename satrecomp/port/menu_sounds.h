// SPDX-License-Identifier: GPL-3.0-only
// The menu's sounds: WAV files in the folder menu_sounds beside the program, the player's own (none there: a silent
// menu). What to play is told from what the menu showed at the last pass of the frontend's loop and what it shows now,
// whichever way it was worked (the keys, a gamepad, the mouse).
#pragma once

#include "../recomp-common/menu.h"
#include "mono_sound.h"

#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace port {

class MenuSounds {
public:
    enum Cue { None = -1, Move, Edge, Change, Screen, Appear, Ask, Leave, Back, Count };

    void Load() {
        static const char *const kFiles[Count] = {"curseur", "curseur_fort", "valider", "ecran_ouvre", "menu_apparait", "question", "sortie_enregistre", "annuler"};
        const char *base = SDL_GetBasePath();
        const SDL_AudioSpec want{SDL_AUDIO_S16, 2, 44100};
        bool any = false;
        for (int i = 0; i < Count; i++) {
            const std::string beside = std::string(base ? base : ""), file = std::string("menu_sounds/") + kFiles[i] + ".wav";
            SDL_AudioSpec spec{};
            Uint8 *data = nullptr, *made = nullptr;
            Uint32 bytes = 0;
            int madeBytes = 0;
            // (those of the player's own console first, kept with the saves: an update leaves them there)
            if (!SDL_LoadWAV((beside + "saves/" + file).c_str(), &spec, &data, &bytes) && !SDL_LoadWAV((beside + file).c_str(), &spec, &data, &bytes)) {
                continue;
            }
            if (SDL_ConvertAudioSamples(&spec, data, static_cast<int>(bytes), &want, &made, &madeBytes)) {
                const int16_t *from = reinterpret_cast<const int16_t *>(made);
                m_sounds[static_cast<size_t>(i)].assign(from, from + madeBytes / 4 * 2);
                any = true;
            }
            SDL_free(made);
            SDL_free(data);
        }
        if (any) {
            m_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want, nullptr, nullptr);
            if (m_stream) {
                SDL_ResumeAudioStreamDevice(m_stream);
            }
        }
    }
    void Close() {
        if (m_stream) {
            SDL_DestroyAudioStream(m_stream);
            m_stream = nullptr;
        }
    }

    // Once each pass: the menu as it is now, whether a screen is shown over it, the menu's buttons pressed at this pass
    // and those held
    // (`back`: this pass, it is Back that was pressed, or the menu closed without a choice made)
    Cue Step(const recomp::Menu &menu, bool over, unsigned pressed, unsigned held, bool back) {
        const recomp::Menu::Seen now = menu.See();
        back = back || (now.page.empty() && !m_last.page.empty());
        Cue cue = Between(m_last, now, m_over, over, pressed);
        if (((back && (cue == Screen || cue == Move)) || cue == Leave) && !m_sounds[Back].empty()) {
            cue = Back; // (the console's own sound of its B button, a bubble)
        }
        m_last = now;
        m_over = over;
        if (!held) {
            m_edge = false; // (an arrow held against the end of a list says so once)
        }
        if (cue == Edge) {
            if (m_edge) {
                return None;
            }
            m_edge = true;
        }
        return cue;
    }
    // The newest takes the place of the one before, as on the console
    void Play(Cue cue, bool muted, bool mono) {
        if (cue == None || muted || !m_stream || m_sounds[static_cast<size_t>(cue)].empty()) {
            return;
        }
        std::vector<int16_t> sound = m_sounds[static_cast<size_t>(cue)];
        if (mono) {
            MixToMono(sound.data(), sound.size() / 2);
        }
        SDL_ClearAudioStream(m_stream);
        SDL_PutAudioStreamData(m_stream, sound.data(), static_cast<int>(sound.size() * sizeof(int16_t)));
        SDL_FlushAudioStream(m_stream);
    }
    static const char *Name(Cue cue) {
        static const char *const kNames[Count] = {"move", "edge", "change", "screen", "appear", "ask", "leave", "back"};
        return cue == None ? "none" : kNames[cue];
    }

private:
    using Seen = recomp::Menu::Seen;
    static Cue Between(const Seen &was, const Seen &is, bool overWas, bool over, unsigned pressed) {
        if (was.open != is.open) {
            return is.open ? Appear : Leave;
        }
        if (!is.open) {
            return None;
        }
        if (over != overWas) {
            return Screen;
        }
        if (over) {
            return None; // (the buttons pressed there are being given, not the menu's)
        }
        if (is.asked != was.asked && is.asked) {
            return Ask;
        }
        if (was.tab != is.tab) {
            return Move;
        }
        const auto words = [](std::string note) { // (a download's note counts up by itself: no sound for each figure)
            std::erase_if(note, [](char c) { return c >= '0' && c <= '9'; });
            return note;
        };
        const bool said = !is.note.empty() && is.note != was.note && (pressed || words(is.note) != words(was.note));
        if (was.confirm != is.confirm) {
            return said ? Change : Screen; // (Yes, or No)
        }
        if (was.page != is.page) {
            return Screen;
        }
        if (was.values != is.values || said) {
            return Change;
        }
        if (was.zone != is.zone || was.at != is.at) {
            return Move;
        }
        return pressed && !was.asked ? Edge : None;
    }

    std::array<std::vector<int16_t>, Count> m_sounds;
    SDL_AudioStream *m_stream = nullptr;
    Seen m_last;
    bool m_over = false, m_edge = false;
};

} // namespace port
