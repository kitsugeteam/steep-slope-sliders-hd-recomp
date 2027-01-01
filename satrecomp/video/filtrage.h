// Filtrage HD des textures de Burning Rangers : direction artistique, voir art/DIRECTION.md.
// C++17, sans dependance, un seul fichier. Reference : art/outils/filtrage.py (memes calculs, en entiers ; art/moteur/test_filtrage.cpp compare).
//
//   br::Famille f = br::classer(rgba, largeur, hauteur);          // tri automatique + table d'exceptions par empreinte
//   std::vector<uint8_t> hd = br::agrandir(rgba, largeur, hauteur, f);   // 4 x largeur, 4 x hauteur, RGBA premultiplie
//
// Entree : RGBA 8 bits, lignes de haut en bas, alpha 0 = transparent (la couleur d'un pixel transparent est ignoree).
// Sortie : couleurs premultipliees par l'alpha : melanger en (ONE, ONE_MINUS_SRC_ALPHA) et echantillonner en bilineaire,
// c'est ce qui evite le lisere autour des decoupes (meches, cils, cristaux).
//   Trait   -> « diagonales » : Scale2x deux fois (aucune couleur nouvelle), a filtrer ensuite en bilineaire par le GPU.
//   Bruit   -> « net »        : chaque pixel repete 4 x 4, a filtrer ensuite en bilineaire par le GPU.
//   Degrade -> « bilineaire » : agrandi ici en bilineaire (equivaut au bilineaire du GPU sur l'original).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace br {

enum class Famille : uint8_t { Trait = 0, Bruit = 1, Degrade = 2 };

namespace detail {

inline std::vector<uint32_t> normalise(const uint8_t* rgba, int l, int h) {   // un pixel = un mot ; transparent = 0
    std::vector<uint32_t> p(static_cast<size_t>(l) * h);
    for (size_t i = 0; i < p.size(); ++i) {
        const uint8_t* s = rgba + 4 * i;
        p[i] = s[3] == 0 ? 0u : (uint32_t(s[0]) | uint32_t(s[1]) << 8 | uint32_t(s[2]) << 16 | uint32_t(s[3]) << 24);
    }
    return p;
}

inline std::vector<uint32_t> scale2x(const std::vector<uint32_t>& a, int l, int h) {
    std::vector<uint32_t> s(static_cast<size_t>(l) * h * 4);
    auto at = [&](int x, int y) { x = x < 0 ? 0 : x >= l ? l - 1 : x; y = y < 0 ? 0 : y >= h ? h - 1 : y; return a[static_cast<size_t>(y) * l + x]; };
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < l; ++x) {
            const uint32_t e = at(x, y), b = at(x, y - 1), d = at(x - 1, y), f = at(x + 1, y), g = at(x, y + 1);   // haut, gauche, droite, bas
            uint32_t* o = &s[(static_cast<size_t>(y) * 2) * (l * 2) + x * 2];
            o[0] = (d == b && d != g && b != f) ? b : e;
            o[1] = (b == f && b != d && f != g) ? f : e;
            o[l * 2] = (g == d && g != f && d != b) ? d : e;
            o[l * 2 + 1] = (f == g && f != b && g != d) ? g : e;
        }
    }
    return s;
}

inline void premultiplie(const std::vector<uint32_t>& p, std::vector<uint8_t>& out) {
    out.resize(p.size() * 4);
    for (size_t i = 0; i < p.size(); ++i) {
        const uint32_t v = p[i], a = v >> 24;
        out[4 * i] = uint8_t(((v & 255) * a + 127) / 255);
        out[4 * i + 1] = uint8_t(((v >> 8 & 255) * a + 127) / 255);
        out[4 * i + 2] = uint8_t(((v >> 16 & 255) * a + 127) / 255);
        out[4 * i + 3] = uint8_t(a);
    }
}

struct Exception { uint64_t empreinte; Famille famille; };
// Table tenue par art/outils/classer.py (textures dont la famille voulue differe du tri automatique), triee par empreinte.
inline const Exception kExceptions[] = {
#include "filtrage_exceptions.inc"
    {0xFFFFFFFFFFFFFFFFull, Famille::Trait},   // (sentinelle)
};

}  // namespace detail

// Empreinte du contenu, insensible a la conversion 5 -> 8 bits du moteur : FNV-1a 64 bits sur largeur, hauteur
// (16 bits gros-boutistes) puis, par pixel, R, V, B ramenes a 5 bits et alpha 0 ou 1 (pixels transparents a zero).
inline uint64_t empreinte(const uint8_t* rgba, int l, int h) {
    uint64_t x = 0xcbf29ce484222325ull;
    auto o = [&](uint8_t v) { x = (x ^ v) * 0x100000001b3ull; };
    o(uint8_t(l >> 8)); o(uint8_t(l)); o(uint8_t(h >> 8)); o(uint8_t(h));
    for (size_t i = 0, n = static_cast<size_t>(l) * h; i < n; ++i) {
        const uint8_t* s = rgba + 4 * i;
        if (s[3] == 0) { o(0); o(0); o(0); o(0); } else { o(s[0] >> 3); o(s[1] >> 3); o(s[2] >> 3); o(1); }
    }
    return x;
}

