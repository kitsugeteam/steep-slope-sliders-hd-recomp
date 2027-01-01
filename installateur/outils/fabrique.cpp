// SPDX-License-Identifier: GPL-3.0-only
// fabrique.cpp : ce que l'installateur fait avec le disque du joueur. Rien du jeu n'est ici.
//   disque IMAGE                 : est-ce le bon disque ? (code de sortie, voir Verdict)
//   code IMAGE ADRESSES SORTIE   : relit sur le disque le code aux adresses données (base de blocs de satrecomp)
//   fonds IMAGE DOSSIER SORTIE   : fonds HD = fond du disque agrandi + différences (DOSSIER/*.dif, LZMA)
//   differences IMAGE HD.rgb NOM y0 y1 L miroir SORTIE : l'inverse, pour nous
#include "bios_sounds.h"
#include "disc_files.h"

#include <LzmaDec.h>
#include <windows.h>
#include <bcrypt.h>
#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using Bytes = std::vector<uint8_t>;
enum Verdict { kGood = 0, kUnreadable = 10, kOtherGame = 11, kOtherVersion = 12, kNoMusic = 13, kChanged = 14, kWrite = 15 };
constexpr const char *kSum = "@SOMME@"; // de tous les fichiers du disque sauf la musique
constexpr uint32_t kBase = 0x06004000;  // où le jeu charge son programme (0.BIN)
constexpr uint32_t kSystem = 0x06002000; // et la console, le début du disque

static std::string Sum(const port::DiscFiles &disc) {
    BCRYPT_ALG_HANDLE algorithm;
    BCRYPT_HASH_HANDLE hash;
    BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0);
    auto add = [&](const uint8_t *p, size_t n) { BCryptHashData(hash, const_cast<uint8_t *>(p), static_cast<ULONG>(n), 0); };
    add(disc.SystemArea().data(), disc.SystemArea().size());
    for (const std::string &name : disc.Names()) {
        Bytes data;
        if (name.find("CDDA") != std::string::npos) {
            continue;
        }
        if (!disc.Read(name, data)) {
            return "";
        }
        add(reinterpret_cast<const uint8_t *>(name.data()), name.size());
        add(data.data(), data.size());
    }
    uint8_t digest[32];
    BCryptFinishHash(hash, digest, 32, 0);
    std::string out;
    for (uint8_t b : digest) {
        char two[3];
        snprintf(two, 3, "%02x", b);
        out += two;
    }
    return out;
}

static int Check(const port::DiscFiles &disc) {
    const Bytes &system = disc.SystemArea();
    if (system.size() < 0x8000 || memcmp(system.data(), "SEGA SEGASATURN ", 16)) {
        return kUnreadable;
    }
    std::string title(system.begin() + 0x60, system.begin() + 0xD0), product(system.begin() + 0x20, system.begin() + 0x30);
    printf("%s|%s\n", product.c_str(), title.c_str());
    if (product.compare(0, 7, "T-9112G")) {
        for (char &c : title) {
            c = static_cast<char>(toupper(c));
        }
        return title.find("STEEP") != std::string::npos ? kOtherVersion : kOtherGame;
    }
    int music = 0;
    for (const auto &track : disc.Image().Tracks()) {
        music += track.audio && track.endFAD > track.startFAD + 75 * 60;
    }
    if (music < @PISTES@) {
        return kNoMusic;
    }
    const std::string sum = Sum(disc);
    printf("%s %d\n", sum.c_str(), music);
    return sum == kSum ? kGood : kChanged;
}

static bool Code(const port::DiscFiles &disc, const char *list, const char *to) {
    Bytes program;
    if (!disc.ReadFirstFile(program)) {
        return false;
    }
    std::ifstream in(list);
    std::ofstream out(to, std::ios::binary);
    out << "# satrecomp block database: address, code bytes\n";
    uint32_t at = 0, length = 0;
    std::string line;
    while (std::getline(in, line)) {
        if (sscanf(line.c_str(), "%x %u", &at, &length) != 2) {
            continue;
        }
        const Bytes &from = at >= kBase ? program : disc.SystemArea();
        const size_t offset = at - (at >= kBase ? kBase : kSystem);
        if (offset + length > from.size()) {
            return false;
        }
        char head[12];
        snprintf(head, sizeof head, "%08X ", at);
        out << head;
        for (uint32_t i = 0; i < length; i++) {
            char two[3];
            snprintf(two, 3, "%02X", from[offset + i]);
            out << two;
        }
        out << '\n';
    }
    out.close();
    return static_cast<bool>(out);
}

