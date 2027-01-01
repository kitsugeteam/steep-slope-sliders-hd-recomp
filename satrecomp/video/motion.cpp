// SPDX-License-Identifier: GPL-3.0-only
#include "motion.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

namespace satrecomp::video {

namespace {
    // How far (in framebuffer pixels) a polygon may go in one of the game's pictures
    constexpr float kFarKeyed = 260, kFarAlike = 40;
    // Another shot rather than a movement: the camera turned more than this (degrees), or went farther than this
    // and four times farther than in the picture before (Burning Rangers: 14 at most when it moves, 25 when it cuts)
    constexpr float kCutTurn = 19, kCutMove = 40;
    constexpr float kSwing = 45;
    constexpr int kGrace = 4, kLongGrace = 40; // pictures
    constexpr float kTurnedAway = 34; // the game draws no polygon with a corner closer than 32 (and a little: rounding)
    constexpr float kNearest = 4; // what is closer to the camera than this is not drawn (as in quad.frag)

    float Distance(const Quad &a, const Quad &b) {
        float most = 0;
        for (int i = 0; i < 4; i++) {
            most = std::max(most, std::hypot(a.corner[i][0] - b.corner[i][0], a.corner[i][1] - b.corner[i][1]));
        }
        return most;
    }
    // A polygon standing still in the world, seen by one camera: as another sees it
    void Seen(const Quad &quad, const float (&by)[12], const float (&other)[12], Quad &out) {
        for (int c = 0; c < 4; c++) {
            float world[3];
            for (int axis = 0; axis < 3; axis++) {
                world[axis] = 0;
                for (int row = 0; row < 3; row++) {
                    world[axis] += by[row * 4 + axis] * (quad.view[c][row] - by[row * 4 + 3]);
                }
            }
            for (int row = 0; row < 3; row++) {
                out.view[c][row] = other[row * 4] * world[0] + other[row * 4 + 1] * world[1] + other[row * 4 + 2] * world[2] + other[row * 4 + 3];
            }
        }
    }
    // The parts of moving figures in a picture: how each is placed (nullptr: there twice, no telling which)
    std::unordered_map<uint32_t, const float *> Poses(const std::vector<Quad> &quads) {
        std::unordered_map<uint32_t, const float *> poses;
        for (const Quad &q : quads) {
            if (q.part) {
                const auto [at, fresh] = poses.try_emplace(q.part, q.pose);
                if (!fresh && at->second && !std::equal(q.pose, q.pose + 12, at->second)) {
                    at->second = nullptr;
                }
            }
        }
        return poses;
    }
    // A polygon of such a part, where that part is in another picture. False: not known
    bool Carried(const Quad &quad, const std::unordered_map<uint32_t, const float *> &there, Quad &out) {
        const auto found = quad.part ? there.find(quad.part) : there.end();
        if (found == there.end() || !found->second) {
            return false;
        }
        const float *a = quad.pose, *b = found->second;
        const double c0 = double{a[5]} * a[10] - double{a[6]} * a[9], c1 = double{a[6]} * a[8] - double{a[4]} * a[10], c2 = double{a[4]} * a[9] - double{a[5]} * a[8];
        const double det = a[0] * c0 + a[1] * c1 + a[2] * c2;
        if (std::fabs(det) < 1e-4) {
            return false;
        }
        const double inverse[9] = {c0 / det, (double{a[2]} * a[9] - double{a[1]} * a[10]) / det, (double{a[1]} * a[6] - double{a[2]} * a[5]) / det,
                                   c1 / det, (double{a[0]} * a[10] - double{a[2]} * a[8]) / det, (double{a[2]} * a[4] - double{a[0]} * a[6]) / det,
                                   c2 / det, (double{a[1]} * a[8] - double{a[0]} * a[9]) / det, (double{a[0]} * a[5] - double{a[1]} * a[4]) / det};
        for (int c = 0; c < 4; c++) {
            double own[3] = {};
            for (int row = 0; row < 3; row++) {
                for (int i = 0; i < 3; i++) {
                    own[row] += inverse[row * 3 + i] * (quad.view[c][i] - a[i * 4 + 3]);
                }
            }
            for (int row = 0; row < 3; row++) {
                out.view[c][row] = static_cast<float>(b[row * 4] * own[0] + b[row * 4 + 1] * own[1] + b[row * 4 + 2] * own[2] + b[row * 4 + 3]);
            }
        }
        return true;
    }
    // Is it the level's: it stood still in the world, or is too large for a thing that moves in it (at speed the camera is
    // not known well enough to tell that the ground stands still)
    bool Large(const Quad &q) {
        float longest = 0;
        for (int c = 0; c < 4; c++) {
            const float (&a)[3] = q.view[c], (&b)[3] = q.view[(c + 1) & 3];
            longest = std::max(longest, std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]));
        }
        return longest >= 60;
    }
    bool Level(const Quad &q) {
        return q.solid && !q.body && (q.rests || Large(q));
    }
    std::array<float, 3> Across(const Quad &q) { // (what a face is turned to: not of length 1)
        const float (&v)[4][3] = q.view;
        const float a[3] = {v[2][0] - v[0][0], v[2][1] - v[0][1], v[2][2] - v[0][2]}, b[3] = {v[3][0] - v[1][0], v[3][1] - v[1][1], v[3][2] - v[1][2]};
        return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    }
    // Does the face hide a corner or the middle of the other, seen from the camera, whatever the order
    // (`by`: how far behind it is, along the line of sight, the most of those five)
    bool Hides(const Quad &face, const std::array<float, 3> &n, const Quad &other, float *by = nullptr) {
        bool hides = false;
        const float (&v)[4][3] = face.view;
        const float reach = n[0] * v[0][0] + n[1] * v[0][1] + n[2] * v[0][2];
        for (int k = 0; k < 5; k++) {
            float p[3] = {};
            for (int c = 0; c < 4; c++) {
                for (int axis = 0; axis < 3; axis++) {
                    p[axis] += k == 4 ? other.view[c][axis] / 4 : c == k ? other.view[c][axis] : 0;
                }
            }
            const float along = n[0] * p[0] + n[1] * p[1] + n[2] * p[2];
            if (p[2] < 1 || !along || reach / along <= 0) {
                continue;
            }
            int left = 0, right = 0;
            for (int c = 0; c < 4; c++) {
                const float (&a)[3] = v[c], (&b)[3] = v[(c + 1) & 3];
                const float side = (a[1] * b[2] - a[2] * b[1]) * p[0] + (a[2] * b[0] - a[0] * b[2]) * p[1] + (a[0] * b[1] - a[1] * b[0]) * p[2];
                left += side >= 0;
                right += side <= 0;
            }
            if (left == 4 || right == 4) {
                if (!by) {
                    return true;
                }
                hides = true;
                *by = std::max(*by, p[2] * (1 - reach / along));
            }
        }
        return hides;
    }
    // Over a crest a figure's feet and its shadow sink a little into the ground, and the game's order has that ground cut
    // the figure in two. The ground it stands on (as its shadow lies, and hardly over it) is put under it, with what the
    // game drew in between and hides nothing of the figure, so that the ground keeps its own order. A hill that is
    // truly in front of the figure stays there.
    void Stand(std::vector<Quad> &quads, size_t begin, bool depths) {
        constexpr float kSunk = 5, kSunkStanding = 16, kStanding = 4, kLevel = 0.8f, kReach = 60;
        size_t shadow = quads.size();
        for (size_t i = begin; i < quads.size() && shadow == quads.size(); i++) {
            shadow = quads[i].body == 2 && quads[i].solid ? i : shadow;
        }
        if (shadow == quads.size()) {
            return;
        }
        const std::array<float, 3> lies = Across(quads[shadow]);
        const float length = std::hypot(lies[0], lies[1], lies[2]);
        float at[3] = {};
        for (const auto &corner : quads[shadow].view) {
            for (int axis = 0; axis < 3; axis++) {
                at[axis] += corner[axis] / 4;
            }
        }
        std::vector<size_t> figure;
        for (size_t i = begin; i < quads.size(); i++) {
            const float (&v)[4][3] = quads[i].view;
            if (quads[i].body && quads[i].solid && std::hypot(v[0][0] - at[0], v[0][1] - at[1], v[0][2] - at[2]) < kReach) {
                figure.push_back(i);
            }
        }
        if (figure.empty() || !length) {
            return;
        }
        // (its feet on its shadow: just past a crest the ground before it reaches higher; in the air, a hill may well hide the
        // shadow alone)
        float feet = 1e9f;
        for (const size_t i : figure) {
            for (int c = 0; c < 4 && quads[i].body == 1; c++) {
                const float (&v)[3] = quads[i].view[c];
                feet = std::min(feet, std::fabs(lies[0] * (v[0] - at[0]) + lies[1] * (v[1] - at[1]) + lies[2] * (v[2] - at[2])) / length);
            }
        }
        const float deepest = feet < kStanding ? kSunkStanding : kSunk;
        static const bool log = getenv("SATRECOMP_MOTION_STAND") != nullptr;
        std::vector<uint8_t> moves(quads.size());
        size_t last = 0;
        // (where depths are compared: the figure counts as nearer, by as much as it sinks into the ground it stands on)
        if (depths) {
            float pull = 1;
            for (size_t i = begin; i < quads.size(); i++) {
                const Quad &q = quads[i];
                if (!Level(q)) {
                    continue;
                }
                const std::array<float, 3> n = Across(q);
                const float size = std::hypot(n[0], n[1], n[2]);
                const float level = std::fabs(n[0] * lies[0] + n[1] * lies[1] + n[2] * lies[2]);
                const float sunk = std::fabs(n[0] * (at[0] - q.view[0][0]) + n[1] * (at[1] - q.view[0][1]) + n[2] * (at[2] - q.view[0][2]));
                if (level > kLevel * size * length && sunk < (Large(q) ? deepest : kSunk) * size) {
                    for (const size_t k : figure) {
                        Hides(q, n, quads[k], &pull);
                    }
                }
            }
            for (const size_t k : figure) {
                quads[k].pull = std::min(pull + 1, 60.0f);
            }
        }
        for (size_t i = figure[0] + 1; i < quads.size(); i++) {
            const Quad &q = quads[i];
            if (!q.solid || q.body) {
                continue;
            }
            const std::array<float, 3> n = Across(q);
            const float size = std::hypot(n[0], n[1], n[2]);
            bool hides = false;
            for (size_t k = 0; k < figure.size() && figure[k] < i && !hides; k++) {
                hides = size && Hides(q, n, quads[figure[k]]);
            }
            if (!hides) {
                moves[i] = 1;
                continue;
            }
            const float level = std::fabs(n[0] * lies[0] + n[1] * lies[1] + n[2] * lies[2]) / (size * length);
            const float sunk = std::fabs(n[0] * (at[0] - q.view[0][0]) + n[1] * (at[1] - q.view[0][1]) + n[2] * (at[2] - q.view[0][2])) / size;
            const bool under = Level(q) && level > kLevel && sunk < (Large(q) ? deepest : kSunk); // (a small one: a rail's top too)
            if (log) {
                fprintf(stderr, "motion stand: %s, level %.2f sunk %.1f feet %.1f rests %d size %.0f key %llx\n", under ? "under" : "stays", level, sunk, feet, q.rests, std::sqrt(size), static_cast<unsigned long long>(q.key));
            }
            if (under) {
                moves[i] = 1;
                last = i;
            }
        }
        if (last) {
            const auto first = quads.begin() + static_cast<ptrdiff_t>(figure[0]), end = quads.begin() + static_cast<ptrdiff_t>(last + 1);
            std::vector<Quad> ground, others;
            for (auto it = first; it != end; ++it) {
                (moves[static_cast<size_t>(it - quads.begin())] ? ground : others).push_back(*it);
            }
            std::copy(others.begin(), others.end(), std::copy(ground.begin(), ground.end(), first));
        }
    }
    // Is it close to the camera and across the middle of the view: a wall the camera goes through
    bool Before(const Quad &q) {
        const float (&v)[4][3] = q.view;
        const float a[3] = {v[2][0] - v[0][0], v[2][1] - v[0][1], v[2][2] - v[0][2]}, b[3] = {v[3][0] - v[1][0], v[3][1] - v[1][1], v[3][2] - v[1][2]};
        const float n[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
        const float reach = n[0] * v[0][0] + n[1] * v[0][1] + n[2] * v[0][2];
        const float focal = std::max(q.focal[0], 1.0f);
        for (int y = -2; y <= 2; y++) {
            for (int x = -2; x <= 2; x++) {
                const float ray[3] = {static_cast<float>(x) * 40 / focal, static_cast<float>(y) * 40 / focal, 1};
                const float along = n[0] * ray[0] + n[1] * ray[1] + n[2] * ray[2], z = along ? reach / along : -1;
                if (z < 2 || z > 110) {
                    continue;
                }
                // Inside: on the same side of all four edges, seen along the ray
                int left = 0, right = 0;
                for (int c = 0; c < 4; c++) {
                    const float (&p)[3] = v[c], (&r)[3] = v[(c + 1) & 3];
                    const float side = (p[1] * r[2] - p[2] * r[1]) * ray[0] + (p[2] * r[0] - p[0] * r[2]) * ray[1] + (p[0] * r[1] - p[1] * r[0]) * ray[2];
                    left += side >= 0;
                    right += side <= 0;
                }
                if (left == 4 || right == 4) {
                    return true;
                }
            }
        }
        return false;
    }
    // Is it close to the camera, and before a figure, well before it: a wall or a ledge the camera goes through
    bool Covers(const Quad &q, const std::vector<std::array<float, 3>> &figure) {
        const std::array<float, 3> n = Across(q);
        const float reach = n[0] * q.view[0][0] + n[1] * q.view[0][1] + n[2] * q.view[0][2];
        for (const auto &p : figure) {
            const float along = n[0] * p[0] + n[1] * p[1] + n[2] * p[2], at = along ? reach / along : -1;
            if (at <= 0 || p[2] * at > 110 || p[2] * (1 - at) < 20) {
                continue;
            }
            int left = 0, right = 0;
            for (int c = 0; c < 4; c++) {
                const float (&a)[3] = q.view[c], (&b)[3] = q.view[(c + 1) & 3];
                const float side = (a[1] * b[2] - a[2] * b[1]) * p[0] + (a[2] * b[0] - a[0] * b[2]) * p[1] + (a[0] * b[1] - a[1] * b[0]) * p[2];
                left += side >= 0;
                right += side <= 0;
            }
            if (left == 4 || right == 4) {
                return true;
            }
        }
        return false;
    }
    std::vector<std::array<float, 3>> Figure(const std::vector<Quad> &quads) { // (the middle of each of its faces)
        std::vector<std::array<float, 3>> points;
        for (const Quad &q : quads) {
            if (q.body == 1 && q.solid) {
                auto &p = points.emplace_back();
                for (const auto &corner : q.view) {
                    for (int axis = 0; axis < 3; axis++) {
                        p[axis] += corner[axis] * 0.25f;
                    }
                }
            }
        }
        return points;
    }
    // Which side of a polygon the camera sees (the sign)
    float Side(const Quad &q) {
        const float (&v)[4][3] = q.view;
        const float a[3] = {v[2][0] - v[0][0], v[2][1] - v[0][1], v[2][2] - v[0][2]}, b[3] = {v[3][0] - v[1][0], v[3][1] - v[1][1], v[3][2] - v[1][2]};
        return (a[1] * b[2] - a[2] * b[1]) * v[0][0] + (a[2] * b[0] - a[0] * b[2]) * v[0][1] + (a[0] * b[1] - a[1] * b[0]) * v[0][2];
    }
    // A game may begin a face at another corner from one picture to the next, turning its image to match (one that
    // reaches far off the screen): here always from the corner where the image is not turned, or it would seem to be
    // elsewhere
    void Unturn(Quad &q, const float (&camera)[12]) {
        const int turn = (q.flags & kQuadFlipH ? 1 : 0) ^ (q.flags & kQuadFlipV ? 3 : 0);
        if (!q.solid || !turn) {
            return;
        }
        const Quad was = q;
        for (int c = 0; c < 4; c++) { // (across: B A D C; upside down: D C B A; both: C D A B)
            const int from = c ^ turn;
            std::copy(was.corner[from], was.corner[from] + 2, q.corner[c]);
            std::copy(was.raw[from], was.raw[from] + 2, q.raw[c]);
            std::copy(was.view[from], was.view[from] + 3, q.view[c]);
            q.gouraud[c] = was.gouraud[from];
            q.nearness[c] = was.nearness[from];
        }
        q.flags &= ~(kQuadFlipH | kQuadFlipV);
        for (int axis = 0; axis < 3; axis++) { // (as command_keys.h has it)
            q.place[axis] = 0;
            for (int row = 0; row < 3; row++) {
                q.place[axis] += camera[row * 4 + axis] * (q.view[0][row] - camera[row * 4 + 3]);
            }
        }
    }
    uint64_t Looks(const Quad &q) {
        uint64_t h = 0xCBF29CE484222325ull;
        for (uint64_t v : {uint64_t{q.texture}, uint64_t{q.width}, uint64_t{q.height}, uint64_t{q.color}, uint64_t{q.mode}, uint64_t{q.flags}}) {
            h = (h ^ v) * 0x100000001B3ull;
        }
        return h;
    }
    uint64_t Point(const float (&raw)[2]) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(std::lround(raw[0] * 16))) << 32) | static_cast<uint32_t>(std::lround(raw[1] * 16));
    }
} // namespace