// Le tri automatique seul (sans la table d'exceptions). Lui aussi travaille sur les couleurs ramenees a 5 bits.
inline Famille classer_auto(const uint8_t* rgba, int l, int h) {
    if (h < 2 || l < 2) return Famille::Degrade;
    std::vector<uint32_t> a(static_cast<size_t>(l) * h);
    for (size_t i = 0; i < a.size(); ++i) {
        const uint8_t* s = rgba + 4 * i;
        a[i] = s[3] == 0 ? 0u : (uint32_t(s[0] >> 3) | uint32_t(s[1] >> 3) << 8 | uint32_t(s[2] >> 3) << 16 | 1u << 24);
    }
    auto at = [&](int x, int y) { return a[static_cast<size_t>(y) * l + x]; };
    auto ecart = [](uint32_t p, uint32_t q) {
        return std::abs(int(p & 255) - int(q & 255)) + std::abs(int(p >> 8 & 255) - int(q >> 8 & 255)) + std::abs(int(p >> 16 & 255) - int(q >> 16 & 255));
    };
    long long D = 0, Dc = 0, E = 0, I = 0; bool horiz = false, vert = false;   // changements entre voisins, ecart cumule, pixels isoles
    const long long N = static_cast<long long>(h) * (l - 1) + static_cast<long long>(h - 1) * l, P = static_cast<long long>(h) * l;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < l; ++x) {
            const uint32_t e = at(x, y);
            for (int k = 0; k < 2; ++k) {   // voisin de droite, puis voisin du bas
                if (k == 0 ? x + 1 >= l : y + 1 >= h) continue;
                const uint32_t v = k == 0 ? at(x + 1, y) : at(x, y + 1);
                if (v == e) continue;
                ++D; (k == 0 ? horiz : vert) = true;
                if (e >> 24 && v >> 24) { ++Dc; E += ecart(e, v); }   // l'ecart de couleur ne compte qu'entre deux pixels opaques
            }
            if (x > 0 && y > 0 && x + 1 < l && y + 1 < h && at(x, y - 1) != e && at(x, y + 1) != e && at(x - 1, y) != e && at(x + 1, y) != e) ++I;
        }
    }
    if (D == 0) return Famille::Trait;
    const bool doux = Dc > 0 && E < 10 * Dc;                             // marches de couleur faibles en moyenne
    if (!horiz || !vert) {   // bandes : fondu si c'est un degrade (marches douces, ou au moins 4 teintes sans retour), nettes si ce sont des rayures
        std::vector<uint32_t> vues; int T = 0; const int n = horiz ? l : h;
        for (int i = 0; i < n; ++i) {
            const uint32_t v = horiz ? at(i, 0) : at(0, i);
            if (i > 0 && v != (horiz ? at(i - 1, 0) : at(0, i - 1))) ++T;
            bool connu = false; for (uint32_t u : vues) connu = connu || u == v;
            if (!connu) vues.push_back(v);
        }
        return doux || (vues.size() >= 4 && T == int(vues.size()) - 1) ? Famille::Degrade : Famille::Trait;
    }
    if (doux && 50 * I < P && 100 * D < 35 * N) return Famille::Degrade;
    if (10 * I > P || 100 * D > 55 * N) return Famille::Bruit;
    return Famille::Trait;
}

// La famille a appliquer : l'exception si l'empreinte du contenu est dans la table, sinon le tri automatique.
inline Famille classer(const uint8_t* rgba, int l, int h) {
    const uint64_t e = empreinte(rgba, l, h);
    size_t bas = 0, haut = sizeof(detail::kExceptions) / sizeof(detail::kExceptions[0]) - 1;   // (sans la sentinelle)
    while (bas < haut) {
        const size_t m = (bas + haut) / 2;
        if (detail::kExceptions[m].empreinte < e) bas = m + 1; else haut = m;
    }
    if (detail::kExceptions[bas].empreinte == e && e != 0xFFFFFFFFFFFFFFFFull) return detail::kExceptions[bas].famille;
    return classer_auto(rgba, l, h);
}

// La texture 4 fois plus grande (4*l par 4*h), RGBA premultiplie.
inline std::vector<uint8_t> agrandir(const uint8_t* rgba, int l, int h, Famille famille) {
    std::vector<uint8_t> out;
    const std::vector<uint32_t> a = detail::normalise(rgba, l, h);
    if (famille == Famille::Trait) {
        detail::premultiplie(detail::scale2x(detail::scale2x(a, l, h), l * 2, h * 2), out);
    } else if (famille == Famille::Bruit) {
        std::vector<uint32_t> s(a.size() * 16);
        for (int y = 0; y < h * 4; ++y)
            for (int x = 0; x < l * 4; ++x) s[static_cast<size_t>(y) * (l * 4) + x] = a[static_cast<size_t>(y / 4) * l + x / 4];
        detail::premultiplie(s, out);
    } else {
        std::vector<uint8_t> p; detail::premultiplie(a, p);
        out.resize(a.size() * 64);
        auto axe = [](int X, int n, int& i0, int& i1, int& f) {   // centres alignes : position source en huitiemes
            const int t = 2 * X - 3; int q = t >= 0 ? t / 8 : -((-t + 7) / 8);
            f = t - 8 * q; i0 = q < 0 ? 0 : q >= n ? n - 1 : q; i1 = q + 1 < 0 ? 0 : q + 1 >= n ? n - 1 : q + 1;
        };
        for (int Y = 0; Y < h * 4; ++Y) {
            int y0, y1, fy; axe(Y, h, y0, y1, fy);
            for (int X = 0; X < l * 4; ++X) {
                int x0, x1, fx; axe(X, l, x0, x1, fx);
                for (int k = 0; k < 4; ++k) {
                    const int v = (p[4 * (static_cast<size_t>(y0) * l + x0) + k] * (8 - fx) + p[4 * (static_cast<size_t>(y0) * l + x1) + k] * fx) * (8 - fy) +
                                  (p[4 * (static_cast<size_t>(y1) * l + x0) + k] * (8 - fx) + p[4 * (static_cast<size_t>(y1) * l + x1) + k] * fx) * fy;
                    out[4 * (static_cast<size_t>(Y) * (l * 4) + X) + k] = uint8_t((v + 32) >> 6);
                }
            }
        }
    }
    return out;
}

}  // namespace br
