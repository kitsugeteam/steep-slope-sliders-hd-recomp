// Le tableau de progression, à gauche des surfeurs : une affiche comme celle du choix de la piste, sur un mur de chalet. Ce qui
// est débloqué y est nommé ou coché, le reste est un point d'interrogation. Tout est lu dans le bloc sauvegardé du jeu ;
// les règles sont celles de sa fin de course (0x0600C7A4)
constexpr int kBoardTime = 14;
struct Rider {
    int id;             // le personnage : sa case du bloc sauvegardé (0 : caché, 1 : là, 2 : a fini une course dans le temps)
    const char *name;   // (les noms que donne le jeu en l'annonçant ; les quatre premiers n'en ont pas)
};
constexpr uint32_t kSaved = 0x06078570, kInTime = 0x06060EDC;
constexpr Rider kRiders[8] = {{5, ""}, {1, ""}, {2, ""}, {0, ""}, {3, "SKIN HEAD"}, {7, "BOY"}, {6, "HERO"}, {4, "RACER"}};
struct Course {
    int number;
    const char *name;
    int rider;          // sa récompense (kRiders ; -1 : rien)
    bool time, score;   // ce qu'il faut battre
    int bestTime, bestScore; // les records du disque (30 par seconde ; points)
};
constexpr Course kBoard[7] = {{6, "EXTREME 00", -1, true, true, 2100, 800}, {4, "EXTREME 01", 5, true, true, 3000, 600}, {1, "EXTREME 02", 5, true, true, 3000, 1000},
                              {0, "EXTREME 03", 5, true, true, 3000, 1200}, {3, "ALPINE", 7, true, false, 2700, 0}, {5, "SNOW BOARD PARK", 6, false, true, 3600, 800},
                              {2, "HALF PIPE", 4, false, true, 1200, 1000}}; // (dans l'ordre du menu)
constexpr int kStrangers[9] = {8, 9, 12, 13, 10, 14, 15, 16, 11}; // les personnages cachés, dans l'ordre où ils viennent

int Reached(int id) { // (un octet : 0, 1 ou 2)
    return static_cast<int>(Ram32((kSaved + 35 + static_cast<uint32_t>(id)) & ~3u) >> (24 - 8 * ((kSaved + 35 + static_cast<uint32_t>(id)) & 3)) & 0xFF);
}
struct Progress {
    int riders[8], strangers[9], time[7], score[7], limit[7];
    int finished = 0, unlocked = 0;
    bool secret = false;
};
Progress Look() {
    Progress p{};
    static const char *asked = getenv("SSS_BORD"); // (essai : les 17 personnages, 0, 1 ou 2 ; puis les pistes battues, 0 ou 1)
    const auto given = [](size_t at, int otherwise) { return asked && strlen(asked) > at ? asked[at] - '0' : otherwise; };
    for (int i = 0; i < 8; i++) {
        p.riders[i] = given(static_cast<size_t>(i), Reached(kRiders[i].id));
        p.finished += p.riders[i] >= 2;
        p.unlocked += i >= 4 && p.riders[i] > 0;
    }
    for (int i = 0; i < 9; i++) {
        p.strangers[i] = given(static_cast<size_t>(8 + i), Reached(kStrangers[i]));
        p.unlocked += p.strangers[i] > 0;
    }
    for (int i = 0; i < 7; i++) {
        const auto course = static_cast<uint32_t>(kBoard[i].number);
        p.time[i] = static_cast<int>(Ram32(kSaved + 52 + course * 20));
        p.score[i] = static_cast<int>(Ram32(kSaved + 272 + course * 20));
        if (given(static_cast<size_t>(17 + i), 0)) {
            p.time[i] = kBoard[i].bestTime - 137, p.score[i] = kBoard[i].bestScore + 260;
        }
        p.limit[i] = static_cast<int>(Ram32(kInTime + course * 4));
    }
    p.secret = p.finished == 8;
    p.unlocked += p.secret ? 4 : 0;
    return p;
}
uint64_t Fingerprint(const Progress &p) {
    uint64_t print = Mix(1, static_cast<uint32_t>(satrecomp::ButtonName("b").size()));
    for (const char c : satrecomp::ButtonName("b")) {
        print = Mix(print, static_cast<uint32_t>(c));
    }
    const auto add = [&print](const auto &values) {
        for (const int value : values) {
            print = Mix(print, static_cast<uint32_t>(value) + 7);
        }
    };
    add(p.riders), add(p.strangers), add(p.time), add(p.score);
    return print;
}

