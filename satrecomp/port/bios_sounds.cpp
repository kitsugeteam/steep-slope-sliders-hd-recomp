// SPDX-License-Identifier: GPL-3.0-only
#include "bios_sounds.h"

#include "../sound/chip.h"
#include "../sound/m68k.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

namespace port {
namespace {

using Bytes = std::vector<uint8_t>;
constexpr size_t kBios = 0x80000, kSoundRam = 0x80000;
constexpr int kRate = 44100;

// Sixteen flags at a time, lowest first. 1: two bytes as they are. 0: a word, four bits of length and twelve of
// distance: length 0 repeats the last byte (distance + 3) times, 1 takes the length less 17 from a byte that follows.
Bytes Unpack(const Bytes &from, size_t at) {
    Bytes out;
    unsigned flags = 0, left = 0;
    while (at + 5 < from.size() && out.size() < kSoundRam) {
        if (!left) {
            flags = static_cast<unsigned>(from[at] << 8 | from[at + 1]);
            at += 2;
            left = 16;
        }
        const bool plain = flags & 1;
        flags >>= 1;
        left--;
        const unsigned word = static_cast<unsigned>(from[at] << 8 | from[at + 1]);
        at += 2;
        if (plain) {
            out.push_back(static_cast<uint8_t>(word >> 8));
            out.push_back(static_cast<uint8_t>(word));
            continue;
        }
        size_t length = word >> 12, distance = word & 0xFFF;
        if (length == 0) {
            length = distance + 3;
            distance = 1;
        } else if (length == 1) {
            length = from[at++] + 17u;
        } else {
            length++;
        }
        if (distance == 0 || distance > out.size()) {
            break; // (the end)
        }
        for (; length; length--) {
            out.push_back(out[out.size() - distance]);
        }
    }
    return out;
}

bool Has(const Bytes &in, size_t at, const Bytes &what) {
    return at + what.size() <= in.size() && std::equal(what.begin(), what.end(), in.begin() + static_cast<ptrdiff_t>(at));
}
size_t Find(const Bytes &in, size_t from, const Bytes &what) {
    const auto found = std::search(in.begin() + static_cast<ptrdiff_t>(std::min(from, in.size())), in.end(), what.begin(), what.end());
    return found == in.end() ? 0 : static_cast<size_t>(found - in.begin());
}

// Sound memory as the console sets it up, or nothing. The block (elsewhere in each BIOS) starts with the sound CPU's
// vectors: its stack at 0xA000, its program at 0x1000. After the driver come the map of sound memory, the
// instruments, two banks of tunes and the effects' programs, which go where the map says.
Bytes SoundMemory(const Bytes &bios) {
    for (size_t at = 2; at + 16 < bios.size(); at += 2) {
        if (!Has(bios, at, {0, 0, 0xA0, 0, 0, 0, 0x10, 0})) {
            continue;
        }
        const Bytes block = Unpack(bios, at - 2);
        const size_t map = Find(block, 0x1000, {0, 1, 0, 0, 0, 0, 0x80, 0, 0x10, 1, 0x80, 0, 0, 0, 0x40, 0, 0x11, 1, 0xC0, 0});
        const size_t tones = map + 0x80, first = Find(block, tones, {0, 0x18, 0, 0, 0, 0x62}), second = Find(block, first, {0, 0x19, 0, 0, 0, 0x66});
        const size_t effects = Find(block, second, {'t', 'e', 's', 't', '.', 'E', 'X', 'B'});
        if (!map || !first || !second || !effects || first - tones > 0x8000 || second - first > 0x4000 || effects - second > 0x4000 || effects + 4 * 0x540 > block.size()) {
            continue;
        }
        Bytes ram(kSoundRam);
        const auto put = [&](size_t from, size_t size, size_t to) { std::copy_n(block.begin() + static_cast<ptrdiff_t>(from), size, ram.begin() + static_cast<ptrdiff_t>(to)); };
        put(0, map, 0);
        put(map, 0x80, 0xA000);
        put(tones, first - tones, 0x10000);
        put(first, second - first, 0x18000);
        put(second, effects - second, 0x1C000);
        for (size_t i = 0; i < 4; i++) {
            put(effects + i * 0x540, 0x540, 0x20000 + i * 0x2000);
        }
        return ram;
    }
    return {};
}

struct Console final : satrecomp::sound::M68KBus {
    Bytes ram = Bytes(kSoundRam);
    std::unique_ptr<satrecomp::sound::Chip> chip;
    satrecomp::sound::M68K cpu{*this};
    std::vector<int16_t> heard;
    uint64_t spill = 0;