void Motion::Reset() {
    m_shown = {};
    m_next = {};
    m_erase.clear();
    m_floorSeen.clear();
    m_floorFrom.clear();
    m_since = 0;
    m_interval = 1;
}

// Finds each polygon's place in the picture before. False: the two are not of the same scene (a cut)
bool Motion::MatchDrawing(Drawing &to, const Drawing &old, const float (&shift)[3]) {
    if (shift[0] == 0 && shift[1] == 0 && shift[2] == 0) {
        return MatchPolygons(to, old);
    }
    Drawing before = old;
    for (Quad &q : before.quads) {
        for (int axis = 0; axis < 3; axis++) {
            q.place[axis] += shift[axis];
        }
    }
    for (int row = 0; row < 3; row++) {
        for (int axis = 0; axis < 3; axis++) {
            before.camera[row * 4 + 3] -= before.camera[row * 4 + axis] * shift[axis];
        }
    }
    return MatchPolygons(to, before);
}

bool Motion::CommonShift(const Drawing &to, const Drawing &before, float (&shift)[3]) {
    struct Votes {
        uint32_t count = 0;
        double sum[3] = {};
    };
    std::unordered_map<uint64_t, std::vector<uint32_t>> byKey;
    for (uint32_t j = 0; j < before.quads.size(); j++) {
        if (before.quads[j].solid) {
            byKey[before.quads[j].key].push_back(j);
        }
    }
    std::unordered_map<uint64_t, Votes> votes;
    uint32_t solid = 0, still = 0;
    for (const Quad &q : to.quads) {
        const auto found = q.solid ? byKey.find(q.key) : byKey.end();
        if (found == byKey.end() || found->second.size() > 24) {
            continue;
        }
        solid++;
        bool stays = false;
        for (uint32_t j : found->second) {
            uint64_t cell = 0;
            float d[3];
            for (int axis = 0; axis < 3; axis++) {
                d[axis] = q.place[axis] - before.quads[j].place[axis];
                cell = cell << 21 | (static_cast<uint64_t>(std::lround(d[axis] * 0.25f)) & 0x1FFFFF);
            }
            stays = stays || std::hypot(d[0], d[1], d[2]) < 2;
            Votes &v = votes[cell];
            v.count++;
            for (int axis = 0; axis < 3; axis++) {
                v.sum[axis] += d[axis];
            }
        }
        still += stays;
    }
    const auto most = std::max_element(votes.begin(), votes.end(), [](const auto &a, const auto &b) { return a.second.count < b.second.count; });
    if (solid < 40 || still * 2 > solid || most == votes.end() || most->second.count * 10 < solid * 3) {
        return false;
    }
    for (int axis = 0; axis < 3; axis++) {
        shift[axis] = static_cast<float>(most->second.sum[axis] / most->second.count);
    }
    static const bool trace = getenv("SATRECOMP_MOTION_TRACE") != nullptr;
    if (trace) {
        fprintf(stderr, "motion world: moved by %.1f %.1f %.1f (%u of %u)\n", shift[0], shift[1], shift[2], most->second.count, solid);
    }
    return true;
}