std::string Clock(int time, bool whole = false) { // (30 par seconde)
    char text[24];
    if (whole || time % 30 == 0) {
        snprintf(text, sizeof(text), "%d:%02d", time / 1800, time / 30 % 60);
    } else {
        snprintf(text, sizeof(text), "%d:%02d.%02d", time / 1800, time / 30 % 60, time % 30 * 100 / 30);
    }
    return text;
}

// Le mur : des planches de bois, dans la neige
constexpr int kBands = 24;
void Wall(const lettrage::Canvas &to, float u, int band) { // (par bandes : elle demande du temps)
    const auto noise = [](float x, float y) {
        const auto at = [](int i, int j) { return static_cast<float>(Mix(static_cast<uint64_t>(i) * 7919 + 3, static_cast<uint32_t>(j)) >> 40 & 0xFF) / 255; };
        const int i = static_cast<int>(std::floor(x)), j = static_cast<int>(std::floor(y));
        float s = x - static_cast<float>(i), t = y - static_cast<float>(j);
        s = s * s * (3 - 2 * s), t = t * t * (3 - 2 * t);
        return (at(i, j) * (1 - s) + at(i + 1, j) * s) * (1 - t) + (at(i, j + 1) * (1 - s) + at(i + 1, j + 1) * s) * t;
    };
    constexpr float kPlank = 118;
    for (int py = to.height * band / kBands; py < to.height * (band + 1) / kBands; py++) {
        const float y = static_cast<float>(py) / u;
        for (int px = 0; px < to.width; px++) {
            const float x = static_cast<float>(px) / u, across = x / kPlank;
            const int plank = static_cast<int>(across);
            const float in = (across - static_cast<float>(plank)) * kPlank, side = std::min(in, kPlank - in);
            const float tone = 0.82f + 0.24f * static_cast<float>(Mix(77, static_cast<uint32_t>(plank)) >> 40 & 0xFF) / 255;
            const float grain = noise(in * 0.16f + static_cast<float>(plank) * 40, y * 0.006f) * 0.55f + noise(in * 0.5f + static_cast<float>(plank) * 90, y * 0.02f) * 0.45f;
            float light = tone * (0.62f + 0.5f * grain) * (0.75f + 0.25f * std::min(side / 9, 1.0f)) * (1.06f - 0.3f * y / 1080);
            light = side < 3 ? 0.2f : light;
            float r = 138 * light, g = 88 * light, b = 58 * light;
            // (la neige au pied, bleutée dans l'ombre du mur)
            const float snow = 1012 + 16 * noise(x * 0.011f, 5) - 10 * noise(x * 0.05f, 9), deep = std::clamp((y - snow) / 2 + 0.5f, 0.0f, 1.0f);
            const float white = std::min((y - snow) / 60, 1.0f) * 22 + 10 * noise(x * 0.03f, y * 0.08f);
            r += (206 + white - r) * deep, g += (218 + white - g) * deep, b += (238 + white * 0.7f - b) * deep;
            const auto level = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.0f, 255.0f)); };
            to.pixels[static_cast<size_t>(py) * to.width + px] = 0xFF000000u | level(b) << 16 | level(g) << 8 | level(r);
        }
    }
}