// La carte de 1024 x 1024 points d'un BACKxx.DAT, en RVB
static bool Map(const port::DiscFiles &disc, const std::string &name, Bytes &rgb) {
    Bytes d;
    if (!disc.Read(name + ".DAT", d) || d.size() < 0x5000) {
        return false;
    }
    auto word = [&](size_t p) { return uint32_t{d[p]} << 24 | d[p + 1] << 16 | d[p + 2] << 8 | d[p + 3]; };
    const size_t names = 0x1C, tileSize = names + 0x4000, tiles = tileSize + 4;
    const uint32_t size = word(tileSize);
    const size_t colors = tiles + size + 4;
    if (colors + 512 > d.size()) {
        return false;
    }
    rgb.assign(1024 * 1024 * 3, 0);
    for (int i = 0; i < 4096; i++) {
        const uint32_t v = word(names + i * 4), from = (v & 0x7FFF) * 32;
        const int page = i / 1024, x0 = (page & 1) * 512 + (i % 32) * 16, y0 = (page >> 1) * 512 + (i % 1024 / 32) * 16;
        for (int y = 0; y < 16; y++) {
            for (int x = 0; x < 16; x++) {
                const int sx = v >> 30 & 1 ? 15 - x : x, sy = v >> 31 ? 15 - y : y;
                const uint32_t at = from + ((sy >> 3) * 2 + (sx >> 3)) * 64 + (sy & 7) * 8 + (sx & 7);
                const uint8_t dot = from + 256 <= size ? d[tiles + at] : 0;
                const uint32_t c = d[colors + dot * 2] << 8 | d[colors + dot * 2 + 1];
                uint8_t *p = &rgb[((y0 + y) * 1024 + x0 + x) * 3];
                p[0] = static_cast<uint8_t>((c & 31) << 3), p[1] = static_cast<uint8_t>((c >> 5 & 31) << 3), p[2] = static_cast<uint8_t>((c >> 10 & 31) << 3);
            }
        }
    }
    return true;
}

struct Head {
    int32_t top, bottom, period, mirror, width, height;
};
// La partie utile de la carte, agrandie quatre fois
static Bytes Larger(const Bytes &rgb, const Head &h) {
    Bytes out(size_t(h.width) * h.height * 3);
    for (int y = 0; y < h.height; y++) {
        const int fy = 2 * y - 3, y0 = fy >> 3, wy = fy & 7, last = h.bottom - h.top - 1;
        const uint8_t *a = &rgb[size_t(h.top + std::clamp(y0, 0, last)) * 3072], *b = &rgb[size_t(h.top + std::clamp(y0 + 1, 0, last)) * 3072];
        uint8_t *to = &out[size_t(y) * h.width * 3];
        for (int x = 0; x < h.width; x++) {
            const int fx = 2 * x - 3, wx = fx & 7, l = ((fx >> 3) + h.period) % h.period * 3, r = ((fx >> 3) + 1) % h.period * 3;
            for (int c = 0; c < 3; c++) {
                *to++ = static_cast<uint8_t>(((a[l + c] * (8 - wx) + a[r + c] * wx) * (8 - wy) + (b[l + c] * (8 - wx) + b[r + c] * wx) * wy + 32) >> 6);
            }
        }
    }
    return out;
}