bool Motion::MatchPolygons(Drawing &to, const Drawing &before) {
    const size_t count = to.quads.size();
    to.from = to.quads;
    if (before.quads.empty()) {
        return true;
    }
    std::vector<uint8_t> known(count, 0), used(before.quads.size(), 0);
    std::unordered_map<uint64_t, std::vector<uint32_t>> byKey, byLooks;
    std::unordered_map<uint64_t, uint32_t> seen;
    std::vector<int> taken(count, -1);
    for (uint32_t i = 0; i < before.quads.size(); i++) {
        const Quad &q = before.quads[i];
        (q.key ? byKey[q.key] : byLooks[Looks(q)]).push_back(i);
    }
    size_t keyedHere = 0, keyedFound = 0, keyed = 0, alike = 0, followed = 0, still = 0;
    // Several polygons may have the same key (a floor tile laid many times): the closest pairs first, and no
    // farther than half the polygon's own size, or a tile just come into view would take its neighbour's place
    struct Pair {
        float distance, apart;
        uint32_t i, j;
    };
    std::vector<Pair> pairs;
    for (uint32_t i = 0; i < count; i++) {
        const Quad &q = to.quads[i];
        auto &map = q.key ? byKey : byLooks;
        keyedHere += q.key != 0;
        const auto found = map.find(q.key ? q.key : Looks(q));
        if (found == map.end()) {
            continue;
        }
        seen[q.key] += q.key != 0;
        for (uint32_t j : found->second) {
            const Quad &old = before.quads[j];
            float apart = 0; // (in the game's world, where that is known)
            if (q.solid && old.solid) {
                apart = std::hypot(q.place[0] - old.place[0], q.place[1] - old.place[1], q.place[2] - old.place[2]);
            }
            pairs.push_back({Distance(q, old), apart, i, j});
        }
    }
    // (drawn once in each of the two pictures: it is the same one, however far it went across the screen: a helicopter's
    // blade close to the camera)
    const auto single = [&](uint64_t key) {
        const auto there = byKey.find(key);
        const auto here = seen.find(key);
        return key && there != byKey.end() && there->second.size() == 1 && here != seen.end() && here->second == 1;
    };
    std::sort(pairs.begin(), pairs.end(), [](const Pair &a, const Pair &b) { return a.apart + a.distance * 0.01f < b.apart + b.distance * 0.01f; });
    for (const Pair &pair : pairs) {
        const Quad &q = to.quads[pair.i], &old = before.quads[pair.j];
        if (known[pair.i] || used[pair.j]) {
            continue;
        }
        float limit = q.key ? kFarKeyed : kFarAlike;
        if (q.solid && old.solid) {
            limit = pair.apart < 2 ? 1e6f : pair.apart < 200 ? (single(q.key) ? 1e6f : kFarKeyed) : 0; // (standing still in the world; or moving)
            if (pair.apart >= 2 && old.rests && (byKey[q.key].size() > 1 || seen[q.key] > 1)) {
                // One of several alike that stood still: not the tile next to it
                const auto &v = q.view;
                const float across = std::max(std::hypot(v[0][0] - v[2][0], v[0][1] - v[2][1], v[0][2] - v[2][2]),
                                              std::hypot(v[1][0] - v[3][0], v[1][1] - v[3][1], v[1][2] - v[3][2]));
                limit = pair.apart < across * 0.3f ? limit : -1;
            }
        } else if (q.key && (byKey[q.key].size() > 1 || seen[q.key] > 1)) {
            const float across = std::max(std::hypot(q.corner[0][0] - q.corner[2][0], q.corner[0][1] - q.corner[2][1]),
                                          std::hypot(q.corner[1][0] - q.corner[3][0], q.corner[1][1] - q.corner[3][1]));
            limit = std::clamp(across * 0.35f, 6.0f, kFarKeyed);
        }
        if (pair.distance > limit) {
            continue;
        }
        used[pair.j] = 1;
        known[pair.i] = 1;
        taken[pair.i] = static_cast<int>(pair.j);
        std::copy(&old.corner[0][0], &old.corner[0][0] + 8, &to.from[pair.i].corner[0][0]);
        std::copy(&old.view[0][0], &old.view[0][0] + 12, &to.from[pair.i].view[0][0]);
        to.from[pair.i].solid = old.solid;
        to.from[pair.i].depth = old.depth;
        to.from[pair.i].texture = old.texture;
        to.from[pair.i].width = old.width;
        to.from[pair.i].height = old.height;
        to.from[pair.i].color = old.color;
        to.from[pair.i].flags = old.flags;
        // (a large face is placed less exactly, from whole coordinates and a turning camera: it is given a little more)
        const auto &v = q.view;
        const float large = std::max(std::hypot(v[0][0] - v[2][0], v[0][1] - v[2][1], v[0][2] - v[2][2]), std::hypot(v[1][0] - v[3][0], v[1][1] - v[3][1], v[1][2] - v[3][2]));
        to.quads[pair.i].rests = q.solid && old.solid && pair.apart < (large > 60 ? std::min(2 + large * 0.04f, 10.0f) : 2.0f);
        (q.key ? keyed : alike)++;
        keyedFound += q.key != 0;
    }
    // The camera went elsewhere (another shot of the same place): turned or moved farther than in one picture
    if (!to.readBack && keyedFound >= 20) {
        const float (&a)[12] = before.camera, (&b)[12] = to.camera;
        float trace3 = 0, eye[3] = {};
        for (int row = 0; row < 3; row++) {
            for (int axis = 0; axis < 3; axis++) {
                trace3 += a[row * 4 + axis] * b[row * 4 + axis];
                eye[axis] += a[row * 4 + axis] * a[row * 4 + 3] - b[row * 4 + axis] * b[row * 4 + 3];
            }
        }
        const float turned = std::acos(std::clamp((trace3 - 1) * 0.5f, -1.0f, 1.0f)) * 57.29578f;
        const float went = std::hypot(eye[0], eye[1], eye[2]);
        static const bool trace = getenv("SATRECOMP_MOTION_TRACE") != nullptr;
        if (trace) {
            fprintf(stderr, "motion camera: %.1f degrees, %.1f; eye %.1f %.1f %.1f, found %zu of %zu\n", turned, went, eye[0], eye[1], eye[2], keyedFound, keyedHere);
        }
        // Swinging around what it looks at (the player) is no cut: that point, somewhere ahead, stays where it is
        bool around = false;
        for (float d = 60; d <= 240 && turned < kSwing; d += 6) {
            float off[3];
            for (int axis = 0; axis < 3; axis++) {
                off[axis] = eye[axis] + (b[8 + axis] - a[8 + axis]) * d;
            }
            around = around || std::hypot(off[0], off[1], off[2]) < 10;
        }
        if (trace && turned > 5) {
            fprintf(stderr, "motion camera: around %d\n", around);
        }
        if ((turned > kCutTurn && !around) || (!around && went > kCutMove && went > 4 * m_went)) {
            keyedFound = 0;
        }
        m_went = went;
    }
    // (or the scene is over: a title or a loading screen, before which the game draws one large polygon to wipe the framebuffer.
    // What is left of the scene must not stay over it as faces lost by mistake)
    const size_t keyedBefore = std::count_if(before.quads.begin(), before.quads.end(), [](const Quad &q) { return q.key != 0; });
    const bool over = keyedBefore >= 40 && keyedHere * 5 < keyedBefore && keyedFound * 5 < keyedBefore;
    if (over || (keyedHere >= 40 && keyedFound * 5 < keyedHere)) {
        to.from = to.quads;
        m_stats.cuts++;
        if (getenv("SATRECOMP_MOTION_TRACE")) {
            fprintf(stderr, "motion %s: cut, %zu of %zu found\n", to.readBack ? "effect" : "scene", keyedFound, keyedHere);
        }
        return to.readBack; // (an effect's own does not stop the scene)
    }
    // New ones go with the neighbours they share corners with; one with no such neighbour, with the nearest
    std::unordered_map<uint64_t, std::array<float, 2>> moved;
    for (uint32_t i = 0; i < count; i++) {
        if (known[i] && to.quads[i].key) {
            for (int c = 0; c < 4; c++) {
                moved[Point(to.quads[i].raw[c])] = {to.from[i].corner[c][0] - to.quads[i].corner[c][0],
                                                    to.from[i].corner[c][1] - to.quads[i].corner[c][1]};
            }
        }
    }
    // Things that came into being in plain sight (a flash): shown from this picture on, not before. (What the camera
    // only now comes to see was out of its view, or too close.) A thing: the new polygons that share corners
    std::vector<uint32_t> thing(count);
    std::unordered_map<uint64_t, uint32_t> corners;
    auto root = [&](uint32_t i) {
        while (thing[i] != i) {
            i = thing[i] = thing[thing[i]];
        }
        return i;
    };
    std::vector<uint8_t> sight(count, 0);
    for (uint32_t i = 0; i < count; i++) {
        thing[i] = i;
        const Quad &q = to.quads[i];
        if (known[i] || !q.key || !q.solid) {
            continue;
        }
        for (const auto &v : q.view) {
            uint64_t at = 0;
            for (float axis : v) {
                at = at << 21 | (static_cast<uint64_t>(std::lround(axis * 4)) & 0x1FFFFF);
            }
            thing[root(i)] = root(corners.try_emplace(at, i).first->second);
        }
        Quad old = q;
        Seen(q, to.camera, before.camera, old);
        sight[i] = Side(q) * Side(old) > 0;
        float middle[3] = {};
        for (const auto &v : old.view) {
            sight[i] = sight[i] && v[2] > 34;
            for (int axis = 0; axis < 3; axis++) {
                middle[axis] += v[axis] * 0.25f;
            }
        }
        sight[i] = sight[i] && std::fabs(middle[0]) * q.focal[0] < q.center[0] * middle[2] && std::fabs(middle[1]) * q.focal[1] < q.center[1] * middle[2];
    }
    std::unordered_map<uint32_t, std::array<uint32_t, 2>> things; // polygons; those in plain sight
    for (uint32_t i = 0; i < count; i++) {
        if (!known[i] && to.quads[i].key && to.quads[i].solid) {
            auto &one = things[root(i)];
            one[0]++;
            one[1] += sight[i];
        }
    }
    const auto posesBefore = Poses(before.quads), posesNow = Poses(to.quads);
    for (uint32_t i = 0; i < count; i++) {
        const Quad &q = to.quads[i];
        if (known[i] || !q.key) {
            still += !known[i];
            continue;
        }
        if (q.solid && Carried(q, posesBefore, to.from[i])) { // (of a figure that moves by itself: with its arm, its leg)
            to.quads[i].fade = 1;
            followed++;
            continue;
        }
        if (q.solid) { // where the camera before would have seen it
            Seen(q, to.camera, before.camera, to.from[i]);
            to.quads[i].lone = true;
            to.quads[i].pops = things[root(i)][1] * 4 >= things[root(i)][0] && !(m_depths && Large(q));
            // (a face this large is the level's, though this is the first picture it is in)
            const auto &v = q.view;
            to.quads[i].rests = !to.quads[i].pops && std::max(std::hypot(v[0][0] - v[2][0], v[0][1] - v[2][1], v[0][2] - v[2][2]),
                                         std::hypot(v[1][0] - v[3][0], v[1][1] - v[3][1], v[1][2] - v[3][2])) > 60;
            followed++;
            continue;
        }
        bool has[4];
        std::array<float, 2> by[4], mean{0, 0};
        int n = 0;
        for (int c = 0; c < 4; c++) {
            const auto it = moved.find(Point(q.raw[c]));
            has[c] = it != moved.end();
            if (has[c]) {
                by[c] = it->second;
                mean[0] += by[c][0];
                mean[1] += by[c][1];
                n++;
            }
        }
        to.quads[i].fade = 1;
        if (!n) {
            still++;
            continue;
        }
        followed++;
        for (int c = 0; c < 4; c++) {
            to.from[i].corner[c][0] += has[c] ? by[c][0] : mean[0] / n;
            to.from[i].corner[c][1] += has[c] ? by[c][1] : mean[1] / n;
        }
    }
    // Those that left: drawn as before until this picture is reached, going with their neighbours, or a hole
    // would open a field or two early where the game turned one away
    std::unordered_map<uint64_t, std::array<float, 2>> gone;
    std::vector<int> became(before.quads.size(), -1);
    for (const Pair &pair : pairs) {
        if (known[pair.i] == 1 && used[pair.j] == 1 && became[pair.j] < 0 && taken[pair.i] == static_cast<int>(pair.j)) {
            became[pair.j] = static_cast<int>(pair.i);
            const Quad &q = to.quads[pair.i], &old = before.quads[pair.j];
            for (int c = 0; c < 4 && q.key; c++) {
                gone[Point(old.raw[c])] = {q.corner[c][0] - old.corner[c][0], q.corner[c][1] - old.corner[c][1]};
            }
        }
    }
    // Ground the game drew under a figure stays under it, though the order may have changed around them (only what stands
    // still in the world: a figure sits in a helicopter that flies): per polygon of the picture before, the first of those drawn after it, where it is now
    std::vector<int> above(before.quads.size() + 1, static_cast<int>(count));
    for (size_t j = before.quads.size(); j-- > 0;) {
        const Quad &old = before.quads[j];
        above[j] = became[j] >= 0 && old.body ? std::min(above[j + 1], became[j]) : above[j + 1];
    }
    to.under.clear();
    for (size_t j = 0; j < before.quads.size(); j++) {
        if (became[j] >= 0 && above[j] < became[j] && Level(before.quads[j])) {
            to.under.emplace_back(static_cast<uint32_t>(became[j]), static_cast<uint32_t>(above[j]));
        }
    }
    int after = -1;
    to.leaving.clear();
    int shade = -1; // (lostShade: the nearest face's)
    float shadeDepth = 1e9f;
    for (const Quad &q : to.quads) {
        const float depth = std::fabs(q.view[0][2] + q.view[1][2] + q.view[2][2] + q.view[3][2]);
        if (lostShade && q.solid && !(q.flags & kQuadFlat) && (q.color & 0xC000) == 0x4000 && depth < shadeDepth) {
            shadeDepth = depth;
            shade = q.color & lostShade;
        }
    }
    std::vector<Drawing::Leaving> kept;
    const auto figure = m_depths ? Figure(to.quads) : std::vector<std::array<float, 3>>{};
    int emptied = -1; // (the last of the flat ones before the first face)
    while (emptied + 1 < static_cast<int>(count) && !to.quads[emptied + 1].solid) {
        emptied++;
    }
    emptied = emptied + 1 < static_cast<int>(count) ? emptied : -1;
    for (size_t j = 0; j < before.quads.size(); j++) {
        if (became[j] >= 0) {
            after = became[j];
            continue;
        }
        const Quad &old = before.quads[j];
        if (!old.key) {
            continue;
        }
        if (old.solid) {
            Drawing::Leaving &leaving = to.leaving.emplace_back(Drawing::Leaving{old, old, after});
            if (Carried(old, posesNow, leaving.quad)) {
                leaving.quad.fade = -1;
                continue;
            }
            leaving.after = Level(old) ? std::min(after, above[j] - 1) : after;
            Seen(old, before.camera, to.camera, leaving.quad);
            leaving.quad.lone = leaving.quad.gone = true;
            float nearest = 1e9f, farthest = -1e9f;
            for (const auto &corner : leaving.quad.view) {
                nearest = std::min(nearest, corner[2]);
                farthest = std::max(farthest, corner[2]);
            }
            if (shade >= 0 && nearest < 100 && !(old.flags & kQuadFlat) && (old.color & 0xC000) == 0x4000) {
                leaving.quad.color = leaving.from.color = static_cast<uint16_t>((old.color & ~lostShade) | shade);
            }
            static const bool why = getenv("SATRECOMP_MOTION_LOST") != nullptr;
            if (why && !to.readBack && farthest > kNearest) {
                fprintf(stderr, "motion   left: before %d side %d kept %d pops %d rests %d, from %.0f to %.0f away, at %.0f,%.0f %.0f,%.0f %.0f,%.0f %.0f,%.0f\n", Before(leaving.quad), Side(old) * Side(leaving.quad) > 0, old.kept, old.pops, old.rests, nearest, farthest,
                        old.corner[0][0], old.corner[0][1], old.corner[1][0], old.corner[1][1], old.corner[2][0], old.corner[2][1], old.corner[3][0], old.corner[3][1]);
            }
            // Does it cross the edge of the view, or is it wholly outside (all four corners past the same side)
            const Quad &now = leaving.quad;
            int past[4] = {};
            for (const auto &v : now.view) {
                past[0] += v[0] * now.focal[0] < -now.center[0] * 1.35f * v[2];
                past[1] += v[0] * now.focal[0] > now.center[0] * 1.35f * v[2];
                past[2] += v[1] * now.focal[1] < -now.center[1] * v[2];
                past[3] += v[1] * now.focal[1] > now.center[1] * v[2];
            }
            const bool across = past[0] + past[1] + past[2] + past[3] > 0;
            const bool outside = nearest > kNearest && std::max({past[0], past[1], past[2], past[3]}) == 4;
            // The game turns away a whole polygon once one corner is closer than it can draw: a wall the camera
            // comes to would vanish. One that stood still in the world stays, for as long as that is the reason.
            // It also forgets a wall for a picture or two now and then: a few pictures' grace for any other
            if (keepLost && !to.readBack && old.rests && !single(old.key) && !(m_depths ? Covers(leaving.quad, figure) : Before(leaving.quad)) && (nearest < kTurnedAway || old.kept < (across ? kLongGrace : kGrace)) && !outside && farthest > kNearest && Side(old) * Side(leaving.quad) > 0) {
                kept.push_back(leaving);
                kept.back().quad.lone = false;
                // (depths compared: any place will do, once the game has emptied the screen with a flat one)
                kept.back().after = m_depths ? std::max(kept.back().after, emptied) : lostShade ? -1 : kept.back().after;
                kept.back().quad.kept = static_cast<uint8_t>(std::min(old.kept + 1, 255));
                to.leaving.pop_back();
            }
            continue;
        }
        bool has[4];
        std::array<float, 2> by[4], mean{0, 0};
        int n = 0;
        for (int c = 0; c < 4; c++) {
            const auto it = gone.find(Point(old.raw[c]));
            has[c] = it != gone.end();
            if (has[c]) {
                by[c] = it->second;
                mean[0] += by[c][0];
                mean[1] += by[c][1];
                n++;
            }
        }
        if (!n && !to.readBack) {
            continue;
        }
        Drawing::Leaving &leaving = to.leaving.emplace_back(Drawing::Leaving{old, old, after});
        leaving.quad.fade = -1;
        if (!n) {
            continue;
        }
        for (int c = 0; c < 4; c++) {
            leaving.quad.corner[c][0] += has[c] ? by[c][0] : mean[0] / n;
            leaving.quad.corner[c][1] += has[c] ? by[c][1] : mean[1] / n;
        }
    }
    // (debugging aid, SATRECOMP_MOTION_TRACE=1: every picture's polygons, and how many found again show another image)
    static const bool trace = getenv("SATRECOMP_MOTION_TRACE") != nullptr;
    if (trace) {
        size_t changed = 0, flat = 0;
        int shown = 0;
        for (uint32_t i = 0; i < count && shown < 6 && (still > 60 || getenv("SATRECOMP_MOTION_LOST")); i++) {
            const Quad &q = to.quads[i];
            if (known[i] || !q.key) {
                continue;
            }
            const auto it = byKey.find(q.key);
            shown++;
            fprintf(stderr, "motion   lost: at %.0f,%.0f world %.1f %.1f %.1f (%d);", q.raw[0][0], q.raw[0][1], q.place[0], q.place[1], q.place[2], q.solid);
            for (uint32_t j : it == byKey.end() ? std::vector<uint32_t>{} : it->second) {
                const Quad &o = before.quads[j];
                fprintf(stderr, " was %.0f,%.0f world %.1f %.1f %.1f;", o.raw[0][0], o.raw[0][1], o.place[0], o.place[1], o.place[2]);
            }
            fprintf(stderr, "\n");
        }
        for (const Pair &pair : pairs) {
            if (known[pair.i] && used[pair.j] && to.from[pair.i].corner[0][0] == before.quads[pair.j].corner[0][0]) {
                flat++;
                changed += to.quads[pair.i].texture != before.quads[pair.j].texture;
            }
        }
        fprintf(stderr, "motion %s: %zu polygons, %zu keyed, %zu alike, %zu followed, %zu still, new image %zu of %zu, after %u\n",
                to.readBack ? "effect" : "scene", count, keyed, alike, followed, still, changed, flat, m_since);
    }
    if (!kept.empty()) {
        // They become this picture's, each at its place in the order
        std::vector<Quad> quads, from;
        std::vector<int> now(count + 1, -1); // where the polygon before `after` + 1 is now
        size_t k = 0;
        for (size_t i = 0; i <= count; i++) {
            if (i) {
                quads.push_back(to.quads[i - 1]);
                from.push_back(to.from[i - 1]);
            }
            now[i] = static_cast<int>(quads.size()) - 1;
            for (Drawing::Leaving &leaving : kept) {
                if (leaving.after + 1 == static_cast<int>(i)) {
                    quads.push_back(leaving.quad);
                    from.push_back(leaving.from);
                    k++;
                }
            }
        }
        for (Drawing::Leaving &leaving : to.leaving) {
            leaving.after = now[leaving.after + 1];
        }
        for (auto &[which, place] : to.under) {
            which = static_cast<uint32_t>(now[which + 1]);
            place = static_cast<uint32_t>(now[place + 1]);
        }
        m_stats.kept += k;
        to.quads = std::move(quads);
        to.from = std::move(from);
    }
    m_stats.keyed += keyed;
    m_stats.alike += alike;
    m_stats.followed += followed;
    m_stats.still += still;
    return true;
}

