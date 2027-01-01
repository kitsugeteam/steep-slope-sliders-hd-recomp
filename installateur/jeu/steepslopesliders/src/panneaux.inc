// Ce que le portage dessine par-dessus l'image : les boutons pendant une course, le choix de l'heure et du temps
using lettrage::Rgb;
constexpr Rgb kNavyTop{14, 22, 54}, kNavyBottom{28, 46, 104}, kPale{212, 226, 242}, kOrangeTop{255, 158, 16}, kOrangeBottom{240, 92, 12}, kPlum{36, 10, 48};
const lettrage::Style kWriting{kNavyTop, kNavyBottom, false, kPale, 19, {}, 0};
const lettrage::Style kTitle{kOrangeTop, kOrangeBottom, true, kPlum, 11, {206, 204, 246}, 9};

bool g_buttonsAway = false; // (un appui court sur Select, pendant une descente, les masque ou les remet)
bool Descending() {
    return g_sinceTime < 12;
}
bool ButtonsShown() {
    return satrecomp::FeatureOn("buttons") && Descending() && !g_buttonsAway;
}
void SelectTap() {
    if (satrecomp::FeatureOn("buttons") && Descending()) {
        g_buttonsAway = !g_buttonsAway;
    }
}
struct Helped {
    std::string marks[2], does;
};
std::array<Helped, 4> Help() { // (les trois actions, comme l'écran KEY CONFIG du jeu les a données)
    const auto mark = [](uint32_t at) {
        const uint32_t held = Ram32(at) >> 16;
        static constexpr std::pair<uint32_t, const char *> kButtons[] = {{0x0400, "a"}, {0x0100, "b"}, {0x0200, "c"}, {0x0040, "x"}, {0x0020, "y"}, {0x0010, "z"}};
        for (const auto &[bit, name] : kButtons) {
            if (held == bit) {
                return satrecomp::ButtonName(name);
            }
        }
        return std::string();
    };
    return {{{{mark(0x06078578), ""}, "JUMP"}, {{mark(0x0607857A), ""}, "GRAB"}, {{mark(0x0607857C), ""}, "FLIP"},
             {{satrecomp::ButtonName("l"), satrecomp::ButtonName("r")}, "TURN / SPIN"}}};
}
std::string Short(std::string mark) { // la marque d'un bouton, telle qu'elle est écrite dans sa pastille
    static constexpr std::pair<const char *, const char *> kShort[] = {
        {"lefttrigger", "LT"}, {"righttrigger", "RT"}, {"leftshoulder", "LB"}, {"rightshoulder", "RB"}, {"leftstick", "LS"}, {"rightstick", "RS"}};
    for (const auto &[from, to] : kShort) {
        if (mark == from) {
            return to;
        }
    }
    if (lettrage::HasIcon(mark)) {
        return mark;
    }
    for (char &c : mark) {
        c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    }
    return mark.size() > 8 ? mark.substr(0, 8) : mark;
}
void DrawButtons(const lettrage::Canvas &to) {
    const float u = static_cast<float>(to.height) / 1080, right = static_cast<float>(to.width) - 58 * u;
    float y = 560 * u;
    for (const Helped &help : Help()) {
        const float size = 54 * u, text = 34 * u;
        float x = right;
        for (int i = 1; i >= 0; i--) {
            if (help.marks[i].empty()) {
                continue;
            }
            const std::string mark = Short(help.marks[i]);
            const bool icon = lettrage::HasIcon(mark);
            const float wide = icon ? size : std::max(size, lettrage::TextWidth(mark, 26 * u) + 28 * u);
            x -= wide;
            lettrage::Box(to, x - 4 * u, y - 4 * u, wide + 8 * u, size + 8 * u, size / 2 + 4 * u, kPale, kPale, 1);
            lettrage::Box(to, x, y, wide, size, size / 2, kNavyBottom, kNavyTop, 1);
            const lettrage::Style bright{{255, 190, 40}, {255, 120, 16}, false, {}, 0, {}, 0};
            if (icon) {
                lettrage::Icon(to, x + 12 * u, y + 12 * u, size - 24 * u, mark, bright);
            } else {
                lettrage::Text(to, x + wide / 2, y + (size - 26 * u) / 2, 26 * u, 0, mark, bright);
            }
            x -= 14 * u;
        }
        lettrage::Text(to, x - 8 * u, y + (size - text) / 2, text, 1, help.does, kWriting);
        y += 74 * u;
    }
    // (en petit : le bouton qui les masque)
    if (const std::string mark = Short(satrecomp::ButtonName("select")); !mark.empty()) {
        const float size = 32 * u, wide = lettrage::TextWidth(mark, 16 * u) + 24 * u, x = right - wide;
        y += 4 * u;
        lettrage::Box(to, x - 3 * u, y - 3 * u, wide + 6 * u, size + 6 * u, size / 2 + 3 * u, kPale, kPale, 0.85f);
        lettrage::Box(to, x, y, wide, size, size / 2, kNavyBottom, kNavyTop, 0.95f);
        lettrage::Text(to, x + wide / 2, y + 8 * u, 16 * u, 0, mark, {{255, 190, 40}, {255, 120, 16}, false, {}, 0, {}, 0});
        lettrage::Text(to, x - 16 * u, y + 5 * u, 22 * u, 1, "HIDE", kWriting);
    }
}