constexpr Rgb kShade{33, 28, 57}, kShadeLow{44, 36, 84}, kDark{23, 19, 47}, kInk{33, 18, 52}, kCream{240, 231, 223}, kSoft{178, 184, 214}, kFaint{70, 64, 112};
constexpr Rgb kUp{255, 157, 8}, kLow{239, 104, 9};
lettrage::Style Plain(Rgb ink) {
    return {ink, ink, false, {}, 0, {}, 0};
}
// Une ligne plus petite si la place manque
void Fitted(const lettrage::Canvas &to, float x, float y, float size, float room, const std::string &text, Rgb ink) {
    const float fit = std::min(size, size * room / std::max(lettrage::TextWidth(text, size), 1.0f));
    lettrage::Text(to, x, y + (size - fit) / 2, fit, -1, text, Plain(ink));
}
// Une case : orange et cochée (ou nommée) si c'est débloqué, sinon sombre avec un point d'interrogation. `waiting` : vide, à faire
void Slot(const lettrage::Canvas &to, float x, float y, float wide, float high, bool won, const std::string &name, bool waiting = false) {
    const float u = static_cast<float>(to.height) / 1080, round = 10 * u;
    lettrage::Box(to, x - 5 * u, y - 5 * u, wide + 10 * u, high + 10 * u, round + 5 * u, won ? kCream : kFaint, won ? kCream : kFaint, 1);
    lettrage::Box(to, x - 2 * u, y - 2 * u, wide + 4 * u, high + 4 * u, round + 2 * u, kDark, kDark, 1);
    lettrage::Box(to, x, y, wide, high, round, won ? kUp : kDark, won ? kLow : kShade, 1);
    if (waiting) {
        return;
    }
    if (!won) {
        const float size = high * 0.7f;
        lettrage::Text(to, x + wide / 2, y + (high - size) / 2 - 2 * u, size, 0, "?", {{255, 196, 60}, {240, 120, 20}, true, {90, 30, 60}, 10, {}, 0});
    } else if (name.empty()) {
        const float size = std::min(wide, high) * 0.66f;
        lettrage::Icon(to, x + (wide - size) / 2, y + (high - size) / 2, size, "check", Plain(kInk));
    } else {
        const float size = high * 0.4f, long_ = lettrage::TextWidth(name, size);
        const float fit = std::min(size, size * (wide - 20 * u) / long_);
        lettrage::Text(to, x + wide / 2, y + (high - fit) / 2, fit, 0, name, Plain(kInk));
    }
}
void Card(const lettrage::Canvas &to, float x, float y, float wide, float high) {
    const float u = static_cast<float>(to.height) / 1080;
    lettrage::Box(to, x - 3 * u, y - 3 * u, wide + 6 * u, high + 6 * u, 13 * u, kDark, kDark, 1);
    lettrage::Box(to, x, y, wide, high, 10 * u, kShade, kShadeLow, 1);
}