void Motion::Match(Picture &picture, const Picture &before) {
    bool same = true;
    // The game may move its whole world at once, camera and all, with nothing changed on the screen (it keeps its
    // numbers small that way): the shift that most of the scene's polygons have in common is taken out
    float shift[3] = {};
    for (const Drawing &drawing : picture.drawings) {
        for (const Drawing &old : before.drawings) {
            if (!drawing.readBack && !old.readBack && !CommonShift(drawing, old, shift)) {
                std::fill(shift, shift + 3, 0.0f);
            }
        }
    }
    for (Drawing &drawing : picture.drawings) {
        drawing.from = drawing.quads;
        for (const Drawing &old : before.drawings) {
            if (old.readBack == drawing.readBack) {
                same = MatchDrawing(drawing, old, shift) && same;
                break;
            }
        }
    }
    if (!same) {
        for (Drawing &drawing : picture.drawings) {
            drawing.leaving.clear();
            drawing.under.clear();
            drawing.from = drawing.quads;
        }
    }
    m_stats.pictures++;
}

// The rotation screen on its way from one picture to the next, as the polygons are: without this what lies behind them
// moves at the game's own rate, and shakes against them
void Motion::MoveFloor(const Frame &frame, float t) {
    constexpr size_t kLines = 512, kPer = 8;
    // (the map comes round again after 1024 dots; farther than kCut in one picture, it is another view)
    constexpr float kRound = 1024, kCut = 128;
    if (!frame.floor.lines) {
        m_floorSeen.clear();
        m_floorFrom.clear();
        return;
    }
    const float *now = frame.floor.lines;
    if (t < 1 && m_floorFrom.size() == kLines * kPer) {
        m_floorOut.assign(now, now + kLines * kPer);
        bool follows = true;
        for (size_t line = 0; line < frame.floor.lineCount && line < kLines && follows; line++) {
            const float *to = now + line * kPer, *from = &m_floorFrom[line * kPer];
            if (to[4] != 1 || from[4] != 1) {
                continue;
            }
            const float turns[2] = {std::round((to[0] - from[0]) / kRound) * kRound, std::round((to[1] - from[1]) / kRound) * kRound};
            for (int i = 0; i < 4; i++) {
                const float step = to[i] - from[i] - turns[i & 1];
                follows = follows && std::fabs(step) < kCut;
                m_floorOut[line * kPer + i] = to[i] - step * (1 - t);
            }
        }
        if (follows) {
            m_out.floor.lines = m_floorOut.data();
        }
    }
    m_floorSeen.assign(now, now + kLines * kPer);
}