// Le panneau, posé sur la photo de l'affiche (composé avec Astra, art/police_hd) : deux lignes, tous les choix à la fois.
// La neige choisie tombe derrière
constexpr const char *kTimeNames[kTimes] = {"RANDOM", "DAWN", "DAY", "DUSK", "NIGHT"}, *kTimeIcons[kTimes] = {"random", "dawn", "day", "dusk", "night"};
constexpr const char *kWeatherNames[kWeathers] = {"RANDOM", "CLEAR", "SNOW", "STORM"}, *kWeatherIcons[kWeathers] = {"random", "clear", "snow", "storm"};
void DrawChoice(const lettrage::Canvas &to) {
    const float u = static_cast<float>(to.height) / 1080, middle = static_cast<float>(to.width) / 2 + 2 * u;
    const float in = static_cast<float>(g_choice.shown) / kPanelTime, entered = 1 - (1 - in) * (1 - in) * (1 - in), eased = 1;
    const float wide = 776 * u, high = 576 * u, left = middle - wide / 2, top = 383 * u + (1 - entered) * 26 * u;
    static constexpr Rgb kDeep{33, 28, 57}, kDeepLow{44, 36, 84}, kInk{33, 18, 52}, kCream{240, 231, 223}, kWords{229, 232, 244}, kGrey{149, 154, 187};
    lettrage::Box(to, left - 6 * u, top - 6 * u, wide + 12 * u, high + 12 * u, 16 * u, {217, 220, 239}, {217, 220, 239}, eased);
    lettrage::Box(to, left - 3 * u, top - 3 * u, wide + 6 * u, high + 6 * u, 13 * u, {23, 19, 47}, {23, 19, 47}, eased);
    lettrage::Box(to, left, top, wide, high, 10 * u, kDeep, kDeepLow, eased);
    static constexpr int kFlakes[kWeathers] = {16, 0, 45, 130};
    const bool storm = g_choice.weather == kStorm;
    for (int i = 0; i < kFlakes[g_choice.weather]; i++) {
        const uint64_t seed = Mix(0x5E11F1A6E5ull, static_cast<uint32_t>(i));
        const float deep = 0.35f + 0.65f * static_cast<float>(seed & 255) / 255, t = static_cast<float>(g_choice.clock);
        const float drift = storm ? -4.5f * deep * t : std::sin(t * 0.03f + static_cast<float>(i)) * 9;
        const float x = std::fmod(static_cast<float>(seed >> 8 & 0xFFF) + drift + 1.0e5f, 740.0f);
        const float y = std::fmod(static_cast<float>(seed >> 20 & 0xFFF) + (storm ? 4.5f : 1.8f) * deep * t, 560.0f);
        // (elle s'estompe aux bords du panneau)
        const float fade = std::clamp(std::min({x, 740 - x, y, 560 - y}) / 30, 0.0f, 1.0f);
        lettrage::Dot(to, left + (18 + x) * u, top + (15 + y) * u, (1.5f + 3 * deep) * u, {240, 245, 255}, 0.55f * deep * fade * eased);
    }
    lettrage::Text(to, middle, top + 24 * u, 60 * u, 0, "CONDITIONS", kTitle, eased);
    for (int row = 0; row < 2; row++) {
        const bool here = g_choice.row == row;
        const int value = row ? g_choice.weather : g_choice.time, count = row ? static_cast<int>(kWeathers) : static_cast<int>(kTimes);
        const float y = top + (112 + 226 * row) * u, step = (row ? 168.0f : 147.0f) * u, first = middle - step * static_cast<float>(count - 1) / 2;
        const Rgb head = here ? Rgb{255, 176, 26} : kGrey;
        const std::string name = row ? "WEATHER" : "TIME OF DAY";
        const float half = lettrage::TextWidth(name, 29 * u) / 2 + 24 * u;
        lettrage::Text(to, middle, y, 29 * u, 0, name, {head, head, false, {23, 19, 47}, 12, {}, 0}, eased);
        for (const float x : {left + 34 * u, middle + half}) {
            lettrage::Box(to, x, y + 12 * u, wide / 2 - half - 34 * u, 5 * u, 2.5f * u, head, head, eased);
        }
        // la plaque du choix, qui glisse d'un choix à l'autre
        const float slide = static_cast<float>(g_choice.slide[row]) / kSlideTime, back = slide * std::fabs(slide);
        const bool around = (g_choice.slide[row] > 0 && value == 0) || (g_choice.slide[row] < 0 && value == count - 1); // (du dernier au premier)
        const float plate = first + (static_cast<float>(value) - (around ? 0 : back)) * step, plateWide = 138 * u, plateTop = y + 42 * u, plateHigh = 138 * u;
        const float strong = eased * (around ? 1 - std::fabs(slide) : 1);
        const Rgb up = here ? Rgb{255, 157, 8} : Rgb{178, 184, 214}, low = here ? Rgb{239, 104, 9} : Rgb{140, 146, 184};
        lettrage::Box(to, plate - plateWide / 2 - 6 * u, plateTop - 6 * u, plateWide + 12 * u, plateHigh + 12 * u, 18 * u, kCream, kCream, strong * (here ? 1.0f : 0.55f));
        lettrage::Box(to, plate - plateWide / 2 - 3 * u, plateTop - 3 * u, plateWide + 6 * u, plateHigh + 6 * u, 15 * u, kInk, kInk, strong);
        lettrage::Box(to, plate - plateWide / 2, plateTop, plateWide, plateHigh, 12 * u, low, low, strong);
        lettrage::Box(to, plate - plateWide / 2, plateTop, plateWide, plateHigh - 40 * u, 12 * u, up, up, strong);
        for (int i = 0; i < count; i++) {
            const float x = first + static_cast<float>(i) * step;
            const Rgb ink = std::fabs(x - plate) < step / 2 ? kInk : here ? kWords : Rgb{176, 181, 210};
            const lettrage::Style plain{ink, ink, false, {}, 0, {}, 0};
            lettrage::Icon(to, x - 41 * u, plateTop + 10 * u, 82 * u, row ? kWeatherIcons[i] : kTimeIcons[i], plain, eased);
            lettrage::Text(to, x, plateTop + 107 * u, 20 * u, 0, row ? kWeatherNames[i] : kTimeNames[i], plain, eased);
        }
    }
    // (le fondu de l'entrée, d'un coup sur le tout)
    if (entered < 1) {
        const auto part = static_cast<uint32_t>(entered * 256);
        for (uint32_t *pixel = to.pixels, *end = pixel + static_cast<size_t>(to.width) * to.height; pixel != end; pixel++) {
            *pixel = (*pixel & 0xFFFFFF) | (*pixel >> 24) * part >> 8 << 24;
        }
    }
}
// Les tracés du panneau calculés un par un pendant que le menu montre l'affiche, pour qu'il s'ouvre sans attendre
constexpr int kToPrepare = 3 + 2 * (static_cast<int>(kTimes) + static_cast<int>(kWeathers));
int g_prepared = 0;
bool Preparing() {
    return Choosing() && g_choice.since < 8 && g_prepared < kToPrepare;
}
void Prepare(int height) {
    const lettrage::Canvas none{nullptr, 0, 0};
    const float u = static_cast<float>(height) / 1080;
    const int item = g_prepared++ - 3, choice = item / 2, weather = choice - kTimes;
    if (item == -3) {
        lettrage::Text(none, 0, 0, 60 * u, 0, "CONDITIONS", kTitle);
    } else if (item < 0) {
        lettrage::Text(none, 0, 0, 29 * u, 0, item == -2 ? "TIME OF DAY" : "WEATHER", kTitle);
    } else if (item % 2) {
        lettrage::Text(none, 0, 0, 20 * u, 0, weather < 0 ? kTimeNames[choice] : kWeatherNames[weather], kTitle);
    } else {
        lettrage::Icon(none, 0, 0, 82 * u, weather < 0 ? kTimeIcons[choice] : kWeatherIcons[weather], kTitle);
    }
}

