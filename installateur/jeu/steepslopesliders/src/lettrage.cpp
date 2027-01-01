// Voir lettrage.h. Chaque tracé devient une fois pour toutes, à la taille voulue, une carte des distances à son bord :
// le cœur est ce qui est dedans, les contours ce qui est à moins de tant dehors, et tout est lisse
#include "lettrage.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

namespace lettrage {

namespace {
struct Drawing {
    const char *name;
    float width;
    const char *path;
};
#include "dessins.inc" // kGlyphs, kIcons

constexpr float kCapital = 140, kIconBox = 200, kGap = 24, kSpace = 62;
constexpr int kMargin = 34; // unités gardées autour d'un tracé, pour ses contours

struct Segment {
    float x0, y0, x1, y1;
};
std::vector<Segment> Flatten(const char *path) {
    std::vector<Segment> out;
    float x = 0, y = 0, startX = 0, startY = 0;
    char command = 'M';
    const char *at = path;
    const auto number = [&at] {
        while (*at == ' ' || *at == ',') {
            at++;
        }
        char *end = nullptr;
        const float value = strtof(at, &end);
        at = end == at ? at + 1 : end;
        return value;
    };
    const auto line = [&](float toX, float toY) {
        if (toX != x || toY != y) {
            out.push_back({x, y, toX, toY});
        }
        x = toX;
        y = toY;
    };
    while (*at) {
        if (*at == ' ' || *at == ',') {
            at++;
            continue;
        }
        if (*at >= 'A' && *at <= 'Z') {
            command = *at++;
            if (command == 'Z') {
                line(startX, startY);
            }
            continue;
        }
        if (command == 'M') {
            x = startX = number();
            y = startY = number();
            command = 'L';
        } else if (command == 'L') {
            const float toX = number(), toY = number();
            line(toX, toY);
        } else if (command == 'Q' || command == 'C') {
            const bool cubic = command == 'C';
            const float x0 = x, y0 = y, ax = number(), ay = number();
            const float bx = cubic ? number() : 0, by = cubic ? number() : 0, toX = number(), toY = number();
            for (int i = 1; i <= 12; i++) {
                const float t = static_cast<float>(i) / 12, u = 1 - t;
                if (cubic) {
                    line(u * u * u * x0 + 3 * u * u * t * ax + 3 * u * t * t * bx + t * t * t * toX,
                         u * u * u * y0 + 3 * u * u * t * ay + 3 * u * t * t * by + t * t * t * toY);
                } else {
                    line(u * u * x0 + 2 * u * t * ax + t * t * toX, u * u * y0 + 2 * u * t * ay + t * t * toY);
                }
            }
        } else {
            at++;
        }
    }
    return out;
}

// Les distances au bord, en pixels (négatives dedans)
struct Map {
    int width = 0, height = 0, margin = 0;
    std::vector<float> distance;
};
const Map &MapOf(const Drawing &drawing, float scale, float boxHeight) {
    static std::map<std::pair<const Drawing *, int>, Map> kept;
    Map &map = kept[{&drawing, static_cast<int>(std::lround(scale * 4096))}];
    if (map.width) {
        return map;
    }
    const std::vector<Segment> segments = Flatten(drawing.path);
    map.margin = static_cast<int>(std::ceil(kMargin * scale)) + 1;
    map.width = static_cast<int>(std::ceil(drawing.width * scale)) + 2 * map.margin;
    map.height = static_cast<int>(std::ceil(boxHeight * scale)) + 2 * map.margin;
    map.distance.resize(static_cast<size_t>(map.width) * map.height);
    for (int py = 0; py < map.height; py++) {
        for (int px = 0; px < map.width; px++) {
            const float x = (static_cast<float>(px - map.margin) + 0.5f) / scale, y = (static_cast<float>(py - map.margin) + 0.5f) / scale;
            float nearest = 1e9f;
            bool inside = false;
            for (const Segment &s : segments) {
                const float dx = s.x1 - s.x0, dy = s.y1 - s.y0;
                const float t = std::clamp(((x - s.x0) * dx + (y - s.y0) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
                const float ex = x - s.x0 - t * dx, ey = y - s.y0 - t * dy;
                nearest = std::min(nearest, ex * ex + ey * ey);
                if ((s.y0 > y) != (s.y1 > y) && x < s.x0 + (y - s.y0) / dy * dx) {
                    inside = !inside;
                }
            }
            map.distance[static_cast<size_t>(py) * map.width + px] = std::sqrt(nearest) * scale * (inside ? -1.0f : 1.0f);
        }
    }
    return map;
}

void Put(uint32_t &pixel, Rgb c, float alpha) {
    if (alpha <= 0.002f) {
        return;
    }
    if (alpha >= 0.998f || pixel >> 24 == 255) { // (le plus courant : plein, ou sur du plein)
        const auto level = [](float v) { return static_cast<uint32_t>(v + 0.5f); };
        const uint32_t part = alpha >= 0.998f ? 256 : static_cast<uint32_t>(alpha * 256 + 0.5f);
        const auto mix = [&](int shift, float over) { return (level(over) * part + (pixel >> shift & 0xFF) * (256 - part)) >> 8 << shift; };
        pixel = 0xFF000000u | mix(16, c.b) | mix(8, c.g) | mix(0, c.r);
        return;
    }
    const float under = static_cast<float>(pixel >> 24) / 255, total = alpha + under * (1 - alpha);
    const auto mix = [&](int shift, float over) {
        const float value = (over * alpha + static_cast<float>(pixel >> shift & 0xFF) * under * (1 - alpha)) / total;
        return static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, 255.0f))) << shift;
    };
    pixel = static_cast<uint32_t>(std::lround(total * 255)) << 24 | mix(16, c.b) | mix(8, c.g) | mix(0, c.r);
}
Rgb Between(Rgb a, Rgb b, float t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

struct Placed {
    const Map *map;
    int x, y;
};
// Les contours de tous les tracés d'abord, puis leurs cœurs : une lettre ne mord pas sur sa voisine
void Paint(const Canvas &to, const std::vector<Placed> &placed, float top, float height, float scale, const Style &style, float alpha) {
    const float edge = style.edgeWidth * scale, halo = edge + style.haloWidth * scale;
    const auto pass = [&](float reach, auto &&color) {
        int left = to.width, right = 0, up = to.height, down = 0;
        for (const Placed &p : placed) {
            left = std::min(left, p.x), right = std::max(right, p.x + p.map->width);
            up = std::min(up, p.y), down = std::max(down, p.y + p.map->height);
        }
        left = std::max(left, 0), up = std::max(up, 0), right = std::min(right, to.width), down = std::min(down, to.height);
        if (left >= right) {
            return;
        }
        std::vector<float> row(static_cast<size_t>(right - left));
        for (int y = up; y < down; y++) {
            std::fill(row.begin(), row.end(), 0.0f);
            for (const Placed &p : placed) {
                if (y < p.y || y >= p.y + p.map->height) {
                    continue;
                }
                const float *distance = &p.map->distance[static_cast<size_t>(y - p.y) * p.map->width];
                for (int x = std::max(left, p.x); x < std::min(right, p.x + p.map->width); x++) {
                    float &covered = row[static_cast<size_t>(x - left)];
                    covered = std::max(covered, std::clamp(reach + 0.5f - distance[x - p.x], 0.0f, 1.0f));
                }
            }
            const Rgb c = color((static_cast<float>(y) + 0.5f - top) / height);
            for (int x = left; x < right; x++) {
                Put(to.pixels[static_cast<size_t>(y) * to.width + x], c, row[static_cast<size_t>(x - left)] * alpha);
            }
        }
    };
    if (halo > edge) {
        pass(halo, [&](float) { return style.halo; });
    }
    if (edge > 0) {
        pass(edge, [&](float) { return style.edge; });
    }
    pass(0, [&](float at) {
        const float t = std::clamp(at, 0.0f, 1.0f);
        return Between(style.top, style.bottom, style.split ? std::clamp((t - 0.52f) * height + 0.5f, 0.0f, 1.0f) : t);
    });
}
const Drawing *Glyph(char c) {
    for (const Drawing &d : kGlyphs) {
        if (d.name[0] == c) {
            return &d;
        }
    }
    return nullptr;
}
const Drawing *IconOf(const std::string &name) {
    for (const Drawing &d : kIcons) {
        if (name == d.name) {
            return &d;
        }
    }
    return nullptr;
}
} // namespace

float TextWidth(const std::string &text, float height) {
    float width = 0;
    for (const char c : text) {
        const Drawing *glyph = Glyph(c);
        width += glyph ? glyph->width + kGap : kSpace;
    }
    return std::max(width - kGap, 0.0f) * height / kCapital;
}
void Text(const Canvas &to, float x, float y, float height, int align, const std::string &text, const Style &style, float alpha) {
    const float scale = height / kCapital, width = TextWidth(text, height);
    x -= align > 0 ? width : align == 0 ? width / 2 : 0;
    std::vector<Placed> placed;
    for (const char c : text) {
        const Drawing *glyph = Glyph(c);
        if (glyph) {
            const Map &map = MapOf(*glyph, scale, kCapital + 20);
            placed.push_back({&map, static_cast<int>(std::lround(x)) - map.margin, static_cast<int>(std::lround(y)) - map.margin});
        }
        x += (glyph ? glyph->width + kGap : kSpace) * scale;
    }
    Paint(to, placed, y, height, scale, style, alpha);
}
bool HasIcon(const std::string &name) {
    return IconOf(name) != nullptr;
}
void Icon(const Canvas &to, float x, float y, float size, const std::string &name, const Style &style, float alpha) {
    if (const Drawing *icon = IconOf(name)) {
        const float scale = size / kIconBox;
        const Map &map = MapOf(*icon, scale, kIconBox);
        Paint(to, {{&map, static_cast<int>(std::lround(x)) - map.margin, static_cast<int>(std::lround(y)) - map.margin}}, y, size, scale, style, alpha);
    }
}
void Box(const Canvas &to, float x, float y, float w, float h, float round, Rgb top, Rgb bottom, float alpha) {
    const float cx = x + w / 2, cy = y + h / 2;
    for (int py = std::max(0, static_cast<int>(y) - 1); py < std::min(to.height, static_cast<int>(y + h) + 2); py++) {
        const float fy = static_cast<float>(py) + 0.5f, dy = std::max(std::fabs(fy - cy) - h / 2 + round, 0.0f);
        const Rgb c = Between(top, bottom, std::clamp((fy - y) / h, 0.0f, 1.0f));
        const int from = std::clamp(static_cast<int>(std::ceil(x + round)) + 1, 0, to.width), upTo = std::clamp(static_cast<int>(x + w - round) - 1, 0, to.width);
        const bool whole = fy >= y + 0.5f && fy <= y + h - 0.5f && alpha >= 0.998f && upTo > from; // (le milieu de la ligne, d'un trait)
        if (whole) {
            uint32_t one = 0;
            Put(one, c, 1);
            std::fill_n(to.pixels + static_cast<size_t>(py) * to.width + from, upTo - from, one);
        }
        for (int px = std::max(0, static_cast<int>(x) - 1); px < std::min(to.width, static_cast<int>(x + w) + 2); px++) {
            if (whole && px == from) {
                px = upTo;
            }
            const float dx = std::max(std::fabs(static_cast<float>(px) + 0.5f - cx) - w / 2 + round, 0.0f);
            const float far = dx > 0 && dy > 0 ? std::sqrt(dx * dx + dy * dy) : std::max(dx, dy);
            Put(to.pixels[static_cast<size_t>(py) * to.width + px], c, std::clamp(round - far + 0.5f, 0.0f, 1.0f) * alpha);
        }
    }
}
void Dot(const Canvas &to, float x, float y, float radius, Rgb color, float alpha) {
    for (int py = std::max(0, static_cast<int>(y - radius) - 1); py < std::min(to.height, static_cast<int>(y + radius) + 2); py++) {
        for (int px = std::max(0, static_cast<int>(x - radius) - 1); px < std::min(to.width, static_cast<int>(x + radius) + 2); px++) {
            const float dx = static_cast<float>(px) + 0.5f - x, dy = static_cast<float>(py) + 0.5f - y;
            Put(to.pixels[static_cast<size_t>(py) * to.width + px], color, std::clamp(radius + 0.5f - std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f) * alpha);
        }
    }
}

} // namespace lettrage