// For the mist: the camera on its way from one picture to the next
void Motion::Look(const Frame &frame, float t) {
    m_time++;
    Frame::Mist &mist = m_out.mist;
    if (mist.density <= 0) {
        return;
    }
    mist.focal = 0;
    for (const Drawing &drawing : m_shown.drawings) {
        const auto model = std::find_if(drawing.quads.begin(), drawing.quads.end(), [](const Quad &q) { return q.solid && q.focal[0] > 0; });
        if (drawing.readBack || model == drawing.quads.end()) {
            continue;
        }
        mist.focal = model->focal[0];
        mist.center[0] = model->center[0] + (static_cast<float>(m_width) - frame.hardwareWidth) * 0.5f;
        mist.center[1] = model->center[1];
        const float (&to)[12] = drawing.camera;
        const float *from = m_lookedFrom;
        const auto eye = [](const float *c, int axis) { return -(c[axis] * c[3] + c[4 + axis] * c[7] + c[8 + axis] * c[11]); };
        float apart = 0, ahead = 0;
        for (int axis = 0; axis < 3; axis++) {
            apart += (eye(to, axis) - eye(from, axis)) * (eye(to, axis) - eye(from, axis));
            ahead += to[8 + axis] * from[8 + axis];
        }
        if (!m_looked || apart > 400 * 400 || ahead < 0.8f) { // (another shot)
            from = to;
        }
        for (int row = 0; row < 3; row++) {
            float length = 0;
            for (int axis = 0; axis < 3; axis++) {
                float &out = mist.camera[row * 4 + axis];
                out = from[row * 4 + axis] + (to[row * 4 + axis] - from[row * 4 + axis]) * t;
                length += out * out;
            }
            length = std::sqrt(std::max(length, 1e-9f));
            mist.camera[row * 4 + 3] = 0;
            for (int axis = 0; axis < 3; axis++) {
                mist.camera[row * 4 + axis] /= length;
                mist.camera[row * 4 + 3] -= mist.camera[row * 4 + axis] * (eye(from, axis) + (eye(to, axis) - eye(from, axis)) * t);
            }
        }
    }
    mist.time = static_cast<float>(m_time % 360000) / 60.0f;
}