#include "progres.inc"

bool OverlayShown() {
    return g_board.shown > 0 || PreparingBoard() || g_choice.shown > 0 || Preparing() || ButtonsShown();
}
uint64_t OverlaySerial() {
    if (g_board.shown > 0) {
        return Mix(3ull << 40 | static_cast<uint64_t>(g_board.shown), Fingerprint(Look()));
    }
    if (g_choice.shown > 0) {
        return 1ull << 40 | static_cast<uint64_t>(g_choice.clock) << 8 | static_cast<uint64_t>(g_choice.shown);
    }
    if (Preparing()) {
        return 2ull << 40 | static_cast<uint64_t>(g_prepared) << 1;
    }
    if (PreparingBoard()) {
        return 4ull << 40 | static_cast<uint64_t>(g_drawn.step) << 1;
    }
    uint64_t serial = satrecomp::ButtonName("select").size();
    for (const Helped &help : Help()) {
        for (const std::string &mark : help.marks) {
            for (const char c : mark + "|") {
                serial = Mix(serial, static_cast<uint32_t>(c));
            }
        }
    }
    return serial;
}
void Overlay(uint32_t *pixels, int width, int height) {
    const lettrage::Canvas to{pixels, width, height};
    if (g_board.shown > 0) {
        ShowBoard(pixels, width, height);
    } else if (g_choice.shown > 0) {
        DrawChoice(to);
    } else if (Preparing()) {
        Prepare(height);
    } else if (PreparingBoard()) {
        BoardReady(width, height, false);
    } else {
        DrawButtons(to);
    }
}
