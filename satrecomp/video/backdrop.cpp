// SPDX-License-Identifier: GPL-3.0-only
#include "backdrop.h"

#include <zlib.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace satrecomp::video {

namespace {
    constexpr int kAcross = 32; // places compared: 32 x 32 of the map's first 1024 x 1024 dots

    // The palette number the map has at a dot (as floorDot in compose.frag), 0xFFFF for nothing
    uint16_t Dot(const Frame::Floor &floor, uint32_t x, uint32_t y) {
        const uint32_t fourCell = floor.fourCell ? 1 : 0;
        auto byte = [&](uint32_t at) { return uint32_t{floor.vram[at & 0x7FFFF]}; };
        auto word = [&](uint32_t at) { return byte(at) << 8 | byte(at + 1); };
        const uint32_t plane = ((x >> (9 + floor.pageShiftH)) & 3) + (((y >> (9 + floor.pageShiftV)) & 3) << 2);
        const uint32_t page = (((x >> 9) & 1) & floor.pageShiftH) + ((((y >> 9) & 1) & floor.pageShiftV) << 1);
        const uint32_t index = (((x >> 3) & 63) >> fourCell) + ((((y >> 3) & 63) >> fourCell) << (6 - fourCell));
        const uint32_t at = floor.planes[plane] + (page << ((fourCell ? 11 : 13) + (floor.twoWord ? 1 : 0)));
        uint32_t number, palette, dotX = x & 7, dotY = y & 7, cell = ((x >> 3) & fourCell) + (((y >> 3) & fourCell) << 1);
        bool flipH, flipV;
        if (!floor.twoWord) {
            return 0xFFFF; // (the maps known so far have names of two words)
        }
        const uint32_t high = word(at + index * 4), low = word(at + index * 4 + 2);
        number = low & 0x7FFF;
        palette = high & 0x7F;
        flipH = high & 0x4000;
        flipV = high & 0x8000;
        if (flipH) {
            dotX ^= 7;
            cell ^= fourCell;
        }
        if (flipV) {
            dotY ^= 7;
            cell ^= fourCell << 1;
        }
        const uint32_t row = ((number + (floor.colors256 ? cell << 1 : cell)) << 5) + dotY * (floor.colors256 ? 8 : 4);
        const uint32_t dot = floor.colors256 ? byte(row + dotX) : (byte(row + (dotX >> 1)) >> ((~dotX & 1) * 4)) & 15;
        return static_cast<uint16_t>((floor.colorOffset + (floor.colors256 ? ((palette << 4) & 0x700) | dot : (palette << 4) | dot)) & 2047);
    }
    void Place(int i, uint32_t &x, uint32_t &y) {
        x = static_cast<uint32_t>(i % kAcross) * 32 + 13;
        y = static_cast<uint32_t>(i / kAcross) * 32 + 21;
    }
} // namespace

bool Backdrop::Pixels(std::vector<uint8_t> &rgba) const {
    std::ifstream in(path, std::ios::binary);
    in.seekg(at);
    const std::vector<char> packed{std::istreambuf_iterator<char>(in), {}};
    rgba.resize(size_t{width} * height * 4);
    uLongf size = static_cast<uLongf>(rgba.size());
    return uncompress(rgba.data(), &size, reinterpret_cast<const Bytef *>(packed.data()), static_cast<uLong>(packed.size())) == Z_OK && size == rgba.size();
}

const Backdrop *Backdrops::Find(const Frame &frame, float (&gain)[3]) {
    if (!m_loaded) {
        m_loaded = true;
        std::error_code error;
        for (const auto &entry : std::filesystem::directory_iterator(folder.empty() ? "?" : folder, error)) {
            if (entry.path().extension() != ".fond") {
                continue;
            }
            std::ifstream in(entry.path(), std::ios::binary);
            auto one = std::make_unique<Backdrop>();
            char magic[8] = {};
            int32_t head[6] = {};
            in.read(magic, 8).read(reinterpret_cast<char *>(head), sizeof(head));
            one->name = entry.path().stem().string();
            one->top = head[0], one->bottom = head[1], one->period = head[2], one->mirror = head[3];
            one->width = static_cast<uint32_t>(head[4]), one->height = static_cast<uint32_t>(head[5]);
            one->looks.resize(kAcross * kAcross * 3);
            in.read(reinterpret_cast<char *>(one->looks.data()), static_cast<std::streamsize>(one->looks.size()));
            if (in && !memcmp(magic, "FONDHD1", 8) && head[4] > 0 && head[4] <= 8192 && head[5] > 0 && head[5] <= 8192 && head[1] > head[0] && head[2] > 0) {
                one->path = entry.path().string();
                one->at = in.tellg();
                m_known.push_back(std::move(one));
            }
        }
    }
    gain[0] = gain[1] = gain[2] = 1;
    if (m_known.empty() || !frame.floor.vram || !frame.floor.lineCount || !frame.colors) {
        return m_now = nullptr;
    }
    std::vector<uint16_t> dots(kAcross * kAcross);
    std::vector<uint8_t> looks(kAcross * kAcross * 3);
    for (int i = 0; i < kAcross * kAcross; i++) {
        uint32_t x, y;
        Place(i, x, y);
        dots[i] = Dot(frame.floor, x, y);
        const uint32_t rgb = dots[i] == 0xFFFF ? 0 : frame.colors[dots[i]];
        for (int c = 0; c < 3; c++) {
            looks[i * 3 + c] = static_cast<uint8_t>(rgb >> (c * 8));
        }
    }
    for (const auto &one : m_known) {
        if (one->looks == looks) {
            m_dots = std::move(dots);
            return m_now = one.get();
        }
    }
    if (!m_now || dots != m_dots) {
        return m_now = nullptr;
    }
    for (int c = 0; c < 3; c++) {
        uint64_t was = 0, is = 0;
        for (size_t i = c; i < looks.size(); i += 3) {
            was += m_now->looks[i];
            is += looks[i];
        }
        gain[c] = was ? static_cast<float>(is) / static_cast<float>(was) : 1;
    }
    return m_now;
}

void Backdrops::Horizon(const Frame &frame, float (&color)[3]) {
    color[0] = color[1] = color[2] = 0;
    if (!frame.floor.vram || !frame.colors) {
        return;
    }
    int count = 0;
    for (uint32_t y = 504; y < 512; y += 2) {
        for (uint32_t x = 0; x < 512; x += 8) {
            const uint16_t dot = Dot(frame.floor, x, y);
            if (dot != 0xFFFF) {
                for (int c = 0; c < 3; c++) {
                    color[c] += static_cast<float>((frame.colors[dot] >> (c * 8)) & 255);
                }
                count++;
            }
        }
    }
    for (float &one : color) {
        one /= std::max(count, 1) * 255.0f;
    }
}

} // namespace satrecomp::video