    explicit Console(const Bytes &image) {
        std::copy(image.begin(), image.end(), ram.begin());
        chip = std::make_unique<satrecomp::sound::Chip>(ram.data());
        chip->Reset();
        chip->onSample = [this](int16_t left, int16_t right) {
            heard.push_back(left);
            heard.push_back(right);
        };
        chip->onSoundCpuInterrupt = [this](uint8_t level) { cpu.SetInterruptLevel(level); };
        chip->onMainInterrupt = [](bool) {};
        chip->Write(0x400, 0x0200, true); // (all four megabits of sound memory)
        cpu.Reset(true);
    }
    uint8_t Read8(uint32_t a) override {
        return a < kSoundRam ? ram[a] : a >= 0x100000 && a < 0x200000 ? static_cast<uint8_t>(chip->Read(a & 0xFFF, false)) : 0;
    }
    uint16_t Read16(uint32_t a) override {
        return a < kSoundRam - 1 ? static_cast<uint16_t>(ram[a] << 8 | ram[a + 1]) : a >= 0x100000 && a < 0x200000 ? chip->Read(a & 0xFFF, true) : 0;
    }
    void Write8(uint32_t a, uint8_t v) override {
        if (a < kSoundRam) {
            ram[a] = v;
        } else if (a >= 0x100000 && a < 0x200000) {
            chip->Write(a & 0xFFF, v, false);
        }
    }
    void Write16(uint32_t a, uint16_t v) override {
        if (a < kSoundRam - 1) {
            ram[a] = static_cast<uint8_t>(v >> 8);
            ram[a + 1] = static_cast<uint8_t>(v);
        } else if (a >= 0x100000 && a < 0x200000) {
            chip->Write(a & 0xFFF, v, true);
        }
    }
    void Run(int milliseconds) {
        for (int n = kRate * milliseconds / 1000; n > 0; n--) {
            while (spill < 256) { // (11.2896 MHz: 256 cycles a sample)
                spill += cpu.Step();
            }
            spill -= 256;
            for (uint32_t i = 0; i < 32; i++) {
                chip->Step(i);
            }
        }
    }
    // An order to the driver, in the first place of its mailbox (0x700)
    void Order(std::initializer_list<uint8_t> order) {
        for (int wait = 0; ram[0x700] && wait < 200; wait++) {
            Run(1);
        }
        std::fill_n(ram.begin() + 0x701, 15, uint8_t{0});
        std::copy(order.begin() + 1, order.end(), ram.begin() + 0x701);
        ram[0x700] = *order.begin();
        Run(20);
    }
};

// What is heard of tune `number`, without the silence around it
std::vector<int16_t> Play(const Bytes &image, uint8_t number) {
    Console c(image);
    c.Run(100);
    // (as the BIOS does before its menu: volumes, output, the effects' program)
    c.Order({0x08}); // (takes the map of sound memory in)
    for (size_t at = 0x500; at < 0x580 && c.ram[at] != 0xFF; at += 8) {
        c.ram[at + 4] |= 0x80; // ("loaded": the later drivers ask)
    }
    c.Order({0x82, 0, 0x0F});
    c.Order({0x80, 0, 0xE0, 0xE0});
    c.Order({0x81, 0, 0x1F, 0x0F});
    for (uint8_t i = 0; i < 7; i++) {
        c.Order({0x05, 0, i, 0x64});
    }
    c.Order({0x87, 0, 0, 2});
    c.Order({0x83, 0, 3, 0});
    c.Order({0x87, 0, 0, 0});
    c.Run(100);
    c.heard.clear();
    c.Order({0x01, 0, 0, 0, number, 0x0F});
    c.Run(1500);
    size_t first = c.heard.size(), last = 0;
    for (size_t i = 0; i < c.heard.size(); i++) {
        if (std::abs(c.heard[i]) > 6) {
            first = std::min(first, i & ~size_t{1});
            last = i | 1;
        }
    }
    return first < last ? std::vector<int16_t>(c.heard.begin() + static_cast<ptrdiff_t>(first), c.heard.begin() + static_cast<ptrdiff_t>(last) + 1) : std::vector<int16_t>{};
}

std::filesystem::path Path(const std::string &utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

bool WriteWav(const std::filesystem::path &path, const std::vector<int16_t> &sound) {
    std::ofstream f(path, std::ios::binary);
    const uint32_t size = static_cast<uint32_t>(sound.size() * 2), all = size + 36, head[] = {16, 0x00020001, kRate, kRate * 4, 0x00100004};
    f.write("RIFF", 4).write(reinterpret_cast<const char *>(&all), 4).write("WAVEfmt ", 8).write(reinterpret_cast<const char *>(head), sizeof head);
    f.write("data", 4).write(reinterpret_cast<const char *>(&size), 4).write(reinterpret_cast<const char *>(sound.data()), size);
    return static_cast<bool>(f.flush());
}

} // namespace

int BiosSounds(const std::string &bios, const std::string &folder) {
    std::ifstream f(Path(bios), std::ios::binary);
    const Bytes rom((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const Bytes image = rom.size() == kBios ? SoundMemory(rom) : Bytes{};
    if (image.empty()) {
        fprintf(stderr, "bios-sounds: not a Saturn BIOS this program knows\n");
        return 1;
    }
    const std::filesystem::path to = Path(folder);
    // (the tune the console itself plays at each of these moments)
    static const struct {
        const char *name;
        uint8_t tune;
    } kSounds[] = {{"curseur", 5}, {"curseur_fort", 5}, {"valider", 3}, {"ecran_ouvre", 4}, {"menu_apparait", 4}, {"question", 2}, {"sortie_enregistre", 2}, {"annuler", 2}};
    std::vector<int16_t> tunes[6];
    for (const uint8_t tune : {2, 3, 4, 5}) {
        tunes[tune] = Play(image, tune);
        const double seconds = static_cast<double>(tunes[tune].size()) / 2 / kRate;
        if (seconds < 0.1 || seconds > 1.4) {
            fprintf(stderr, "bios-sounds: this BIOS's sounds could not be played\n");
            return 1;
        }
    }
    std::error_code error;
    std::filesystem::create_directories(to, error);
    for (const auto &sound : kSounds) {
        if (!WriteWav(to / (std::string(sound.name) + ".wav"), tunes[sound.tune])) {
            fprintf(stderr, "bios-sounds: cannot write in %s\n", folder.c_str());
            return 1;
        }
    }
    return 0;
}

} // namespace port
