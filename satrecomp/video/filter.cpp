// SPDX-License-Identifier: GPL-3.0-only
#include "filter.h"
#include "filtrage.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace satrecomp::video {

namespace {

// Scattered dots: many alone among their neighbours, and nothing next to something almost everywhere
bool Spray(const std::vector<uint8_t> &rgba, int width, int height) {
    auto at = [&](int x, int y) {
        const uint8_t *p = &rgba[(size_t(y) * width + x) * 4];
        return p[3] ? uint32_t{1} << 24 | uint32_t{p[0]} << 16 | uint32_t{p[1]} << 8 | p[2] : 0u;
    };
    int alone = 0, edges = 0, full = 0, pale = 0;
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            const uint32_t here = at(x, y);
            full += here != 0;
            pale += here != 0 && std::min({here >> 16 & 255, here >> 8 & 255, here & 255}) >= 110;
            edges += (x + 1 < width && (here >> 24) != (at(x + 1, y) >> 24)) + (y + 1 < height && (here >> 24) != (at(x, y + 1) >> 24));
            alone += x > 0 && y > 0 && x + 1 < width && y + 1 < height && at(x - 1, y) != here && at(x + 1, y) != here && at(x, y - 1) != here &&
                     at(x, y + 1) != here;
        }
    }
    // (powder thinning out has fewer dots: then all of it must be pale, for nets and branches are not powder)
    const bool powder = full * 100 < width * height * 35 && pale * 100 > full * 90 && alone * 10 > width * height;
    return (alone * 4 > width * height || powder) && edges * 100 > width * height * 38;
}

// Wire netting: dots that touch by their corners only, in lines that cross (not every other dot, which is a shade)
bool Net(const std::vector<uint8_t> &rgba, int width, int height) {
    auto at = [&](int x, int y) { return x >= 0 && y >= 0 && x < width && y < height && rgba[(size_t(y) * width + x) * 4 + 3] != 0; };
    int full = 0, inside = 0, wire = 0, crossing = 0;
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            if (!at(x, y)) {
                continue;
            }
            full++;
            if (x == 0 || y == 0 || x + 1 == width || y + 1 == height) {
                continue;
            }
            inside++;
            const int corners = at(x - 1, y - 1) + at(x + 1, y - 1) + at(x - 1, y + 1) + at(x + 1, y + 1);
            const bool apart = !at(x - 1, y) && !at(x + 1, y) && !at(x, y - 1) && !at(x, y + 1);
            wire += apart && corners >= 2;
            crossing += apart && corners == 4;
        }
    }
    return width >= 16 && height >= 16 && full * 100 > width * height * 25 && full * 100 < width * height * 55 && wire * 100 > inside * 60 &&
           crossing * 100 < inside * 55;
}

uint8_t Kind(const std::vector<uint8_t> &rgba, const Quad &quad) {
    if (!Filters::byUse) {
        return static_cast<uint8_t>(1 + static_cast<int>(br::classer(rgba.data(), quad.width, quad.height)));
    }
    if (Net(rgba, quad.width, quad.height)) {
        return kQuadNet >> kQuadFilterShift | 1;
    }
    return Spray(rgba, quad.width, quad.height) ? 2 : !quad.solid && quad.width * quad.height < 8192 ? 1 : 3;
}

} // namespace