static Bytes ReadAll(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
static void *Take(ISzAllocPtr, size_t n) { return malloc(n); }
static void Give(ISzAllocPtr, void *p) { free(p); }

static bool Backdrop(const port::DiscFiles &disc, const std::filesystem::path &from, const std::filesystem::path &folder) {
    const Bytes packed = ReadAll(from);
    Head h;
    if (packed.size() < sizeof h + 13) {
        return false;
    }
    memcpy(&h, packed.data(), sizeof h);
    const size_t dots = size_t(h.width) * h.height;
    Bytes more(dots * 3), map;
    const ISzAlloc memory{Take, Give};
    size_t made = more.size(), used = packed.size() - sizeof h - 13;
    ELzmaStatus status;
    if (LzmaDecode(more.data(), &made, packed.data() + sizeof h + 13, &used, packed.data() + sizeof h, 5, LZMA_FINISH_ANY, &status, &memory) != SZ_OK ||
        made != more.size() || !Map(disc, from.stem().string(), map)) {
        return false;
    }
    Bytes base = Larger(map, h), rgba(dots * 4);
    for (size_t i = 0; i < dots; i++) {
        const uint8_t g = more[i];
        rgba[i * 4] = static_cast<uint8_t>(base[i * 3] + g + more[dots + i]);
        rgba[i * 4 + 1] = static_cast<uint8_t>(base[i * 3 + 1] + g);
        rgba[i * 4 + 2] = static_cast<uint8_t>(base[i * 3 + 2] + g + more[dots * 2 + i]);
        rgba[i * 4 + 3] = 255;
    }
    Bytes looks;
    for (int y = 21; y < 1024; y += 32) {
        for (int x = 13; x < 1024; x += 32) {
            looks.insert(looks.end(), &map[(y * 1024 + x) * 3], &map[(y * 1024 + x) * 3] + 3);
        }
    }
    uLongf size = compressBound(static_cast<uLong>(rgba.size()));
    Bytes out(size);
    if (compress2(out.data(), &size, rgba.data(), static_cast<uLong>(rgba.size()), 4) != Z_OK) {
        return false;
    }
    std::ofstream to(folder / (from.stem().string() + ".fond"), std::ios::binary);
    to.write("FONDHD1", 8).write(reinterpret_cast<const char *>(&h), sizeof h);
    to.write(reinterpret_cast<const char *>(looks.data()), looks.size()).write(reinterpret_cast<const char *>(out.data()), size);
    to.close();
    return static_cast<bool>(to);
}

int main(int argc, char **argv) {
    const std::string what = argc > 2 ? argv[1] : "";
    if (what == "sons" && argc == 4) { // (les bruitages du menu, tirés du BIOS du joueur)
        return port::BiosSounds(argv[2], argv[3]);
    }
    port::DiscFiles disc;
    if (what.empty() || !disc.Open(argv[2])) {
        return kUnreadable;
    }
    if (what == "disque") {
        return Check(disc);
    }
    if (what == "code" && argc == 5) {
        return Code(disc, argv[3], argv[4]) ? 0 : kWrite;
    }
    if (what == "fonds" && argc == 5) {
        std::vector<std::filesystem::path> files;
        for (const auto &entry : std::filesystem::directory_iterator(argv[3])) {
            files.push_back(entry.path());
        }
        std::filesystem::create_directories(argv[4]);
        std::atomic<size_t> next{0}, done{0};
        std::atomic<bool> bad{false};
        std::vector<std::thread> threads;
        for (unsigned t = 0; t < std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u); t++) { // (150 Mo chacun)
            threads.emplace_back([&] {
                port::DiscFiles mine;
                mine.Open(argv[2]);
                for (size_t i; (i = next++) < files.size() && !bad;) {
                    if (!Backdrop(mine, files[i], argv[4])) {
                        bad = true;
                    }
                    printf("%zu/%zu\n", ++done, files.size());
                    fflush(stdout);
                }
            });
        }
        for (auto &t : threads) {
            t.join();
        }
        return bad ? kWrite : 0;
    }
    if (what == "differences" && argc == 10) {
        Head h{atoi(argv[5]), atoi(argv[6]), atoi(argv[7]), atoi(argv[8]), 0, 0};
        h.width = h.period * 4, h.height = (h.bottom - h.top) * 4;
        const Bytes hd = ReadAll(argv[3]);
        const size_t dots = size_t(h.width) * h.height;
        Bytes map, out(sizeof h + dots * 3);
        if (hd.size() != dots * 3 || !Map(disc, argv[4], map)) {
            return kWrite;
        }
        const Bytes base = Larger(map, h);
        memcpy(out.data(), &h, sizeof h);
        for (size_t i = 0; i < dots; i++) {
            const int g = hd[i * 3 + 1] - base[i * 3 + 1];
            out[sizeof h + i] = static_cast<uint8_t>(g);
            out[sizeof h + dots + i] = static_cast<uint8_t>(hd[i * 3] - base[i * 3] - g);
            out[sizeof h + dots * 2 + i] = static_cast<uint8_t>(hd[i * 3 + 2] - base[i * 3 + 2] - g);
        }
        std::ofstream(argv[9], std::ios::binary).write(reinterpret_cast<const char *>(out.data()), out.size());
        return 0;
    }
    return kUnreadable;
}
