// SPDX-License-Identifier: GPL-3.0-only
// The rotation screen's map as a picture in the distance: which of a set of pictures drawn again more finely it
// is (files made by the project's own tool, work/outils/fonds.py), and the colour of its horizon, for a fog.
#pragma once

#include "frame.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace satrecomp::video {

struct Backdrop {
    std::string name;
    // The part of the map it holds (in dots): rows top to bottom, repeated every `period` columns; below row 512 the
    // map is the same upside down (mirror)
    int32_t top = 0, bottom = 0, period = 0, mirror = 0;
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> looks;  // what the original shows at the places compared (Looks)
    std::string path; // of the file, and where its pixels start in it (RGBA, by zlib)
    int64_t at = 0;
    bool Pixels(std::vector<uint8_t> &rgba) const;
};

class Backdrops {
public:
    std::string folder; // where the files are
    // For every frame: which picture the map is (nullptr: none of them), and how its colours are now against how they
    // were when it was known (a game fades by its palette)
    const Backdrop *Find(const Frame &frame, float (&gain)[3]);
    // The colour of the map along row 508, averaged
    static void Horizon(const Frame &frame, float (&color)[3]);

private:
    std::vector<std::unique_ptr<Backdrop>> m_known;
    bool m_loaded = false;
    const Backdrop *m_now = nullptr;
    std::vector<uint16_t> m_dots; // the palette numbers at the places compared, when it was known
};

} // namespace satrecomp::video