void Filters::Choose(Frame &frame) {
    std::unordered_map<uint64_t, uint8_t> seen; // (this frame's: the same image is drawn many times)
    for (const Vdp1Event &event : frame.events) {
        if (event.kind != Vdp1Event::Kind::Draw || event.vram >= frame.vram.size()) {
            continue;
        }
        const std::vector<uint8_t> &vram = frame.vram[event.vram];
        const uint32_t mask = static_cast<uint32_t>(vram.size()) - 1;
        seen.clear();
        for (uint32_t i = event.firstQuad; i < event.firstQuad + event.quadCount; i++) {
            Quad &quad = frame.quads[i];
            const uint32_t kind = (quad.mode >> 3) & 7;
            if ((quad.flags & (kQuadFlat | kQuadErase)) || !quad.width || !quad.height) {
                continue;
            }
            const uint64_t place = uint64_t{quad.texture} << 41 | uint64_t{quad.color} << 21 | uint64_t{quad.width} << 11 | uint64_t{quad.height} << 3 |
                                   (byUse && quad.solid ? 4 : 0) | ((quad.mode >> 6) & 3);
            auto [it, fresh] = seen.try_emplace(place, uint8_t{0});
            if (fresh) {
                const uint32_t bytes = kind <= 1 ? quad.width * quad.height / 2u : kind <= 4 ? quad.width * quad.height * 1u : quad.width * quad.height * 2u;
                const uint32_t dots = kind <= 1 ? 15 : kind == 2 ? 63 : kind == 3 ? 127 : 255; // (the colours of a palette)
                static constexpr uint8_t kBits[16] = {11, 11, 11, 11, 10, 11, 10, 9, 7, 6, 6, 6, 8, 8, 8, 8}; // (compose.frag)
                auto shown = [&](uint32_t dot) { return frame.colors ? frame.colors[(frame.spriteColorOffset + (((quad.color & ~dots) | dot) & ((1u << kBits[frame.spriteType & 15]) - 1))) & 2047] : 0u; };
                uint64_t hash = 0xCBF29CE484222325ull ^ (place & 0xFFFFF);
                auto mix = [&](uint32_t at, uint32_t size) {
                    for (uint32_t k = 0; k < size; k += 8) {
                        uint64_t word = 0;
                        for (uint32_t b = 0; b < 8; b++) {
                            word = word << 8 | vram[(at + k + b) & mask];
                        }
                        hash = (hash ^ word) * 0x9E3779B97F4A7C15ull;
                        hash ^= hash >> 29;
                    }
                };
                mix(quad.texture, bytes);
                if (kind == 1) {
                    mix(quad.color * 8u, 32);
                } else if (kind < 5) {
                    for (uint32_t k = 0; k <= dots; k++) {
                        hash = (hash ^ (shown(k) & 0xFFFFFF)) * 0x9E3779B97F4A7C15ull;
                        hash ^= hash >> 29;
                    }
                }
                auto known = m_known.find(hash);
                if (known == m_known.end()) {
                    if (m_known.size() > 20000) {
                        m_known.clear();
                    }
                    std::vector<uint8_t> rgba(size_t{quad.width} * quad.height * 4);
                    auto word = [&](uint32_t at) { return static_cast<uint32_t>(vram[at & mask] << 8 | vram[(at + 1) & mask]); };
                    for (uint32_t p = 0; p < uint32_t{quad.width} * quad.height; p++) {
                        uint32_t color, dot;
                        bool gone;
                        if (kind == 1) {
                            dot = (vram[(quad.texture + p / 2) & mask] >> (p & 1 ? 0 : 4)) & 15;
                            gone = (dot == 0 && !(quad.mode & 0x40)) || (dot == 15 && !(quad.mode & 0x80));
                            color = word(quad.color * 8u + dot * 2);
                        } else if (kind < 5) {
                            dot = kind == 0 ? (vram[(quad.texture + p / 2) & mask] >> (p & 1 ? 0 : 4)) & 15 : vram[(quad.texture + p) & mask];
                            const uint32_t end = kind == 0 ? 15 : 255;
                            const uint32_t rgb = shown(dot & dots);
                            rgba[p * 4] = static_cast<uint8_t>(rgb), rgba[p * 4 + 1] = static_cast<uint8_t>(rgb >> 8), rgba[p * 4 + 2] = static_cast<uint8_t>(rgb >> 16);
                            rgba[p * 4 + 3] = (dot == 0 && !(quad.mode & 0x40)) || (dot == end && !(quad.mode & 0x80)) ? 0 : 255;
                            continue;
                        } else {
                            color = word(quad.texture + p * 2);
                            gone = (!(color & 0x8000) && !(quad.mode & 0x40)) || (color == 0x7FFF && !(quad.mode & 0x80));
                        }
                        uint8_t *out = &rgba[p * 4];
                        out[0] = static_cast<uint8_t>((color & 31) << 3);
                        out[1] = static_cast<uint8_t>(((color >> 5) & 31) << 3);
                        out[2] = static_cast<uint8_t>(((color >> 10) & 31) << 3);
                        out[3] = gone ? 0 : 255;
                    }
                    known = m_known.emplace(hash, Kind(rgba, quad)).first;
                }
                it->second = known->second;
            }
            // (debugging aid, SATRECOMP_FILTER=1..3: this kind for every one)
            static const int forced = getenv("SATRECOMP_FILTER") ? atoi(getenv("SATRECOMP_FILTER")) : 0;
            uint8_t family = forced ? static_cast<uint8_t>(forced) : it->second;
            quad.flags = static_cast<uint16_t>(quad.flags | family << kQuadFilterShift);
        }
    }
}

} // namespace satrecomp::video
