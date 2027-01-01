// SPDX-License-Identifier: GPL-3.0-only
// The game's achievements (game.h): what has been earned and how far the others have come, kept in achievements.ini
// beside settings.ini. Nothing leaves the computer.
#include "game.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <map>

namespace satrecomp {

namespace {
    struct Kept {
        std::string when; // ("": not earned)
        int value = 0;    // a count, or bits (AchievementMark)
        bool bits = false;
    };
    std::map<std::string, Kept> g_kept;
    std::deque<const Achievement *> g_news;
    bool g_loaded = false;
    unsigned g_serial = 0;

    void Load() {
        if (g_loaded) {
            return;
        }
        g_loaded = true;
        const std::string path = DataFilePath("achievements.ini");
        if (path.empty()) {
            return;
        }
        recomp::Ini file(path);
        file.load();
        for (const Achievement &one : TheGame().achievements) {
            Kept &kept = g_kept[one.id];
            kept.when = file.get("earned", one.id);
            std::string value = file.get("progress", one.id);
            kept.bits = !value.empty() && value[0] == 'b';
            kept.value = std::max(0, std::atoi(value.c_str() + (kept.bits ? 1 : 0)));
        }
    }

    void Save(const std::string &id) {
        const std::string path = DataFilePath("achievements.ini");
        if (path.empty()) {
            return;
        }
        const Kept &kept = g_kept[id];
        recomp::Ini file(path);
        file.load();
        if (kept.value) {
            file.set("progress", id, (kept.bits ? "b" : "") + std::to_string(kept.value));
        }
        if (!kept.when.empty()) {
            file.set("earned", id, kept.when);
        }
        file.save();
    }

    const Achievement *Find(const char *id) {
        for (const Achievement &one : TheGame().achievements) {
            if (!std::strcmp(one.id, id)) {
                return &one;
            }
        }
        return nullptr;
    }

    int Count(const Kept &kept) {
        return kept.bits ? __builtin_popcount(static_cast<unsigned>(kept.value)) : kept.value;
    }

    void Update(const char *id, int value, bool bits, bool earn) {
        const Achievement *one = RunningAhead() ? nullptr : Find(id);
        if (!one) {
            return;
        }
        Load();
        Kept &kept = g_kept[id];
        if (!kept.when.empty()) {
            return;
        }
        const int next = bits ? kept.value | value : std::max(kept.value, value);
        const bool changed = next != kept.value;
        kept.value = next;
        kept.bits = bits;
        if (earn || (one->goal > 0 && Count(kept) >= one->goal)) {
            const std::time_t now = std::time(nullptr);
            char text[32] = "yes";
            if (const std::tm *local = std::localtime(&now)) {
                std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", local);
            }
            kept.when = text;
            g_news.push_back(one);
        } else if (!changed) {
            return;
        }
        Save(id);
    }
} // namespace

void EarnAchievement(const char *id) {
    Update(id, 0, false, true);
}
void AchievementCount(const char *id, int count) {
    Update(id, count, false, false);
}
void AchievementMark(const char *id, int part) {
    Update(id, 1 << part, true, false);
}

const Achievement *NextEarned() {
    if (g_news.empty()) {
        return nullptr;
    }
    const Achievement *one = g_news.front();
    g_news.pop_front();
    return one;
}

std::vector<AchievementLine> AchievementList() {
    Load();
    std::vector<AchievementLine> list;
    for (const Achievement &one : TheGame().achievements) {
        const Kept &kept = g_kept[one.id];
        list.push_back({&one, !kept.when.empty(), kept.when.substr(0, 10), one.goal > 0 ? std::min(Count(kept), one.goal) : 0});
    }
    return list;
}

void PlayMoved() {
    g_serial++;
}
unsigned PlaySerial() {
    return g_serial;
}

} // namespace satrecomp