constexpr int kTitleLetters = 6, kShadows = 6, kPoster = kShadows + 3, kBoardSteps = kBands + kTitleLetters + kPoster + 11; // (dessinée par morceaux : le mur, les tracés du titre, l'affiche, son ombre et ses titres, les sept pistes, les trois cartes, le bas)
void DrawBoard(const lettrage::Canvas &to, float width, float height, const Progress &p, int step) {
    const float u = height / 1080, middle = width / 2;
    const float wide = std::min(1500 * u, width - 56 * u), left = middle - wide / 2, top = 34 * u, high = 966 * u;
    const float in = 40 * u, gap = 34 * u, course = (wide - 2 * in - gap) * 0.6f, side = wide - 2 * in - gap - course;
    const float first = top + 222 * u, x = left + in, right = x + course + gap;
    static constexpr Rgb kWords{232, 235, 246};
    const lettrage::Style head{kNavyTop, kNavyBottom, false, {}, 0, {}, 0};
    if (step < kBands) {
        Wall(to, u, step);
        return;
    }
    step -= kBands;
    if (step < kTitleLetters) {
        lettrage::Text({nullptr, 0, 0}, 0, 0, 84 * u, 0, std::string(1, "PROGES"[step]), kTitle);
        return;
    }
    step -= kTitleLetters;
    if (step < kShadows) { // (l'ombre de l'affiche sur le mur)
        const float far = static_cast<float>(12 - 2 * step) * u;
        lettrage::Box(to, left - far + 10 * u, top - far + 16 * u, wide + 2 * far, high + 2 * far, far + 6 * u, {20, 10, 8}, {20, 10, 8}, 0.12f);
        return;
    }
    if (step == kShadows) {
        lettrage::Box(to, left, top, wide, high, 5 * u, {240, 230, 240}, {240, 212, 214}, 1);
        for (const float bx : {left + 20 * u, left + wide - 20 * u}) {
            for (const float by : {top + 20 * u, top + high - 20 * u}) {
                lettrage::Dot(to, bx, by, 8 * u, {120, 112, 128}, 1);
                lettrage::Dot(to, bx - 2 * u, by - 2 * u, 4 * u, {214, 210, 222}, 1);
            }
        }
        return;
    }
    if (step == kShadows + 1) {
        lettrage::Text(to, middle, top + 24 * u, 34 * u, 0, "KEEP TRACK OF YOUR", {{20, 84, 200}, {240, 150, 40}, true, {24, 30, 90}, 9, {}, 0});
        return;
    }
    step -= kPoster - 1;
    if (step == 0) {
        lettrage::Text(to, middle, top + 74 * u, 84 * u, 0, "PROGRESS", kTitle);
        const std::string count = std::to_string(p.unlocked) + "/17";
        lettrage::Text(to, left + wide - in, top + 82 * u, 48 * u, 1, count, kWriting);
        lettrage::Text(to, left + wide - in, top + 142 * u, 20 * u, 1, "UNLOCKED", head);
        lettrage::Text(to, x + 8 * u, first - 36 * u, 24 * u, -1, "COURSES", head);
        lettrage::Text(to, x + course - 118 * u, first - 36 * u, 24 * u, 0, "RIDERS", head);
        lettrage::Text(to, right + 8 * u, first - 36 * u, 24 * u, -1, "SECRETS", head);
    } else if (step < 8) {
        const int i = step - 1;
        const Course &c = kBoard[i];
        const float y = first + static_cast<float>(i) * 97 * u, tall = 86 * u;
        const bool time = p.time[i] < c.bestTime, score = p.score[i] > c.bestScore;
        const bool beaten = (c.time && time) || (c.score && score);
        Card(to, x, y, course, tall);
        lettrage::Dot(to, x + 45 * u, y + tall / 2, 27 * u, beaten ? kCream : kFaint, 1);
        lettrage::Dot(to, x + 45 * u, y + tall / 2, 23 * u, beaten ? kLow : kDark, 1);
        if (beaten) {
            lettrage::Icon(to, x + 29 * u, y + tall / 2 - 16 * u, 32 * u, "check", Plain(kCream));
        }
        // (à battre : le temps, ou des points sans dépasser la limite)
        std::string goal = beaten ? "YOUR BEST: " : "BEAT ";
        const std::string points = std::to_string(p.score[i]) + " PTS", limit = " IN " + Clock(p.limit[i], true);
        const bool showTime = beaten ? c.time && time : c.time, showScore = beaten ? c.score && score : c.score;
        goal += showTime ? Clock(p.time[i]) : "";
        goal += showTime && showScore ? (beaten ? " / " : " OR ") : "";
        goal += showScore ? points + (beaten ? "" : limit) : "";
        const float slot = 204 * u;
        Fitted(to, x + 92 * u, y + 12 * u, 32 * u, course - 92 * u - slot - 34 * u, c.name, beaten ? kUp : kWords);
        Fitted(to, x + 92 * u, y + 53 * u, 22 * u, course - 92 * u - slot - 34 * u, goal, kSoft);
        if (c.rider >= 0) {
            Slot(to, x + course - slot - 16 * u, y + 13 * u, slot, tall - 26 * u, p.riders[c.rider] > 0, kRiders[c.rider].name);
        } else {
            lettrage::Text(to, x + course - slot / 2 - 16 * u, y + 34 * u, 18 * u, 0, "JUST FOR FUN", Plain(kSoft));
        }
    } else if (step < 11) {
        const int card = step - 8;
        const float tall = 215 * u, y = first + static_cast<float>(card) * (tall + 11.5f * u), pad = 22 * u, room = side - 2 * pad;
        Card(to, right, y, side, tall);
        static constexpr const char *kHeads[3] = {"ALL 8 RIDERS", "SECRET COURSES", "SECRET RIDERS"};
        const int guests = static_cast<int>(std::count_if(p.strangers, p.strangers + 9, [](int s) { return s > 0; }));
        const auto done = [&](int from, int to_) { return static_cast<int>(std::count_if(p.strangers + from, p.strangers + to_, [](int s) { return s >= 2; })); };
        const int total = card == 0 ? 8 : card == 1 ? 4 : 9, now = card == 0 ? p.finished : card == 1 ? (p.secret ? 4 : 0) : guests;
        lettrage::Text(to, right + pad, y + 20 * u, 28 * u, -1, kHeads[card], Plain(now == total ? kUp : kWords));
        lettrage::Text(to, right + side - pad, y + 20 * u, 28 * u, 1, std::to_string(now) + "/" + std::to_string(total), Plain(kUp));
        std::string words;
        if (card == 0) {
            words = "FINISH IN TIME WITH EACH RIDER";
        } else if (card == 1) {
            words = p.secret ? "PICK A LOCATION WITH L OR R HELD" : "FINISH WITH ALL 8 RIDERS";
        } else {
            words = guests == 0 ? "FINISH WITH ALL 8 RIDERS" : guests == 9 ? "PICK A RIDER WITH L OR R HELD"
                                 : "NEXT: FINISH WITH THESE 4 (" + std::to_string(guests < 8 ? done(0, 4) : done(4, 8)) + "/4)";
        }
        Fitted(to, right + pad, y + 60 * u, 22 * u, room, words, kSoft);
        const float space = 12 * u, slot = std::min((room - space * static_cast<float>(total - 1)) / static_cast<float>(total), 88 * u), tallSlot = std::min(slot * 1.25f, 88 * u);
        const float whole = slot * static_cast<float>(total) + space * static_cast<float>(total - 1);
        for (int i = 0; i < total; i++) {
            const bool won = card == 0 ? p.riders[i] >= 2 : card == 1 ? p.secret : p.strangers[i] > 0;
            Slot(to, right + side / 2 - whole / 2 + static_cast<float>(i) * (slot + space), y + 98 * u + (88 * u - tallSlot) / 2, slot, tallSlot, won, "", card == 0 && p.riders[i] == 1);
        }
    } else {
        // (en bas : le bouton du retour, et la direction)
        const std::string mark = Short(satrecomp::ButtonName("b"));
        const float size = 40 * u, y = top + high - 56 * u;
        const std::string back = "BACK TO THE RIDERS >";
        const float words = lettrage::TextWidth(back, 24 * u), wideMark = mark.empty() ? 0 : lettrage::HasIcon(mark) ? size : std::max(size, lettrage::TextWidth(mark, 20 * u) + 22 * u);
        float at = middle - (words + wideMark + 14 * u) / 2;
        if (!mark.empty()) {
            lettrage::Box(to, at - 3 * u, y - 3 * u, wideMark + 6 * u, size + 6 * u, size / 2 + 3 * u, {255, 255, 255}, {255, 255, 255}, 1);
            lettrage::Box(to, at, y, wideMark, size, size / 2, kNavyBottom, kNavyTop, 1);
            const lettrage::Style bright{{255, 190, 40}, {255, 120, 16}, false, {}, 0, {}, 0};
            if (lettrage::HasIcon(mark)) {
                lettrage::Icon(to, at + 9 * u, y + 9 * u, size - 18 * u, mark, bright);
            } else {
                lettrage::Text(to, at + wideMark / 2, y + 10 * u, 20 * u, 0, mark, bright);
            }
            at += wideMark + 14 * u;
        }
        lettrage::Text(to, at, y + 8 * u, 24 * u, -1, back, head);
    }
}

