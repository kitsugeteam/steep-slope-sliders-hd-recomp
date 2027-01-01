// SPDX-License-Identifier: GPL-3.0-only
// Smoother textures: every textured quad of a frame gets the kind of filter its image needs (line art, noise or a
// gradient: filtrage.h), which quad.frag applies. Images are recognised by their content and judged once.
#pragma once
#include "frame.h"
#include <unordered_map>

namespace satrecomp::video {

class Filters {
public:
    void Choose(Frame &frame);
    // The kinds go by what an image is used for: letters (small, flat on the screen) are line art, dust and spray
    // (scattered dots) have soft edges one sees through, and all the rest is matter, smooth
    static inline bool byUse = false;

private:
    std::unordered_map<uint64_t, uint8_t> m_known;
};

} // namespace satrecomp::video
