// SPDX-License-Identifier: GPL-3.0-only
// Pictures between the game's: a game that draws a new 3D picture every second or third field is shown with
// the polygons on their way from one picture to the next at every field. Each polygon is found again in the
// next picture by the key the game's sources gave it (runtime/command_keys.h), or, without one, by what it
// looks like and where it is. Costs the time between two of the game's pictures less one field in delay.
#pragma once
#include "frame.h"
#include <memory>

namespace satrecomp::video {

class Motion {
public:
    struct Stats {
        uint64_t pictures = 0, keyed = 0, alike = 0, followed = 0, still = 0, cuts = 0, kept = 0;
    };
    // The frame to draw in place of `frame`
    const Frame &Apply(const Frame &frame);
    void Reset();
    // Faces the game stops drawing though they should still be seen stay a while. Not for a game that puts others in
    // their place (a near piece of ground cut in smaller ones)
    static inline bool keepLost = true;
    // For a game that shades its ground by distance with bits of the colour (these), given in turn to the piece coming
    // into view and so taken from the one left behind: faces that left take those of the nearest one still there, and
    // those kept lie below all others, to fill holes and no more
    static inline uint16_t lostShade = 0;
    const Stats &GetStats() const { return m_stats; }

private:
    struct Drawing {
        std::vector<Quad> quads, from; // where each is in this picture, and where it was in the one before
        std::shared_ptr<std::vector<uint8_t>> vram;
        // Polygons of the picture before that are not in this one: where they were, where they would be now, and
        // after which of this picture's they are drawn (-1: before all). Shown until this picture is reached.
        struct Leaving {
            Quad quad, from;
            int after;
        };
        std::vector<Leaving> leaving;
        // Ground that was drawn under a figure in the picture before, and is drawn over it in this one, having come past it
        // to the camera: which (first), and before which of this picture's it stays, for this picture too (second)
        std::vector<std::pair<uint32_t, uint32_t>> under;
        float camera[12] = {};
        bool readBack = false;
    };
    struct Picture {
        std::vector<Drawing> drawings;
    };
    void Match(Picture &picture, const Picture &before);
    bool MatchDrawing(Drawing &to, const Drawing &old, const float (&shift)[3]);
    bool MatchPolygons(Drawing &to, const Drawing &before);
    static bool CommonShift(const Drawing &to, const Drawing &before, float (&shift)[3]);

    void MoveFloor(const Frame &frame, float t);

    Picture m_shown, m_next;
    // The rotation screen's lines (Frame::Floor): in the frame before this one, in the last of the picture before, and
    // on the way from there
    std::vector<float> m_floorSeen, m_floorFrom, m_floorOut;
    std::vector<Quad> m_erase;
    uint32_t m_since = 0, m_interval = 1; // fields since the last swap; between the two before it
    bool m_depths = false; // (Frame::levelDepth)
    void Look(const Frame &frame, float t);
    float m_lookedFrom[12] = {}; // the camera of the picture before
    bool m_looked = false;
    uint64_t m_time = 0;
    float m_went = 0; // how far the camera moved between the last two pictures
    uint32_t m_width = 0, m_height = 0;
    Frame m_out;
    Stats m_stats;
};

} // namespace satrecomp::video
