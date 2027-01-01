// Le lettrage du portage, dans l'esprit de celui du jeu : des tracés (dessins.inc), nets à toute taille. Aucune donnée du disque
#pragma once

#include <cstdint>
#include <string>

namespace lettrage {

struct Rgb {
    float r, g, b;
};
struct Style {
    Rgb top, bottom;          // le cœur, du haut au bas
    bool split = false;       // coupé net en deux tons au milieu, comme LOCATION
    Rgb edge{0, 0, 0};        // premier contour, en unités (140 : la hauteur d'une capitale)
    float edgeWidth = 0;
    Rgb halo{0, 0, 0};        // second contour
    float haloWidth = 0;
};
// Une image où dessiner (rouge dans l'octet bas, alpha dans le haut)
struct Canvas {
    uint32_t *pixels;
    int width, height;
};

float TextWidth(const std::string &text, float height);
// `x` : le bord gauche (align -1), le milieu (0) ou le bord droit (1) ; `y` : le haut des capitales
void Text(const Canvas &to, float x, float y, float height, int align, const std::string &text, const Style &style, float alpha = 1);
bool HasIcon(const std::string &name);
void Icon(const Canvas &to, float x, float y, float size, const std::string &name, const Style &style, float alpha = 1);
void Box(const Canvas &to, float x, float y, float w, float h, float round, Rgb top, Rgb bottom, float alpha);
void Dot(const Canvas &to, float x, float y, float radius, Rgb color, float alpha);

} // namespace lettrage
