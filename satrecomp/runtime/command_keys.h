// SPDX-License-Identifier: GPL-3.0-only
// Which polygon of the game's each VDP1 command draws, for the motion between two pictures (video/motion.h).
// The game's sources note a key for a command as the game writes it to its list in work RAM; when the list is
// copied to the VDP1 the keys go with it.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace satrecomp::keys {

constexpr uint32_t kCommands = 0x80000 / 32;
inline uint32_t g_list = 0, g_listBytes = 0; // the game's list in work RAM (0: the game notes none)
struct Command {
    uint64_t key = 0;
    // A face of a 3D model: its corners as the camera sees them, before the game rounds them to pixels (x to the
    // right, y down, z away), what turns them into pixels (x * focal / z), and where the first is in the world
    bool solid = false;
    float view[4][3] = {}, focal[2] = {}, place[3] = {};
    uint8_t body = 0; // of a figure whose faces hide each other point by point, not in the game's order (1), or its shadow (2)
    uint32_t part = 0;    // the rigid part of a moving figure it belongs to (0: none), and how that part is placed before the
    float pose[12] = {};  // camera: three rows of a rotation and a shift
    float depth = 0; // how far the game says it is when it sorts what it draws (0: not known)
    uint32_t look = 0; // CMDSRCA and CMDSIZE as the game wrote them (0: not said). A list's place filled for a picture never
                       // drawn keeps its note, which is not for whatever command goes there later
};
inline std::array<Command, kCommands> g_written{}, g_drawn{};
inline size_t g_drawnTop = 0; // how much of g_drawn was ever filled
// The camera: three rows of a rotation and a shift. The game may keep something else in its place for a moment
// (a model drawn without the camera), so each face votes for what it found there
struct Camera {
    float at[12] = {};
    uint32_t faces = 0;
};
inline std::array<Camera, 32> g_cameras{};
inline float g_drawnCamera[12] = {};
// A game that sends its commands one by one (an indirect DMA through its sorting table, as Sega's SGL does) instead
// of a list in one piece: bytes from one command to the next in work RAM, and where the second of its two lists
// starts (they take turns, one picture each). It says itself what the camera of each list's picture is
inline uint32_t g_stride = 32, g_second = 0;
inline float g_listCamera[2][12] = {};
inline void NoteCamera(const float (&camera)[12]) {
    for (Camera &one : g_cameras) {
        if (one.faces && !std::equal(camera, camera + 12, one.at)) {
            continue;
        }
        std::copy(camera, camera + 12, one.at);
        one.faces++;
        return;
    }
}

inline void Note(uint32_t address, const Command &command) {
    const uint32_t at = (address & 0x07FFFFFF) - g_list;
    if (g_list && at < g_listBytes) {
        g_written[at / g_stride] = command;
    }
}

inline void PlaceIn(Command &command, const float (&camera)[12]) {
    for (int axis = 0; axis < 3 && command.solid; axis++) {
        command.place[axis] = 0;
        for (int row = 0; row < 3; row++) {
            command.place[axis] += camera[row * 4 + axis] * (command.view[0][row] - camera[row * 4 + 3]);
        }
    }
}

// One command copied into the VDP1's memory
inline void CopiedOne(uint32_t source, uint32_t target, uint32_t bytes) {
    const uint32_t at = (source & 0x07FFFFFF) - g_list, slot = target / 32;
    for (uint32_t i = slot; i < std::min(slot + (bytes + 31) / 32, kCommands); i++) {
        g_drawn[i] = {};
    }
    if (at < g_listBytes && slot < kCommands) {
        const float (&camera)[12] = g_listCamera[(source & 0x07FFFFFF) >= g_second];
        g_drawnTop = std::max<size_t>(g_drawnTop, slot + 1);
        g_drawn[slot] = g_written[at / g_stride];
        g_written[at / g_stride] = {};
        PlaceIn(g_drawn[slot], camera);
        std::copy(camera, camera + 12, g_drawnCamera);
    }
}

// A copy into the VDP1's memory (target: offset in it)
inline void Copied(uint32_t source, uint32_t target, uint32_t bytes) {
    if (g_list && g_stride != 32) {
        CopiedOne(source, target, bytes);
        return;
    }
    if (g_list && (source & 0x07FFFFFF) == g_list && target == 0) {
        g_drawnTop = kCommands;
        g_drawn = g_written;
        const Camera &most = *std::max_element(g_cameras.begin(), g_cameras.end(), [](const Camera &a, const Camera &b) { return a.faces < b.faces; });
        std::copy(most.at, most.at + 12, g_drawnCamera);
        for (Command &command : g_drawn) {
            PlaceIn(command, most.at);
        }
        g_cameras.fill({});
        g_written.fill({});
    }
}

// Frames run ahead and taken back (Port::RunAhead): what is noted here kept (false) before them, put back (true) after.
// Of a list, only as far as it was ever filled. Two places: the frame itself, and the one furthest ahead
inline void KeepNotes(bool putBack, int place = 0) {
    struct Kept {
        std::vector<Command> written, drawn;
        std::array<Camera, 32> cameras;
        float camera[12], list[2][12];
    };
    static Kept places[2];
    auto &[written, drawn, cameras, camera, list] = places[place];
    if (!g_list) {
        return;
    }
    const size_t count = std::min<size_t>(g_listBytes / g_stride + 1, kCommands), slots = g_drawnTop;
    if (putBack) {
        std::copy(written.begin(), written.end(), g_written.begin());
        std::copy(drawn.begin(), drawn.end(), g_drawn.begin());
        std::fill(g_drawn.begin() + drawn.size(), g_drawn.begin() + std::max(slots, drawn.size()), Command{});
        g_cameras = cameras;
        std::copy(camera, camera + 12, g_drawnCamera);
        std::copy(&list[0][0], &list[0][0] + 24, &g_listCamera[0][0]);
        return;
    }
    written.assign(g_written.begin(), g_written.begin() + count);
    drawn.assign(g_drawn.begin(), g_drawn.begin() + slots);
    cameras = g_cameras;
    std::copy(g_drawnCamera, g_drawnCamera + 12, camera);
    std::copy(&g_listCamera[0][0], &g_listCamera[0][0] + 24, &list[0][0]);
}

} // namespace satrecomp::keys