// L'affiche entière est gardée ; elle entre par la gauche, là où va la flèche
struct {
    std::vector<uint32_t> picture;
    int width = 0, height = 0, step = 0;
    uint64_t print = 0;
} g_drawn;
bool BoardReady(int width, int height, bool all) { // un morceau de plus, ou tout
    const Progress now = Look();
    const uint64_t print = Fingerprint(now);
    if (g_drawn.width != width || g_drawn.height != height || g_drawn.print != print) {
        g_drawn.picture.assign(static_cast<size_t>(width) * height, 0);
        g_drawn.width = width, g_drawn.height = height, g_drawn.step = 0, g_drawn.print = print;
    }
    while (g_drawn.step < kBoardSteps) {
        static const bool timed = getenv("SSS_BORD_TEMPS") != nullptr; // (essai : la durée de chaque morceau)
        const auto began = std::chrono::steady_clock::now();
        const int step = g_drawn.step;
        DrawBoard({g_drawn.picture.data(), width, height}, static_cast<float>(width), static_cast<float>(height), now, g_drawn.step++);
        if (timed) {
            fprintf(stderr, "tableau %d: %.1f ms\n", step, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count());
        }
        if (!all) {
            break;
        }
    }
    return g_drawn.step == kBoardSteps;
}
void ShowBoard(uint32_t *pixels, int width, int height) {
    BoardReady(width, height, true);
    const float left = 1 - static_cast<float>(g_board.shown) / kBoardTime;
    const int away = static_cast<int>(static_cast<float>(width) * left * left * left);
    for (int y = 0; y < height && away < width; y++) {
        memcpy(pixels + static_cast<size_t>(y) * width, g_drawn.picture.data() + static_cast<size_t>(y) * width + away, static_cast<size_t>(width - away) * 4);
    }
}
bool PreparingBoard() {
    return (g_riders.since < 4 || g_choice.since < 4) && (g_drawn.step < kBoardSteps || g_drawn.print != Fingerprint(Look()));
}