const Frame &Motion::Apply(const Frame &frame) {
    if (frame.resetSprites || frame.spriteWidth != m_width || frame.spriteHeight != m_height) {
        Reset();
        m_width = frame.spriteWidth;
        m_height = frame.spriteHeight;
    }
    m_since++;
    m_depths = frame.levelDepth;
    for (const Vdp1Event &event : frame.events) {
        if (event.readBack && !m_next.drawings.empty()) {
            m_next.drawings.back().readBack = true;
        }
        switch (event.kind) {
        case Vdp1Event::Kind::Erase:
            m_erase.assign(1, frame.quads[event.firstQuad]);
            break;
        case Vdp1Event::Kind::Swap:
            if (!m_next.drawings.empty()) {
                m_looked = false;
                for (const Drawing &drawing : m_shown.drawings) {
                    if (!drawing.readBack) {
                        std::copy(drawing.camera, drawing.camera + 12, m_lookedFrom);
                        m_looked = true;
                    }
                }
                Match(m_next, m_shown);
                m_shown = std::move(m_next);
                m_next = {};
                m_interval = std::min<uint32_t>(m_since, 4);
                m_since = 0;
                m_floorFrom = m_floorSeen;
            }
            break;
        case Vdp1Event::Kind::Draw: {
            Drawing &drawing = m_next.drawings.emplace_back();
            drawing.quads.assign(frame.quads.begin() + event.firstQuad, frame.quads.begin() + event.firstQuad + event.quadCount);
            std::copy(event.camera, event.camera + 12, drawing.camera);
            for (Quad &q : drawing.quads) {
                Unturn(q, drawing.camera);
            }
            drawing.vram = std::make_shared<std::vector<uint8_t>>(frame.vram[event.vram]);
            break;
        }
        default: break;
        }
    }
    if (frame.readBack && !m_next.drawings.empty()) {
        m_next.drawings.back().readBack = true;
    }

    // (the frame of the swap is the first of the way: 1/3, 2/3, there)
    const float t = std::min(1.0f, static_cast<float>(m_since + 1) / static_cast<float>(m_interval));
    static_cast<FrameView &>(m_out) = frame;
    m_out.resetSprites = frame.resetSprites;
    m_out.events.clear();
    m_out.quads.clear();
    m_out.vram.clear();
    m_out.effect = false;
    MoveFloor(frame, t);
    Look(frame, t);
    if (m_shown.drawings.empty()) {
        return m_out;
    }
    // (debugging aid, SATRECOMP_MOTION_LIST=file: every polygon of the pictures, for work/outils/murs.py)
    static FILE *list = getenv("SATRECOMP_MOTION_LIST") ? fopen(getenv("SATRECOMP_MOTION_LIST"), "w") : nullptr;
    static uint32_t frames = 0;
    frames++;
    if (list && m_since == 0) {
        fprintf(list, "P %u %u %u %.1f\n", frames, m_width, m_height, frame.hardwareWidth);
        for (const Drawing &drawing : m_shown.drawings) {
            for (const Quad &q : drawing.quads) {
                fprintf(list, "%c %X %X %X %X %d %.1f %.1f %.1f", drawing.readBack ? 'E' : 'S', q.flags, q.mode, q.color, q.texture, q.solid,
                        (q.view[0][2] + q.view[1][2] + q.view[2][2] + q.view[3][2]) * 0.25f, q.depth, q.focal[0]);
                for (const auto &corner : q.corner) {
                    fprintf(list, " %.1f %.1f", corner[0], corner[1]);
                }
                for (const auto &v : q.view) {
                    fprintf(list, " (%.0f,%.0f,%.0f)", v[0], v[1], v[2]);
                }
                fprintf(list, " %.0f %.0f %.0f %.0f\n", q.clip[0], q.clip[1], q.clip[2], q.clip[3]);
            }
        }
        fflush(list);
    }
    for (int effect = 1; effect >= 0; effect--) {
        bool first = true;
        for (const Drawing &drawing : m_shown.drawings) {
            if (drawing.readBack != (effect != 0)) {
                continue;
            }
            Vdp1Event &event = m_out.events.emplace_back();
            event.kind = effect ? Vdp1Event::Kind::Effect : Vdp1Event::Kind::Shown;
            event.clear = first;
            event.firstQuad = static_cast<uint32_t>(m_out.quads.size());
            if (first && !effect && !m_erase.empty()) {
                m_out.quads.push_back(m_erase[0]);
                // (debugging aid, SATRECOMP_MOTION_HOLES=1: magenta wherever no polygon is)
                static const bool holes = getenv("SATRECOMP_MOTION_HOLES") != nullptr;
                if (holes) {
                    m_out.quads.back().color = 0xFC1F;
                }
            }
            first = false;
            const auto figure = frame.levelDepth ? Figure(drawing.quads) : std::vector<std::array<float, 3>>{};
            auto put = [&](const Quad &to, const Quad &from) {
                if (to.pops && t < 1 && !effect) {
                    return;
                }
                Quad &q = m_out.quads.emplace_back(to);
                const bool solid = to.solid && from.solid;
                if (solid) {
                    // In between in space; the backend puts it on the screen pixel by pixel, without the game's rounding
                    // to whole pixels, and with a corner behind the camera as well
                    float v[4][3], nearest = 1e9f, farthest = 0, x[4], y[4], cx = 0, cy = 0;
                    const float extra = (static_cast<float>(m_width) - frame.hardwareWidth) * 0.5f;
                    // (an effect: drawn by the game at half size, in the framebuffer's corner: at the picture's here)
                    const float middleX = effect ? to.center[0] * 2 + extra : to.center[0] + extra;
                    const float middleY = effect ? to.center[1] * 2 : to.center[1];
                    for (int c = 0; c < 4; c++) {
                        for (int axis = 0; axis < 3; axis++) {
                            v[c][axis] = from.view[c][axis] + (to.view[c][axis] - from.view[c][axis]) * t;
                        }
                        nearest = std::min(nearest, v[c][2]);
                        farthest = std::max(farthest, v[c][2]);
                    }
                    std::copy(&v[0][0], &v[0][0] + 12, &q.view[0][0]);
                    // (of a moving figure, in one of the two pictures only: until, or from when, it is turned away)
                    if (!effect && to.part && to.fade && Side(q) * Side(to.fade > 0 ? to : from) <= 0) {
                        m_out.quads.pop_back();
                        return;
                    }
                    if (farthest < kNearest || (to.lone && t < 1 && !effect && (frame.levelDepth ? Covers(q, figure) : Before(q) && !Before(to.gone ? from : to)))) {
                        m_out.quads.pop_back();
                        return;
                    }
                    for (int c = 0; c < 4; c++) {
                        const float z = v[c][2];
                        x[c] = v[c][0] * to.focal[0] + middleX * z;
                        y[c] = v[c][1] * to.focal[1] + middleY * z;
                        cx += x[c] / z * 0.25f;
                        cy += y[c] / z * 0.25f;
                    }
                    for (int c = 0; c < 4; c++) {
                        const float z = v[c][2];
                        if (nearest >= kNearest && (effect || !Translucent(q.mode))) {
                            // (a little over its neighbours, so that nothing shows between two of them)
                            const float dx = x[c] / z - cx, dy = y[c] / z - cy, far = std::max(std::hypot(dx, dy), 0.01f);
                            x[c] += dx / far * 0.3f * z;
                            y[c] += dy / far * 0.3f * z;
                        }
                        q.corner[c][0] = x[c];
                        q.corner[c][1] = y[c];
                        q.nearness[c] = z;
                    }
                    q.flags |= kQuadSpace;
                }
                for (int c = 0; c < 4 && !solid; c++) {
                    q.corner[c][0] = from.corner[c][0] + (to.corner[c][0] - from.corner[c][0]) * t;
                    q.corner[c][1] = from.corner[c][1] + (to.corner[c][1] - from.corner[c][1]) * t;
                }
                if (effect) {
                    // Drawn by the game at half size, in the framebuffer's corner: at the picture's here
                    const float extra = (static_cast<float>(m_width) - frame.hardwareWidth) * 0.5f;
                    for (auto &corner : q.corner) {
                        if (solid) {
                            break;
                        }
                        corner[0] = (corner[0] - extra) * 2 + extra;
                        corner[1] *= 2;
                    }
                    q.clip[0] = q.clip[0] <= 0 ? 0 : (q.clip[0] - extra) * 2 + extra;
                    q.clip[2] = (q.clip[2] - extra) * 2 >= frame.hardwareWidth - 2 ? static_cast<float>(m_width) : (q.clip[2] - extra) * 2 + extra;
                    q.clip[1] *= 2;
                    q.clip[3] *= 2;
                    q.lines = static_cast<uint16_t>(std::min(q.lines * 2, 0x3FFF));
                    // From one image to the next in the time between two pictures (the game changes a flame's 10 to
                    // 13 times a second), and in and out the same way
                    if (!(to.flags & kQuadFlat)) {
                        q.oldTexture = from.texture;
                        q.oldWidth = to.fade ? 0 : from.width;
                        q.oldHeight = to.fade ? 0 : from.height;
                        q.oldColor = from.color;
                        q.oldFlags = from.flags;
                        const bool same = !to.fade && from.texture == to.texture && from.color == to.color && from.flags == to.flags && from.width == to.width;
                        q.blend = same ? 1 : to.fade < 0 ? 1 - t : t;
                    }
                    // What is nearer than the whole effect hides it. (The game hides it too, by drawing in black
                    // what comes after it in its order: that misses large polygons, sorted by their middle)
                    if (!to.solid && to.depth > 0 && to.focal[0] > 0) {
                        const float depth = from.depth > 0 ? from.depth + (to.depth - from.depth) * t : to.depth;
                        const float size = std::max(std::fabs(q.corner[2][0] - q.corner[0][0]), std::fabs(q.corner[2][1] - q.corner[0][1]));
                        const float limit = std::max(depth - size * 0.5f * depth / to.focal[0], depth * 0.25f);
                        std::fill(q.nearness, q.nearness + 4, 1 / limit);
                    }
                }
            };
            // (sorted by `after` or not: a leaving polygon's place is that of the last one before it still there)
            std::vector<std::vector<uint32_t>> behind;
            if (t < 1 && !drawing.leaving.empty()) {
                behind.resize(drawing.quads.size() + 1);
                for (uint32_t k = 0; k < drawing.leaving.size(); k++) {
                    behind[drawing.leaving[k].after + 1].push_back(k);
                }
                for (uint32_t k : behind[0]) {
                    put(drawing.leaving[k].quad, drawing.leaving[k].from);
                }
            }
            std::vector<std::vector<uint32_t>> early;
            std::vector<bool> drawn(drawing.quads.size());
            if (!drawing.under.empty()) {
                early.resize(drawing.quads.size());
                for (const auto &[which, place] : drawing.under) {
                    early[place].push_back(which);
                    drawn[which] = true;
                }
            }
            for (size_t i = 0; i < drawing.quads.size(); i++) {
                if (!early.empty()) {
                    for (uint32_t k : early[i]) {
                        put(drawing.quads[k], drawing.from[k]);
                    }
                }
                if (!drawn[i]) {
                    put(drawing.quads[i], drawing.from[i]);
                }
                if (!behind.empty()) {
                    for (uint32_t k : behind[i + 1]) {
                        put(drawing.leaving[k].quad, drawing.leaving[k].from);
                    }
                }
            }
            if (!effect) {
                Stand(m_out.quads, event.firstQuad, frame.levelDepth);
            }
            // (debugging aid, SATRECOMP_MOTION_AT=x,y: what is drawn at that place of the picture, in points of the game)
            static const char *at = getenv("SATRECOMP_MOTION_AT");
            float ax = 0, ay = 0;
            if (at && !effect && sscanf(at, "%f,%f", &ax, &ay) == 2) {
                for (size_t i = event.firstQuad; i < m_out.quads.size(); i++) {
                    const Quad &q = m_out.quads[i];
                    if (!(q.flags & kQuadSpace)) {
                        const float low = std::min({q.corner[0][1], q.corner[1][1], q.corner[2][1], q.corner[3][1]}), high = std::max({q.corner[0][1], q.corner[1][1], q.corner[2][1], q.corner[3][1]});
                        if (low < ay && high > ay) {
                            fprintf(stderr, "motion at %u t %.2f: flat %X mode %X color %X %dx%d corners %.0f,%.0f %.0f,%.0f %.0f,%.0f %.0f,%.0f clip %.0f,%.0f\n", frames, t, q.texture, q.mode, q.color, q.width, q.height, q.corner[0][0], q.corner[0][1],
                                    q.corner[1][0], q.corner[1][1], q.corner[2][0], q.corner[2][1], q.corner[3][0], q.corner[3][1], q.clip[2], q.clip[3]);
                        }
                        continue;
                    }
                    int left = 0, right = 0;
                    for (int c = 0; c < 4; c++) {
                        const int d = (c + 1) & 3;
                        const float a1[3] = {q.corner[c][0], q.corner[c][1], q.nearness[c]}, b1[3] = {q.corner[d][0], q.corner[d][1], q.nearness[d]};
                        const float side = (a1[1] * b1[2] - a1[2] * b1[1]) * ax + (a1[2] * b1[0] - a1[0] * b1[2]) * ay + (a1[0] * b1[1] - a1[1] * b1[0]);
                        left += side >= 0;
                        right += side <= 0;
                    }
                    if (left == 4 || right == 4) {
                        fprintf(stderr, "motion at %u t %.2f: %X mode %X lone %d gone %d kept %d pull %.0f view", frames, t, q.texture, q.mode, q.lone, q.gone, q.kept, q.pull);
                        for (const auto &v : q.view) {
                            fprintf(stderr, " (%.0f,%.0f,%.0f)", v[0], v[1], v[2]);
                        }
                        fprintf(stderr, "\n");
                    }
                }
            }
            event.quadCount = static_cast<uint32_t>(m_out.quads.size()) - event.firstQuad;
            event.vram = static_cast<uint32_t>(m_out.vram.size());
            m_out.vram.push_back(*drawing.vram);
            m_out.effect = m_out.effect || effect;
        }
    }
    return m_out;
}

} // namespace satrecomp::video
