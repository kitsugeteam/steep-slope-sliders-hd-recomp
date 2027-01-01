// SPDX-License-Identifier: GPL-3.0-only
// Steep Slope Sliders : ce que le jeu ajoute au portage.
//  - Fluide : le jeu calcule 30 images par seconde ; l'écran en montre 60. Chaque face que le jeu envoie au VDP1
//    est retrouvée d'une image à la suivante par sa place dans le modèle (video/motion.h), avec ses sommets tels
//    que la caméra les voit, recalculés sans arrondi.
//  - Écran large : le jeu écarte lui-même les faces hors de ses 352x224 points ; sa marge est agrandie.
//
// Le jeu dessine avec la SGL de Sega. Les deux processeurs font le même travail, chacun avec sa copie du programme :
// transformer les sommets d'un modèle dans un tableau (16 octets par sommet), puis ranger ses faces, une commande de
// 36 octets chacune, dans une des deux listes. Le relief est transformé par le maître, le reste surtout par l'esclave.
#include "../../../satrecomp/video/filter.h"
#include "../../../satrecomp/video/frame.h"
#include "../../../satrecomp/video/motion.h"
#include "command_keys.h"
#include "game.h"
#include "lift.h"

#include "lettrage.h"

#include <array>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <random>
#include <set>
#include <type_traits>
#include <vector>

namespace {

using satrecomp::Guest;
using satrecomp::Ram;
using satrecomp::Ram32;
using satrecomp::SetRam32;

constexpr uint32_t kList = 0x060C57F8, kSecond = 0x060D4804, kListEnd = 0x060E37D8; // les deux listes de commandes
constexpr uint32_t kMargins[] = {0x060FFF88, 0x060FFF8C}; // marge autour de l'écran (maître, esclave)

constexpr uint32_t kPieceTable = 0x060794A0, kPieceCount = 0x060796A4;
uint32_t g_sinceTime = 1000;   // images d'écran depuis le dernier « TOTAL TIME » du jeu à l'écran
// Les deux écrans des surfeurs : quand ils ont été vus, et s'il y a quelqu'un sur le second
struct {
    uint32_t since = 1000;
    bool more = false;
    uint32_t page = 1;
} g_riders;
// Le tableau de progression, à gauche du premier écran (progres.inc)
struct {
    bool open = false;
    int shown = 0; // 0 à kBoardTime : son entrée
} g_board;
uint32_t g_sinceGround = 1000; // images d'écran depuis le dernier morceau de relief

double Fixed(uint32_t value) {
    return static_cast<double>(static_cast<int32_t>(value)) / 65536.0;
}
uint64_t Mix(uint64_t a, uint64_t b) {
    a = (a ^ b) * 0x9E3779B97F4A7C15ull;
    return a ^ (a >> 29);
}

float g_view[0x10000][3]; // les sommets vus par la caméra, par adresse dans le tableau du jeu
uint32_t g_from[0x10000]; // et d'où chacun vient
uint8_t g_body[0x10000];  // et s'il est d'un personnage (son morceau, à partir de 1) ou de son ombre (kShadowPart)
constexpr uint32_t kPartCount = 36, kShadowPart = kPartCount + 1;
struct {
    uint32_t points = 0;
    float pose[12] = {}; // devant la caméra
} g_parts[kShadowPart + 1];

// La Saturn empile les faces d'après leur distance moyenne : celles d'un surfeur, qui se touchent, passent alors les unes
// devant les autres. Ses morceaux (tête, bras, planche... : une table du jeu, 18 par personnage) sont reconnus ici, pour
// que l'image les départage point par point.
uint8_t Body(Guest &guest, uint32_t points) {
    constexpr uint32_t kParts = 0x06079F00, kShadow = 0x060520F4;
    static const bool off = getenv("SSS_SANS_Z") != nullptr; // (essai : comme avant)
    const auto memory = [](uint32_t at) { // (la mémoire de travail : une table pas encore remplie ne mène nulle part)
        at &= 0x07FFFFFF;
        return (at & 3) == 0 && ((at >= 0x00200000 && at < 0x002FFFF0) || (at >= 0x06004000 && at < 0x060FFFF0));
    };
    points &= 0x07FFFFFF;
    if (off || points == kShadow) {
        return off ? 0 : kShadowPart;
    }
    for (uint32_t i = 0; i < kPartCount; i++) {
        const uint32_t part = guest.Read32(kParts + i * 4), model = memory(part) ? guest.Read32(part) : 0;
        if (memory(model) && (guest.Read32(model) & 0x07FFFFFF) == points) {
            return static_cast<uint8_t>(i + 1);
        }
    }
    return 0;
}

// Transforme les sommets d'un modèle : `points` (12 octets chacun) par la matrice, vers le tableau du jeu
void Transform(Guest &guest, uint32_t count, uint32_t points, uint32_t matrix, uint32_t slots) {
    double m[12];
    for (uint32_t i = 0; i < 12; i++) {
        m[i] = Fixed(guest.Read32(matrix + i * 4));
    }
    const uint8_t body = count < 60 ? Body(guest, points) : 0;
    if (body) {
        g_parts[body].points = points & 0x07FFFFFF;
        std::copy(m, m + 12, g_parts[body].pose);
    }
    for (uint32_t n = 0; n < count && n < 4096; n++) {
        double v[3];
        for (uint32_t i = 0; i < 3; i++) {
            v[i] = Fixed(guest.Read32(points + n * 12 + i * 4));
        }
        float (&out)[3] = g_view[((slots + n * 16) & 0xFFFFF) >> 4];
        g_from[((slots + n * 16) & 0xFFFFF) >> 4] = (points + n * 12) & 0x07FFFFFF;
        g_body[((slots + n * 16) & 0xFFFFF) >> 4] = body;
        for (int row = 0; row < 3; row++) {
            out[row] = static_cast<float>(m[row * 4] * v[0] + m[row * 4 + 1] * v[1] + m[row * 4 + 2] * v[2] + m[row * 4 + 3]);
        }
    }
}

// La caméra. Le relief est fait de morceaux qui ont chacun leur origine, et le jeu ne garde que leur place par rapport
// à la caméra : celle-ci est suivie d'une image à l'autre, d'après les morceaux déjà vus.
struct {
    std::map<uint32_t, std::array<double, 3>> pieces; // où est chaque morceau (par l'adresse de ses sommets)
    double eye[3] = {};
    bool known = false;
    uint32_t list = 0; // pour quelle liste elle a été trouvée
} g_camera;

void Piece(Guest &guest, uint32_t points, uint32_t matrix, uint32_t list) {
    double m[12], from[3] = {}; // from : le morceau, vu depuis la caméra, dans les directions du monde
    for (uint32_t i = 0; i < 12; i++) {
        m[i] = Fixed(guest.Read32(matrix + i * 4));
    }
    for (int axis = 0; axis < 3; axis++) {
        for (int row = 0; row < 3; row++) {
            from[axis] += m[row * 4 + axis] * m[row * 4 + 3];
        }
    }
    auto &camera = g_camera;
    // (la liste avance pendant l'image, vers le bas ; la suivante est dans l'autre moitié. Une seule caméra par image : les
    // morceaux ajoutés au loin la reconnaissent à l'identique)
    const bool fresh = !camera.known || (camera.list >= kSecond) != (list >= kSecond) || list > camera.list;
    camera.list = fresh ? camera.list : list;
    // Chaque morceau a sa place dans le tableau de la piste : la caméra se place d'après elle, même après un saut
    // (l'arrivée, une piste recommencée)
    if (fresh) {
        const uint32_t count = guest.Read32(kPieceCount);
        for (uint32_t i = 0; i < count && count <= 128; i++) {
            const uint32_t piece = guest.Read32(kPieceTable + i * 4);
            if (((guest.Read32(guest.Read32(piece)) ^ points) & 0x07FFFFFF) == 0) {
                for (int axis = 0; axis < 3; axis++) {
                    camera.pieces[points][axis] = Fixed(guest.Read32(piece + 4 + axis * 4));
                }
                break;
            }
        }
    }
    if (fresh) { // (le premier morceau d'une image)
        const auto seen = camera.pieces.find(points);
        if (seen == camera.pieces.end()) {
            // Un morceau nouveau : un autre viendra peut-être, connu ; sinon la caméra repart de là
            if (camera.known && camera.pieces.size() < 200) {
                return;
            }
            camera.pieces.clear();
        } else {
            double went = 0;
            for (int axis = 0; axis < 3; axis++) {
                const double eye = seen->second[axis] - from[axis];
                went += (eye - camera.eye[axis]) * (eye - camera.eye[axis]);
                camera.eye[axis] = eye;
            }
        }
        camera.known = true;
        camera.list = list;
        float (&out)[12] = satrecomp::keys::g_listCamera[list >= kSecond];
        for (int row = 0; row < 3; row++) {
            out[row * 4 + 3] = 0;
            for (int axis = 0; axis < 3; axis++) {
                out[row * 4 + axis] = static_cast<float>(m[row * 4 + axis]);
                out[row * 4 + 3] -= static_cast<float>(m[row * 4 + axis] * camera.eye[axis]);
            }
        }
    }
    for (int axis = 0; axis < 3; axis++) {
        camera.pieces[points][axis] = camera.eye[axis] + from[axis];
    }
}

void FarPieces(Guest &guest, uint32_t points, uint32_t matrix, uint32_t list);
void FarModel(Guest &guest, uint32_t at, uint32_t count);

// L'esclave : r0 sommets, r4 la demande (sommets, nombre de faces, faces, attributs, matrice)
bool SlaveModel(Guest &guest) {
    const uint32_t at = guest.R(4), count = guest.R(0);
    Transform(guest, count, guest.Read32(at), at + 16, guest.Read32(guest.GBR() + 40));
    FarModel(guest, at, count);
    return false;
}
// Le maître : r9 sommets, r10 leur adresse, r6 la matrice, r11 le tableau
bool MasterModel(Guest &guest) {
    Transform(guest, guest.R(9), guest.R(10), guest.R(6), guest.R(11));
    if (guest.R(9) >= 40) { // (un morceau du relief)
        const uint32_t list = guest.Read32(0x060FFC30) & 0x07FFFFFF;
        Piece(guest, guest.R(10), guest.R(6), list);
        FarPieces(guest, guest.R(10), guest.R(6), list);
    }
    return false;
}

// Une face retenue. r11 : sa commande, r10 : le tableau des sommets, r7 : la face suivante du modèle
bool Face(Guest &guest) {
    satrecomp::keys::Command command;
    // (reconnue à ses quatre sommets : le jeu refait à chaque image la liste des faces du morceau le plus proche)
    const uint32_t face = guest.R(7) - 20, at = guest.R(11);
    uint32_t slot[4]; // les sommets dans le tableau
    command.key = 0x5353;
    for (uint32_t i = 0; i < 4; i++) {
        slot[i] = guest.R(10) + guest.Read16(face + 12 + i * 2) * 16;
        command.key = Mix(command.key, g_from[(slot[i] & 0xFFFFF) >> 4]);
    }
    // Pour une face qui déborde beaucoup, le jeu commence par un autre coin, et retourne l'image en conséquence : l'ordre
    // se lit dans les retournements (bits 4 et 5) que la commande a de plus que les attributs de la face
    static constexpr uint8_t kOrders[4][4] = {{0, 1, 2, 3}, {1, 0, 3, 2}, {3, 2, 1, 0}, {2, 3, 0, 1}};
    const uint8_t *order = kOrders[((guest.Read16(at) ^ guest.Read16(guest.R(8) + 10)) >> 4) & 3];
    for (uint32_t i = 0; i < 4; i++) {
        const float (&v)[3] = g_view[(slot[order[i]] & 0xFFFFF) >> 4];
        std::copy(v, v + 3, command.view[i]);
        command.depth += v[2] * 0.25f;
    }
    command.focal[0] = command.focal[1] = static_cast<int16_t>(guest.Read16(0x060FFC6C));
    command.solid = true;
    command.look = guest.Read32(at + 8);
    if (const uint8_t body = g_body[(slot[0] & 0xFFFFF) >> 4]) {
        command.body = body == kShadowPart ? 2 : 1;
        command.part = g_parts[body].points;
        std::copy(g_parts[body].pose, g_parts[body].pose + 12, command.pose);
    }
    satrecomp::keys::Note(guest.R(11), command);
    return false;
}

// Le morceau du relief sous la caméra : le jeu n'en garde que les faces à moins de 40 degrés du regard, ce qui laisse un
// trou au premier plan, surtout en 16/9. Ici tous ses sommets comptent comme vus (r14 + 0 : le modèle).
bool WholePiece(Guest &guest) {
    constexpr uint32_t kSeen = 0x0606AC08, kRoom = 300, kFaces = 200; // (la place prévue par le jeu)
    g_sinceGround = 0;
    const uint32_t model = guest.Read32(guest.R(14)), count = guest.Read32(model + 4);
    if ((satrecomp::FeatureOn("widescreen") || satrecomp::FeatureOn("fluid")) && !getenv("SSS_TROU") && count <= kRoom &&
        guest.Read32(model + 12) <= kFaces) {
        for (uint32_t i = 0; i < count; i++) {
            guest.Write32(kSeen + i * 4, 1);
        }
    }
    return false;
}

// La distance d'affichage : le jeu dessine 8 morceaux de relief à partir de celui du surfeur, et les objets à moins de
// 1800 unités le long de la piste. Il ne peut pas en dessiner plus (1700 faces et 2500 sommets par image) : les morceaux
// suivants sont ajoutés ici à l'image, à partir des mêmes données ; le jeu n'en sait rien. Un brouillard cache la limite.
// Deux effets se suivent : les couleurs pâlissent avec la distance (jusqu'aux trois quarts, à kFogEnd), et des nappes de
// brume, un vrai volume que le regard traverse, reposent au loin sur le relief. Celui-ci est dessiné jusqu'à kSeen (toute
// la piste ou presque), les objets jusqu'à kObjectsSeen.
constexpr float kSeen = 12000, kObjectsSeen = 7600, kFogMost = 0.75f, kMistStart = 450, kMistDensity = 0.0035f, kMistHeight = 360;
constexpr float kThinDensity = 0.0018f, kThinHeight = 90;
constexpr float kFogEnd = 3800, kFogStart = kFogEnd * 0.05f, kFogDensity = 9;
float FarEnd() { // (essai, SSS_LOIN : jusqu'où le relief est dessiné)
    static const float end = getenv("SSS_LOIN") ? static_cast<float>(atof(getenv("SSS_LOIN"))) : kSeen;
    return end;
}
float ObjectEnd() { // (essai, SSS_OBJETS : et les objets)
    static const float end = getenv("SSS_OBJETS") ? static_cast<float>(atof(getenv("SSS_OBJETS"))) : kObjectsSeen;
    return end;
}
constexpr uint32_t kFarPieces = 128; // (une piste entière)
bool Far() {
    return satrecomp::FeatureOn("distance") && satrecomp::FeatureOn("fluid");
}
struct FarFace {
    satrecomp::keys::Command command;
    uint32_t texture = 0; // CMDSRCA et CMDSIZE
    uint16_t control = 0, mode = 0, color = 0;
    bool late = false; // (d'un modèle que le jeu dessine aussi : à ajouter seulement s'il a laissé cette face)
};
struct {
    std::vector<FarFace> faces;
    std::vector<std::array<float, 3>> ground; // le sol de chaque morceau de la piste, dans le monde
    std::vector<std::array<float, 7>> clouds; // les nuages (frame.h)
    float camera[12] = {}; // celle de l'image à laquelle elles vont
} g_far[2];
uint32_t g_farFrom = 0; // le premier morceau que le jeu ne dessine pas (0 : aucun relief demandé depuis)

// Les nuages de la piste des aiguilles : deux textures de 32 points étirées sur des plaques planes, opaques ou tramées, qui
// font partie du relief. Ils sont remplacés par de vrais volumes (compose.frag), et leurs plaques ne sont plus dessinées.
constexpr uint32_t kCloudPieces = 101, kCloudImages[2] = {339, 340}; // (la seule piste de 101 morceaux ; droite, gauche)
uint32_t g_cloudTextures[2] = {}; // où elles sont, si c'est cette piste (0 : non)
bool Clouds() {
    return Far() && satrecomp::FeatureOn("clouds");
}

bool LastPiece(Guest &guest) {
    static const bool check = getenv("SSS_LOIN_ESSAI") != nullptr; // (essai : refaire aussi ceux du jeu)
    g_farFrom = Far() ? guest.R(check ? 8 : 10) & 0xFFFF : 0;
    return false;
}

// Au-delà de 1800 unités de la caméra, le jeu laisse aussi des faces des modèles qu'il dessine : un ballon, au loin, passait
// d'un morceau ajouté ici à un morceau du jeu, et s'effaçait jusqu'à être assez près. Elles sont proposées à partir de
// kGameEnd, et Scene() ne garde que celles que le jeu n'a pas mises dans son image.
constexpr float kGameEnd = 1600;
// Près de la caméra aussi, le jeu laisse des faces : celles dont un coin est trop proche, ou qui débordent trop de l'écran. Dans
// le tunnel d'Italie, cela fait des trous par où l'on voit le ciel. Elles sont proposées de la même façon ; les profondeurs
// se comparent alors point par point (frame.levelDepth), car l'ordre du jeu ne suffit plus à les départager.
bool Whole() {
    static const bool off = getenv("SSS_TROUS") != nullptr; // (essai : comme avant)
    return !off;
}
// Une face toute proche, et devant le surfeur : la caméra la traverse, elle le cacherait (ses morceaux, d'après la dernière image)
bool Covers(const float (&v)[4][3]) {
    const float a[3] = {v[2][0] - v[0][0], v[2][1] - v[0][1], v[2][2] - v[0][2]}, b[3] = {v[3][0] - v[1][0], v[3][1] - v[1][1], v[3][2] - v[1][2]};
    const float n[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    const float reach = n[0] * v[0][0] + n[1] * v[0][1] + n[2] * v[0][2];
    for (uint32_t i = 1; i <= kPartCount / 2; i++) { // (le premier surfeur : celui que la caméra suit)
        const float p[3] = {g_parts[i].pose[3], g_parts[i].pose[7], g_parts[i].pose[11]};
        const float along = n[0] * p[0] + n[1] * p[1] + n[2] * p[2], t = along != 0 ? reach / along : -1;
        if (!g_parts[i].points || p[2] < 10 || p[2] > 400 || t <= 0 || p[2] * (1 - t) < 20) { // (le sol où il s'enfonce un peu ne le cache pas)
            continue;
        }
        int left = 0, right = 0;
        for (int c = 0; c < 4; c++) {
            const float (&q)[3] = v[c], (&r)[3] = v[(c + 1) & 3];
            const float side = (q[1] * r[2] - q[2] * r[1]) * p[0] + (q[2] * r[0] - q[0] * r[2]) * p[1] + (q[0] * r[1] - q[1] * r[0]) * p[2];
            left += side >= 0;
            right += side <= 0;
        }
        if (left == 4 || right == 4) {
            return true;
        }
    }
    return false;
}
void AddFaces(Guest &guest, uint32_t list, const double (&m)[12], const std::vector<std::array<float, 3>> &seen, uint32_t vertices, uint32_t faces,
              uint32_t faceCount, uint32_t looks, float focal, bool late) {
    auto &far = g_far[list >= kSecond];
    const uint32_t textures = guest.Read32(guest.GBR() + 60) + 4;
    for (uint32_t i = 0; i < faceCount; i++) {
        const uint32_t face = faces + i * 20, look = looks + i * 12;
        if (g_cloudTextures[0] && (guest.Read16(look + 2) == kCloudImages[0] || guest.Read16(look + 2) == kCloudImages[1])) {
            continue;
        }
        FarFace one;
        satrecomp::keys::Command &command = one.command;
        command.key = 0x5353;
        float low = 1e9f, high = -1e9f;
        int left = 0, right = 0;
        for (uint32_t c = 0; c < 4; c++) {
            const uint32_t v = guest.Read16(face + 12 + c * 2);
            if (v >= seen.size()) {
                break;
            }
            command.key = Mix(command.key, (vertices + v * 12) & 0x07FFFFFF);
            std::copy(seen[v].begin(), seen[v].end(), command.view[c]);
            command.depth += seen[v][2] * 0.25f;
            low = std::min(low, seen[v][2]);
            high = std::max(high, seen[v][2]);
            left += seen[v][0] * focal < -420 * seen[v][2];
            right += seen[v][0] * focal > 420 * seen[v][2];
        }
        if ((late ? high < 4 : low < 34) || low > FarEnd() || left == 4 || right == 4 || (late && high < kGameEnd && (!Whole() || (low < 34 && Covers(command.view))))) {
            continue;
        }
        if (!(guest.Read16(look) & 0x100)) { // (une seule face visible)
            float side = 0;
            for (int row = 0; row < 3; row++) {
                double normal = 0;
                for (int axis = 0; axis < 3; axis++) {
                    normal += m[row * 4 + axis] * Fixed(guest.Read32(face + axis * 4));
                }
                side += static_cast<float>(normal) * command.view[0][row];
            }
            if (side >= 0) {
                continue;
            }
        }
        command.focal[0] = command.focal[1] = focal;
        command.solid = true;
        satrecomp::keys::PlaceIn(command, far.camera);
        one.mode = guest.Read16(look + 4);
        one.color = guest.Read16(look + 6);
        one.control = guest.Read16(look + 10);
        one.texture = guest.Read32(textures + guest.Read16(look + 2) * 8);
        one.late = late;
        far.faces.push_back(one);
    }
}

// Les morceaux que le jeu laisse. `points`, `matrix` : le premier morceau que le jeu dessine dans cette image
void FarPieces(Guest &guest, uint32_t points, uint32_t matrix, uint32_t list) {
    const uint32_t count = guest.Read32(kPieceCount);
    if (!g_farFrom || count > 128) {
        return;
    }
    uint32_t first = 0, piece = 0;
    for (; first < count; first++) {
        piece = guest.Read32(kPieceTable + first * 4);
        if (((guest.Read32(guest.Read32(piece)) ^ points) & 0x07FFFFFF) == 0) {
            break;
        }
    }
    if (first == count) {
        return;
    }
    auto &far = g_far[list >= kSecond];
    far.faces.clear();
    std::copy(satrecomp::keys::g_listCamera[list >= kSecond], satrecomp::keys::g_listCamera[list >= kSecond] + 12, far.camera);
    double m[12], origin[3];
    for (uint32_t i = 0; i < 12; i++) {
        m[i] = Fixed(guest.Read32(matrix + i * 4));
    }
    for (uint32_t i = 0; i < 3; i++) {
        origin[i] = Fixed(guest.Read32(piece + 4 + i * 4));
    }
    const float focal = static_cast<int16_t>(guest.Read16(0x060FFC6C));
    std::vector<std::array<float, 3>> seen;
    // Le sol : pour chaque morceau, son milieu, et la hauteur sous laquelle est le quart de ses sommets (la piste, pas
    // les parois qui la bordent). Les données d'une piste ne changent pas : retenu par morceau
    far.ground.clear();
    far.clouds.clear();
    const uint32_t textures = guest.Read32(guest.GBR() + 60) + 4;
    for (int i = 0; i < 2; i++) {
        g_cloudTextures[i] = count == kCloudPieces && Clouds() ? (guest.Read32(textures + kCloudImages[i] * 8) >> 16) * 8 : 0;
    }
    static std::map<std::pair<uint32_t, uint32_t>, std::array<float, 3>> middles;
    const auto &here = g_camera.pieces.find(points);
    for (uint32_t n = 0; n < count && here != g_camera.pieces.end(); n++) {
        const uint32_t other = guest.Read32(kPieceTable + n * 4), model = guest.Read32(other);
        const uint32_t vertices = guest.Read32(model), number = guest.Read32(model + 4);
        if (number == 0 || number > 1000) {
            continue;
        }
        const auto [entry, fresh] = middles.try_emplace({vertices, guest.Read32(vertices + 4) ^ guest.Read32(vertices + (number - 1) * 12)});
        std::array<float, 3> &middle = entry->second;
        if (fresh) {
            std::vector<float> heights;
            middle = {};
            for (uint32_t v = 0; v < number; v++) {
                middle[0] += static_cast<float>(Fixed(guest.Read32(vertices + v * 12)) / number);
                heights.push_back(static_cast<float>(Fixed(guest.Read32(vertices + v * 12 + 4))));
                middle[2] += static_cast<float>(Fixed(guest.Read32(vertices + v * 12 + 8)) / number);
            }
            std::nth_element(heights.begin(), heights.begin() + number * 3 / 4, heights.end());
            middle[1] = heights[number * 3 / 4];
        }
        std::array<float, 3> place;
        for (uint32_t axis = 0; axis < 3; axis++) {
            place[axis] = middle[axis] + static_cast<float>(here->second[axis] + Fixed(guest.Read32(other + 4 + axis * 4)) - origin[axis]);
        }
        far.ground.push_back(place);
        if (count == kCloudPieces && Clouds()) {
            // (les nuages de ce morceau, retenus comme le sol : deux faces de suite, la gauche et la droite)
            static std::map<uint32_t, std::vector<std::array<float, 7>>> known;
            const auto [found, first] = known.try_emplace(model);
            if (first) {
                const uint32_t faces = guest.Read32(model + 8), faceCount = guest.Read32(model + 12), looks = guest.Read32(model + 16);
                std::vector<std::array<float, 3>> corners;
                for (uint32_t f = 0; f < std::min(faceCount, 1000u); f++) {
                    const uint32_t image = guest.Read16(looks + f * 12 + 2);
                    if (image != kCloudImages[0] && image != kCloudImages[1]) {
                        continue;
                    }
                    for (uint32_t c = 0; c < 4; c++) {
                        const uint32_t at = vertices + guest.Read16(faces + f * 20 + 12 + c * 2) * 12;
                        corners.push_back({static_cast<float>(Fixed(guest.Read32(at))), static_cast<float>(Fixed(guest.Read32(at + 4))), static_cast<float>(Fixed(guest.Read32(at + 8)))});
                    }
                    if (corners.size() < 8) {
                        continue;
                    }
                    std::array<float, 7> cloud{};
                    float high = -1e9f, low = 1e9f, most = 0;
                    for (const auto &a : corners) {
                        for (int axis = 0; axis < 3; axis++) {
                            cloud[axis] += a[axis] / 8;
                        }
                        low = std::min(low, a[1]);
                        high = std::max(high, a[1]);
                    }
                    for (int side = 0; side < 4; side += 2) { // (le bord du haut de chaque face va d'un bout à l'autre du nuage)
                        for (int b = 4; b < 8; b++) {
                            const float x = (corners[b][0] - corners[side][0]) * 0.5f, z = (corners[b][2] - corners[side][2]) * 0.5f;
                            if (std::hypot(x, z) > most) {
                                most = std::hypot(x, z);
                                cloud[3] = x;
                                cloud[4] = z;
                            }
                        }
                    }
                    cloud[3] *= 1.15f;
                    cloud[4] *= 1.15f;
                    cloud[5] = std::max((high - low) * 0.5f, 42.0f);
                    cloud[6] = std::max(most * 0.75f, 60.0f);
                    found->second.push_back(cloud);
                    corners.clear();
                }
            }
            for (std::array<float, 7> cloud : found->second) {
                for (uint32_t axis = 0; axis < 3; axis++) {
                    cloud[axis] += static_cast<float>(here->second[axis] + Fixed(guest.Read32(other + 4 + axis * 4)) - origin[axis]);
                }
                far.clouds.push_back(cloud);
            }
        }
    }
    for (uint32_t n = Whole() ? first - std::min(first, 2u) : first; n < std::min(first + kFarPieces, count); n++) {
        const uint32_t other = guest.Read32(kPieceTable + n * 4), model = guest.Read32(other);
        const uint32_t vertices = guest.Read32(model), number = guest.Read32(model + 4), faces = guest.Read32(model + 8);
        const uint32_t faceCount = guest.Read32(model + 12), looks = guest.Read32(model + 16);
        if (number > 1000 || faceCount > 1000) {
            continue;
        }
        double at[3];
        for (int row = 0; row < 3; row++) {
            at[row] = m[row * 4 + 3];
            for (int axis = 0; axis < 3; axis++) {
                at[row] += m[row * 4 + axis] * (Fixed(guest.Read32(other + 4 + axis * 4)) - origin[axis]);
            }
        }
        seen.resize(number);
        float nearest = 1e9f, farthest = -1e9f;
        for (uint32_t v = 0; v < number; v++) {
            const double p[3] = {Fixed(guest.Read32(vertices + v * 12)), Fixed(guest.Read32(vertices + v * 12 + 4)), Fixed(guest.Read32(vertices + v * 12 + 8))};
            for (int row = 0; row < 3; row++) {
                seen[v][row] = static_cast<float>(m[row * 4] * p[0] + m[row * 4 + 1] * p[1] + m[row * 4 + 2] * p[2] + at[row]);
            }
            nearest = std::min(nearest, seen[v][2]);
            farthest = std::max(farthest, seen[v][2]);
        }
        if (nearest > FarEnd() || farthest < (n < g_farFrom ? (Whole() ? 4 : kGameEnd) : 34)) {
            continue;
        }
        AddFaces(guest, list, m, seen, vertices, faces, faceCount, looks, focal, n < g_farFrom);
    }
    std::stable_sort(far.faces.begin(), far.faces.end(), [](const FarFace &a, const FarFace &b) { return a.command.depth > b.command.depth; });
    if (getenv("SSS_COMPTE")) {
        static size_t most = 0;
        static uint32_t n = 0;
        most = std::max(most, far.faces.size());
        if (++n % 50 == 0) {
            fprintf(stderr, "relief ajoute %zu, morceaux %u, premier %u\n", most, count, first);
        }
    }
    g_farFrom = 0;
}

// Un objet que le jeu dessine (un avion, un surfeur...), quand il est plus loin que les faces que le jeu garde
void FarModel(Guest &guest, uint32_t at, uint32_t count) {
    const float depth = static_cast<float>(Fixed(guest.Read32(at + 16 + 44)));
    const uint32_t vertices = guest.Read32(at), pieces = guest.Read32(kPieceCount), faceCount = guest.Read32(at + 4);
    if (!Far() || g_sinceGround > 2 || (depth < kGameEnd - 200 && (!Whole() || Body(guest, guest.Read32(at)))) || depth > FarEnd() || count > 1000 || faceCount > 1000 || pieces > 128) {
        return;
    }
    for (uint32_t n = 0; n < pieces; n++) { // (le relief, lui, est déjà proposé)
        if (((guest.Read32(guest.Read32(guest.Read32(kPieceTable + n * 4))) ^ vertices) & 0x07FFFFFF) == 0) {
            return;
        }
    }
    double m[12];
    for (uint32_t i = 0; i < 12; i++) {
        m[i] = Fixed(guest.Read32(at + 16 + i * 4));
    }
    std::vector<std::array<float, 3>> seen(count);
    for (uint32_t v = 0; v < count; v++) {
        for (int row = 0; row < 3; row++) {
            double value = m[row * 4 + 3];
            for (int axis = 0; axis < 3; axis++) {
                value += m[row * 4 + axis] * Fixed(guest.Read32(vertices + v * 12 + axis * 4));
            }
            seen[v][row] = static_cast<float>(value);
        }
    }
    const uint32_t list = guest.Read32(guest.GBR() + 52) & 0x07FFFFFF;
    auto &faces = g_far[list >= kSecond].faces;
    const size_t before = faces.size();
    AddFaces(guest, list, m, seen, vertices, guest.Read32(at + 8), faceCount, guest.Read32(at + 12), static_cast<int16_t>(guest.Read16(0x060FFC6C)), true);
    if (faces.size() > before) {
        std::stable_sort(faces.begin(), faces.end(), [](const FarFace &a, const FarFace &b) { return a.command.depth > b.command.depth; });
    }
}

bool FarObject(Guest &guest) {
    if (Far()) {
        guest.R(1) = static_cast<uint32_t>(ObjectEnd()) << 16;
    }
    return false;
}

// Le télésiège du choix du surfeur : les sièges naissent et s'effacent juste après le bord d'un écran 4:3. La ligne va ici
// un intervalle (96 unités) plus loin, et elle est déjà garnie quand on arrive. Ceux qui montent pendaient sous leur
// câble : ils y sont remontés.
constexpr int32_t kLiftEnd = -256 * 65536, kLiftMore = 96 * 65536, kLiftRaise = 0x48000;
bool ChairLeft(Guest &guest) { // r8 : la place d'un siège, r9 : s'il existe (le jeu vient de l'effacer, ou non)
    const int32_t x = static_cast<int32_t>(guest.Read32(guest.R(8)));
    if (x < kLiftEnd && x >= kLiftEnd - kLiftMore) {
        guest.Write16(guest.R(9), 1);
    }
    return false;
}
bool ChairsBefore(Guest &guest) { // (le jeu fait avancer la ligne de 360 pas avant de la montrer)
    guest.R(8) = 1000;
    return false;
}
void ChairStarts() {
    constexpr uint32_t kUp = 0x0605F2F4, kDown = 0x0605F300; // x, y et z des sièges qui naissent
    if (satrecomp::Ram32(kUp) == 0 && satrecomp::Ram32(kUp + 4) == 0xFFF80000 && satrecomp::Ram32(kDown) == 0xFF000000 &&
        satrecomp::Ram32(kDown + 4) == 0xFFA30000) {
        satrecomp::SetRam32(kUp + 4, 0xFFF80000 - kLiftRaise);
        satrecomp::SetRam32(kDown, static_cast<uint32_t>(kLiftEnd - kLiftMore));
        satrecomp::SetRam32(kDown + 4, 0xFFA30000 - 0x1E0C00); // (la pente du câble, sur 96 unités)
    }
}

// L'introduction en 16/9 : les panneaux des noms (une seule image, unie sur ses bords) vont jusqu'aux bords de l'écran.
// Une bande de la couleur de leur coin (ses 8 premiers points) les prolonge.
void WidenPanels(satrecomp::video::Frame &frame) {
    using satrecomp::video::Quad;
    const float extra = (static_cast<float>(frame.spriteWidth) - frame.hardwareWidth) * 0.5f;
    if (extra <= 0 || g_sinceGround > 30) {
        return;
    }
    for (uint32_t i = 0; i < frame.quads.size(); i++) {
        const Quad panel = frame.quads[i];
        if (panel.solid || panel.key || panel.width != 192 || panel.height != 132 || panel.color != 0x0410 || (panel.mode & 0x38) != 0) {
            continue;
        }
        const float left = panel.corner[0][0], right = panel.corner[1][0], whole = static_cast<float>(frame.spriteWidth);
        std::vector<Quad> bands;
        const auto band = [&](float from, float to) {
            Quad &q = bands.emplace_back(panel);
            const float x[4] = {from, to, to, from};
            for (int c = 0; c < 4; c++) {
                q.corner[c][0] = x[c];
                q.raw[c][0] = x[c] - extra - 0.5f;
            }
            q.width = 8;
            q.height = 1;
        };
        if (panel.raw[0][0] <= 0 && left > 0) {
            band(-1, left);
        }
        if (panel.raw[1][0] >= frame.hardwareWidth - 1 && right < whole) {
            band(right, whole + 1);
        }
        const uint32_t more = static_cast<uint32_t>(bands.size());
        frame.quads.insert(frame.quads.begin() + i, bands.begin(), bands.end());
        for (satrecomp::video::Vdp1Event &event : frame.events) {
            if (event.firstQuad > i) {
                event.firstQuad += more;
            } else if (i < event.firstQuad + event.quadCount) {
                event.quadCount += more;
            }
        }
        i += more;
    }
}

// Des images de plus dans une liste de dessin (l'évènement `e`), à la place `at`
void AddQuads(satrecomp::video::Frame &frame, size_t e, uint32_t at, const std::vector<satrecomp::video::Quad> &more) {
    frame.quads.insert(frame.quads.begin() + at, more.begin(), more.end());
    const auto count = static_cast<uint32_t>(more.size());
    for (size_t i = 0; i < frame.events.size(); i++) {
        frame.events[i].firstQuad += i != e && frame.events[i].firstQuad >= at ? count : 0;
    }
    frame.events[e].quadCount += count;
}
// Une flèche : le coin jaune et noir qui encadre le surfeur, la pointe en (x, y), tournée de `turn` quarts de tour (0 : vers
// le haut, puis comme une montre). `half` : sa demi-largeur ; `high` : sa longueur, moitié vide comprise
satrecomp::video::Quad Arrow(const satrecomp::video::Frame &frame, const satrecomp::video::Quad &model, float x, float y, int turn, float half, float high) {
    static constexpr float kShape[4][2] = {{0, 0}, {1, 0.5f}, {0, 1}, {-1, 0.5f}};
    const float extra = (static_cast<float>(frame.spriteWidth) - frame.hardwareWidth) * 0.5f;
    satrecomp::video::Quad arrow = model;
    for (int c = 0; c < 4; c++) {
        const float across = kShape[c][0] * half, along = kShape[c][1] * high;
        const float dx = turn == 0 ? across : turn == 1 ? -along : turn == 2 ? -across : along;
        const float dy = turn == 0 ? along : turn == 1 ? across : turn == 2 ? -along : -across;
        arrow.corner[c][0] = x + dx;
        arrow.corner[c][1] = y + dy;
        arrow.raw[c][0] = x + dx - extra - 0.5f;
        arrow.raw[c][1] = y + dy - 0.5f;
    }
    arrow.texture = 0x1ACE0;
    arrow.width = arrow.height = 64;
    arrow.color = 0x0040;
    arrow.lines = 64;
    return arrow;
}

// Le mot END de la roue des lettres : le jeu l'a en un seul signe, trois petites lettres en escalier, qui paraît mal aligné.
// Le voici avec les lettres du jeu, côte à côte
void EndLetters(satrecomp::video::Frame &frame) {
    using satrecomp::video::Quad;
    const auto glyph = [](char c) { return (satrecomp::Ram32(0x0607E5F0 + static_cast<uint32_t>(c - 32) * 8 + 4) >> 16) * 8; };
    const uint32_t sign = glyph('[');
    for (size_t e = 0; e < frame.events.size(); e++) {
        const satrecomp::video::Vdp1Event event = frame.events[e];
        if (event.kind != satrecomp::video::Vdp1Event::Kind::Draw) {
            continue;
        }
        for (uint32_t i = event.firstQuad; i < event.firstQuad + event.quadCount; i++) {
            const Quad q = frame.quads[i];
            if (q.solid || q.key || q.texture != sign || q.width != 24 || q.height != 16) {
                continue;
            }
            // (en parts de la largeur du signe ; et moins haut que les autres lettres, à la même hauteur)
            struct Letter {
                char c;
                uint16_t width;
                float from, to;
            };
            static constexpr Letter kLetters[3] = {{'E', 16, -0.08f, 0.26f}, {'N', 24, 0.19f, 0.71f}, {'D', 16, 0.64f, 0.98f}};
            static constexpr float kTop = 0.16f, kBottom = 0.84f;
            std::vector<Quad> letters;
            for (const Letter &letter : kLetters) {
                Quad &l = letters.emplace_back(q);
                l.texture = glyph(letter.c);
                l.width = letter.width;
                const auto place = [&](const float (&was)[4][2], float (&now)[4][2]) {
                    const float x = was[0][0], y = was[0][1], wide = was[1][0] - x, high = was[3][1] - y;
                    for (int c = 0; c < 4; c++) {
                        now[c][0] = x + wide * (c == 0 || c == 3 ? letter.from : letter.to);
                        now[c][1] = y + high * (c < 2 ? kTop : kBottom);
                    }
                };
                place(q.corner, l.corner);
                place(q.raw, l.raw);
            }
            frame.quads[i] = letters[0];
            AddQuads(frame, e, i + 1, {letters[1], letters[2]});
            return;
        }
    }
}

// Le choix REGULAR / GOOFY (haut et bas), que rien n'annonçait : une flèche au-dessus du mot, une au-dessous, faites du coin
// jaune et noir qui encadre le surfeur, tourné d'un huitième de tour. Le mot descend un peu pour laisser la place à la première, et se dessine
// en dernier : une casquette le couvrirait.
void StanceArrows(satrecomp::video::Frame &frame) {
    using satrecomp::video::Quad;
    constexpr float kLine = 57, kDown = 11; // où le jeu écrit le mot, et de combien il descend
    constexpr float kHalf = 15, kHigh = 22, kUpAt = 55.5f, kDownAt = 98.5f; // les flèches : leurs pointes, en points du jeu
    constexpr float kSideAt = 6, kSideLine = 139, kSideHalf = 21, kSideHigh = 30; // (celles des côtés, comptées depuis le bord)
    if (g_sinceGround <= 30) {
        return;
    }
    for (size_t e = 0; e < frame.events.size(); e++) {
        const satrecomp::video::Vdp1Event event = frame.events[e];
        if (event.kind != satrecomp::video::Vdp1Event::Kind::Draw) {
            continue;
        }
        const uint32_t end = event.firstQuad + event.quadCount;
        // (sur l'écran des surfeurs cachés, le titre vient après le mot)
        const bool title = std::any_of(frame.quads.begin() + event.firstQuad, frame.quads.begin() + end, [](const Quad &q) {
            return !q.solid && !q.key && q.mode == 0x1480 && q.texture == 0x1C1E0 && q.width == 160 && q.height == 24 && q.color == 0x0060;
        });
        std::vector<Quad> word;
        float left = 1e9f, right = -1e9f;
        for (uint32_t i = event.firstQuad; i < end; i++) {
            Quad &q = frame.quads[i];
            if (q.solid || q.key || q.mode != 0x1480) {
                continue;
            }
            if (title && q.color == 0 && q.height == 16 && q.raw[0][1] == kLine) {
                left = std::min(left, q.corner[0][0]);
                right = std::max(right, q.corner[1][0]);
                Quad &moved = word.emplace_back(q);
                for (int c = 0; c < 4; c++) {
                    moved.corner[c][1] += kDown;
                    moved.raw[c][1] += kDown;
                }
            }
        }
        if (word.empty()) {
            continue;
        }
        const auto first = frame.quads.begin() + event.firstQuad, written = first + event.quadCount;
        std::copy(word.begin(), word.end(), std::remove_if(first, written, [&](const Quad &q) {
            return !q.solid && !q.key && q.mode == 0x1480 && q.color == 0 && q.height == 16 && q.raw[0][1] == kLine;
        }));
        const float middle = (left + right) * 0.5f;
        std::vector<Quad> arrows = {Arrow(frame, word.back(), middle, kUpAt, 0, kHalf, kHigh), Arrow(frame, word.back(), middle, kDownAt, 2, kHalf, kHigh)};
        // (vers l'extérieur : à gauche le tableau de progression, à droite les surfeurs cachés, dès qu'il y en a)
        if (g_riders.since < 12) {
            const float whole = static_cast<float>(frame.spriteWidth);
            arrows.push_back(Arrow(frame, word.back(), kSideAt, kSideLine, 3, kSideHalf, kSideHigh));
            if (g_riders.more && g_riders.page == 1) {
                arrows.push_back(Arrow(frame, word.back(), whole - kSideAt, kSideLine, 1, kSideHalf, kSideHigh));
            }
        }
        AddQuads(frame, e, end, arrows);
    }
}

// L'heure et le temps d'une course. Le jeu a un cycle du jour : d'une heure il tire la lumière et l'un des trois ciels de
// la piste (0x0600CF88). Il prend midi, ou l'heure de l'horloge de la Saturn décalée selon la piste, ou ce que demande une
// direction tenue avec A au choix de la piste. Ici l'heure est tirée au sort à chaque départ, y compris en recommençant ;
// le jeu la garde avec la course (les ralentis la retrouvent), et la neige en découle.
constexpr uint32_t kRaceTime = 0x0607C14C, kCourse = 0x06078BB4, kLastWild = 6, kNoon = 720; // (minutes ; les pistes à ciels)
struct {
    uint32_t races = 0, minute = kNoon;
    bool first = false; // l'heure tirée au départ, que le jeu demande une seconde fois
} g_day;
uint32_t DayPart(uint32_t minute) { // nuit, aube, jour, soir
    return minute < 270 || minute >= 1120 ? 0 : minute < 420 ? 1 : minute < 970 ? 2 : 3;
}
// Combien de neige pour cette heure (chaque minute a la sienne) ; -1 : comme le jeu
int SnowLevel(uint32_t minute) {
    return minute == kNoon ? -1 : static_cast<int>(Mix(0x51ED270B, minute) >> 40 & 0xFFFF) % 5;
}
// Ce que le joueur a choisi sur l'affiche de la piste (0 : au hasard), et le panneau où il le fait
enum { kRandom, kDawn, kDay, kDusk, kNight, kTimes };
enum { kClear = 1, kSnow, kStorm, kWeathers };
struct {
    int time = kRandom, weather = kRandom; // (gardés d'une course à l'autre)
    bool open = false, passed = false;     // `passed` : validé, l'appui est laissé au menu du jeu
    int row = 0, before[2] = {kRandom, kRandom}; // (ce que B remet)
    uint32_t since = 1000;                 // images d'écran depuis que le menu a montré l'affiche
    int shown = 0;                         // 0 à kPanelTime : l'entrée du panneau
    int slide[2] = {0, 0};                 // le choix qui vient de changer glisse à sa place
    uint32_t clock = 0;
} g_choice;
constexpr int kPanelTime = 14, kSlideTime = 10;
// Les logos du démarrage passés, l'écran encore noir : le portage dit comment ouvrir les réglages (port/welcome.h)
struct {
    uint32_t since = 1000, clock = 0; // images d'écran depuis que le jeu y est, et depuis son arrivée
} g_logos;
bool g_raced = false; // la course est finie : retour au choix de la piste, pas à l'écran titre
bool Choosing() {
    return satrecomp::FeatureOn("conditions") && satrecomp::FeatureOn("daytime");
}
int ChosenWeather() { // pour la course en cours
    return Choosing() ? g_choice.weather : kRandom;
}
uint32_t NewMinute() {
    static const char *asked = getenv("SSS_HEURE"), *seed = getenv("SSS_HASARD"); // (essais)
    static const uint64_t chance = seed ? strtoull(seed, nullptr, 0) : uint64_t{std::random_device{}()} << 32 | std::random_device{}();
    if (asked) {
        return static_cast<uint32_t>(atoi(asked)) % 1440;
    }
    // (le jour deux fois sur cinq, et une fois sur cinq la nuit, l'aube, le soir. Avant 20 h et après 4 h la
    // nuit du jeu est brune : elle est prise entre les deux, voir Moonlight)
    static constexpr uint32_t kFrom[5] = {1200, 290, 460, 720, 990}, kSpan[5] = {480, 110, 260, 240, 110};
    uint32_t minute = kNoon;
    g_day.races++;
    const int time = Choosing() ? g_choice.time : kRandom, weather = ChosenWeather();
    static constexpr int kLevel[kWeathers] = {-1, 0, 1, 4};
    for (uint32_t turn = 0; turn < 64; turn++) {
        const uint64_t drawn = Mix(chance, g_day.races * 64ull + turn), more = Mix(drawn, 0x2545F491);
        const uint32_t any = static_cast<uint32_t>(drawn >> 33) % 5;
        const uint32_t part = time == kDawn ? 1 : time == kDay ? 2 + any % 2 : time == kDusk ? 4 : time == kNight ? 0 : any;
        minute = (kFrom[part] + static_cast<uint32_t>(more >> 33) % kSpan[part]) % 1440;
        if (minute != kNoon && (time != kRandom || DayPart(minute) != DayPart(g_day.minute)) &&
            (weather != kRandom ? SnowLevel(minute) == kLevel[weather] : SnowLevel(minute) != SnowLevel(g_day.minute))) {
            break;
        }
    }
    return minute;
}
bool RaceTime(Guest &guest) { // r10 : l'heure que le jeu a choisie ; à r14 + 4 : la redemander en recommençant
    constexpr uint32_t kDrawn = 2; // (le jeu ne regarde que si ce n'est pas zéro)
    const uint32_t pad = satrecomp::Ram32(0x060513A8) >> 16; // (0 : appuyé)
    if (guest.Read32(guest.R(14) + 4) == kDrawn) {
        return false; // (la même arrivée, vue deux fois)
    }
    if (const char *course = getenv("SSS_PISTE")) { // (essai : cette piste-là)
        guest.Write32(guest.R(14), static_cast<uint32_t>(atoi(course)));
        guest.Write32(kCourse, static_cast<uint32_t>(atoi(course)));
    }
    const bool chosen = guest.Read32(guest.R(14) + 4) == 0 && (guest.R(10) != kNoon || (pad & 0x1400) == 0);
    if (satrecomp::FeatureOn("daytime") && !chosen && guest.Read32(kCourse) <= kLastWild) {
        g_day.minute = NewMinute();
        g_day.first = true;
        guest.R(10) = g_day.minute;
        guest.Write32(guest.R(14) + 4, kDrawn);
        if (getenv("SSS_HEURES")) {
            fprintf(stderr, "heure: depart %u:%02u neige %d\n", g_day.minute / 60, g_day.minute % 60, SnowLevel(g_day.minute));
        }
    }
    return false;
}
bool RaceAgain(Guest &guest) { // r0 : l'heure de l'horloge
    if (satrecomp::FeatureOn("daytime") && guest.Read32(kCourse) <= kLastWild) {
        if (guest.R(0) == g_day.minute) {
            return false; // (déjà fait)
        }
        if (!g_day.first) {
            g_day.minute = NewMinute();
        }
        g_day.first = false;
        guest.R(0) = g_day.minute;
        if (getenv("SSS_HEURES")) {
            fprintf(stderr, "heure: course %u:%02u neige %d\n", g_day.minute / 60, g_day.minute % 60, SnowLevel(g_day.minute));
        }
    }
    return false;
}

// Le jeu affiche-t-il ses temps ? (BEST TIME et TOTAL TIME : une descente ; ni sa présentation, ni son résultat)
void SeeTime(const satrecomp::video::Frame &frame) {
    using satrecomp::video::Quad;
    const auto written = [&frame](const char *word) {
        uint32_t letters[8];
        const size_t count = strlen(word);
        for (size_t i = 0; i < count; i++) {
            letters[i] = (Ram32(0x0607E5F0 + static_cast<uint32_t>(word[i] - 32) * 8 + 4) >> 16) * 8;
        }
        return std::search(frame.quads.begin(), frame.quads.end(), letters, letters + count, [](const Quad &q, uint32_t texture) {
                   return !q.solid && q.texture == texture;
               }) != frame.quads.end();
    };
    if (g_sinceGround <= 30 && written("BEST") && written("TOTAL")) {
        g_sinceTime = 0;
    }
}

// Avant de dessiner une image : les morceaux lointains prennent leur place parmi les faces du jeu, du plus loin au plus près
void Scene(satrecomp::video::Frame &frame) {
    using satrecomp::video::Quad;
    WidenPanels(frame);
    SeeTime(frame);
    StanceArrows(frame);
    EndLetters(frame);
    if (!Far() || g_sinceGround > 30) {
        return;
    }
    static const char *asked = getenv("SSS_BRUME"); // (essai : où le brouillard commence, en parts de la limite)
    frame.fogStart = asked ? kFogEnd * static_cast<float>(atof(asked)) : kFogStart;
    frame.fogEnd = FarEnd();
    frame.levelDepth = Whole();
    static const char *shape = getenv("SSS_FORME");
    frame.fogDensity = shape ? static_cast<float>(atof(shape)) : kFogDensity;
    static const char *mist = getenv("SSS_NAPPES"), *high = getenv("SSS_HAUT"), *from = getenv("SSS_DEBUT"), *most = getenv("SSS_TEINTE");
    frame.fogWhole = kFogEnd;
    frame.fogMost = most ? static_cast<float>(atof(most)) : kFogMost;
    static std::vector<std::array<float, 3>> ground;
    static std::vector<std::array<float, 7>> clouds;
    for (const auto &event : frame.events) {
        for (const auto &far : g_far) {
            if (event.kind == satrecomp::video::Vdp1Event::Kind::Draw && std::equal(far.camera, far.camera + 12, event.camera)) {
                ground = far.ground;
                clouds = far.clouds;
            }
        }
    }
    // (la Russie, seule piste de 81 morceaux : son décor est bas dans l'image, une brume haute le cachait)
    const bool thin = satrecomp::Ram32(kPieceCount) == 81;
    frame.mist.start = from ? static_cast<float>(atof(from)) : kMistStart;
    frame.mist.density = mist ? static_cast<float>(atof(mist)) : thin ? kThinDensity : kMistDensity;
    frame.mist.height = high ? static_cast<float>(atof(high)) : thin ? kThinHeight : kMistHeight;
    frame.mist.ground = ground;
    frame.mist.clouds = clouds;
    // La neige qui tombe : une centaine de flocons à plat, une image de 8 points. Là où le jeu en met, une vraie chute de
    // neige (snow.vert) les remplace
    static float snow = 0, much = 0.35f;
    static bool snowing = false;
    int flakes = 0;
    const auto flake = [](const Quad &q) { return !q.solid && q.width == 8 && q.height == 8 && q.mode == 0x1480 && q.color != 0; };
    if (satrecomp::FeatureOn("snowfall")) {
        flakes = static_cast<int>(std::count_if(frame.quads.begin(), frame.quads.end(), flake));
        for (Quad &q : frame.quads) {
            if (flake(q)) {
                std::fill(q.clip, q.clip + 4, 0.0f);
            }
        }
        if (frame.quads.size() > 20) { // (le jeu ne dessine qu'une image sur deux)
            // (l'heure tirée au sort dit combien ; il peut alors neiger là où le jeu ne le fait pas)
            static constexpr float kThere[5] = {0.08f, 0.2f, 0.35f, 0.6f, 1.0f}, kElsewhere[5] = {0, 0.35f, 0, 0.12f, 0.6f};
            const uint32_t minute = satrecomp::Ram32(kRaceTime);
            const int level = satrecomp::FeatureOn("daytime") && satrecomp::Ram32(kCourse) <= kLastWild && minute < 1440 ? SnowLevel(minute) : -1;
            snowing = flakes >= 12;
            much = level < 0 ? (snowing ? 0.35f : much) : snowing ? kThere[level] : kElsewhere[level];
            if (const int weather = ChosenWeather(); level >= 0 && weather != kRandom && minute == g_day.minute) {
                static constexpr float kAsked[kWeathers] = {0, 0, 0.35f, 1.0f};
                much = kAsked[weather];
            }
            snowing = (snowing || level >= 0) && much > 0;
            snow = std::clamp(snow + (snowing ? 0.08f : -0.08f), 0.0f, 1.0f);
        }
    } else {
        snow = 0;
    }
    static const char *thick = getenv("SSS_NEIGE"); // (essai : combien)
    frame.mist.snow = snow * (thick ? static_cast<float>(atof(thick)) : much);
    if (g_cloudTextures[0] && !clouds.empty()) {
        for (Quad &q : frame.quads) {
            if (q.solid && q.width == 32 && q.height == 32 && (q.texture == g_cloudTextures[0] || q.texture == g_cloudTextures[1])) {
                static const bool shown = getenv("SSS_PLAQUES") != nullptr; // (essai : les plaques du jeu, en magenta)
                if (shown) {
                    q.flags |= satrecomp::video::kQuadFlat;
                    q.color = 0xFC1F;
                    q.mode = 0xC0;
                    continue;
                }
                std::fill(q.clip, q.clip + 4, 0.0f); // (rien n'en est dessiné)
            }
        }
    }
    for (size_t e = 0; e < frame.events.size(); e++) {
        satrecomp::video::Vdp1Event &event = frame.events[e];
        if (event.kind != satrecomp::video::Vdp1Event::Kind::Draw) {
            continue;
        }
        const std::vector<FarFace> *faces = nullptr;
        for (const auto &far : g_far) {
            if (std::equal(far.camera, far.camera + 12, event.camera)) {
                faces = &far.faces;
            }
        }
        const auto begin = frame.quads.begin() + event.firstQuad, end = begin + event.quadCount;
        const auto model = std::find_if(begin, end, [](const Quad &q) { return q.solid; });
        if (!faces || faces->empty() || model == end) {
            continue;
        }
        static const bool check = getenv("SSS_LOIN_ESSAI") != nullptr;
        if (check) {
            uint32_t game = 0, found = 0, same = 0, unknown = 0;
            float off = 0;
            std::map<uint64_t, const FarFace *> by;
            for (const FarFace &f : *faces) {
                by[f.command.key] = &f;
            }
            for (auto q = begin; q != end; q++) {
                if (q->solid && q->mode == 0x1080 && q->depth > 700) {
                    game++;
                    const auto it = by.find(q->key);
                    if (it == by.end()) {
                        unknown++;
                        continue;
                    }
                    const FarFace &f = *it->second;
                    found++;
                    same += f.mode == q->mode && f.color == q->color && (f.texture >> 16) * 8 == q->texture && ((f.texture >> 8) & 0x3F) * 8 == q->width && (f.texture & 0xFF) == q->height;
                    if (!((q->flags ^ (f.control >> 3)) & 6)) {
                        for (int i = 0; i < 12; i++) {
                            off = std::max(off, std::fabs(f.command.view[i / 3][i % 3] - q->view[i / 3][i % 3]));
                        }
                    }
                }
            }
            fprintf(stderr, "loin : jeu %u, refaites %zu, retrouvées %u (pareilles %u, écart %.3f), inconnues %u\n", game, faces->size(), found, same, off, unknown);
            continue;
        }
        std::set<uint64_t> drawn;
        for (auto q = begin; q != end; q++) {
            if (q->solid) {
                drawn.insert(q->key);
            }
        }
        std::vector<Quad> all(frame.quads.begin(), begin);
        all.reserve(frame.quads.size() + faces->size());
        auto next = faces->begin();
        const auto add = [&](float beyond) {
            for (; next != faces->end() && next->command.depth > beyond; ++next) {
                if (next->late && drawn.count(next->command.key)) {
                    continue;
                }
                Quad &q = all.emplace_back(*model);
                const satrecomp::keys::Command &command = next->command;
                const float extra = (static_cast<float>(frame.spriteWidth) - frame.hardwareWidth) * 0.5f;
                for (int c = 0; c < 4; c++) {
                    const float z = std::max(command.view[c][2], 4.0f);
                    q.raw[c][0] = command.view[c][0] * command.focal[0] / z + q.center[0];
                    q.raw[c][1] = command.view[c][1] * command.focal[1] / z + q.center[1];
                    q.corner[c][0] = q.raw[c][0] + 0.5f + extra;
                    q.corner[c][1] = q.raw[c][1] + 0.5f;
                    q.gouraud[c] = 0;
                }
                std::copy(&command.view[0][0], &command.view[0][0] + 12, &q.view[0][0]);
                std::copy(command.place, command.place + 3, q.place);
                q.body = 0;
                q.part = 0;
                q.key = command.key;
                q.depth = command.depth;
                q.texture = (next->texture >> 16) * 8;
                q.width = ((next->texture >> 8) & 0x3F) * 8;
                q.height = next->texture & 0xFF;
                q.color = next->color;
                q.mode = next->mode & ~4;
                q.flags = static_cast<uint16_t>((q.flags & ~7) | ((next->control & 0x30) >> 3) | ((next->control & 15) == 4 ? satrecomp::video::kQuadFlat : 0));
                q.lines = 64;
            }
        };
        for (auto q = begin; q != end; q++) {
            if (q->solid) {
                add(q->depth);
            }
            all.push_back(*q);
        }
        add(-1e9f);
        const uint32_t more = static_cast<uint32_t>(all.size()) - (event.firstQuad + event.quadCount);
        all.insert(all.end(), end, frame.quads.end());
        for (satrecomp::video::Vdp1Event &later : frame.events) {
            if (later.firstQuad > event.firstQuad) {
                later.firstQuad += more;
            }
        }
        event.quadCount += more;
        frame.quads = std::move(all);
    }
}

void ChoiceTime();
void FollowRun();
void KeepRun(bool putBack, int place);
void ApplyMargins() {
    g_sinceGround++;
    g_sinceTime = std::min(g_sinceTime + 1, 1000u);
    ChoiceTime();
    FollowRun();
    ChairStarts();
    if (g_sinceGround > 30) { // (hors d'une descente, chaque modèle est placé devant la caméra : elle ne bouge pas)
        g_camera.known = false;
        for (float (&camera)[12] : satrecomp::keys::g_listCamera) {
            std::fill(camera, camera + 12, 0.0f);
            camera[0] = camera[5] = camera[10] = 1;
        }
    }
    // (essais : SSS_PISTE=N mène chaque lieu du menu à la piste N, SSS_MOT=adresse:valeur force un mot)
    if (const char *course = getenv("SSS_PISTE")) {
        for (uint32_t at = 0x0605F30C; at < 0x0605F328; at += 4) {
            satrecomp::SetRam32(at, atoi(course));
        }
    }
    if (const char *word = getenv("SSS_MOT")) {
        char *value = nullptr;
        const uint32_t at = strtoul(word, &value, 16);
        satrecomp::SetRam32(at, strtoul(value + 1, nullptr, 16));
    }
    static const char *asked = getenv("SSS_MARGE");
    const uint32_t margin = asked ? atoi(asked) : satrecomp::FeatureOn("widescreen") || satrecomp::FeatureOn("fluid") ? 400 : 0;
    if (getenv("SSS_COMPTE")) {
        static uint32_t faces = 0, points = 0, n = 0;
        faces = std::max(faces, satrecomp::Ram32(0x060FFC74) >> 16);
        points = std::max(points, satrecomp::Ram32(0x060FFC74) & 0xFFFF);
        if (++n % 100 == 0) {
            fprintf(stderr, "faces %u/%u\n", faces, points);
            faces = points = 0;
        }
    }
    for (const uint32_t at : kMargins) {
        if (satrecomp::Ram32(at) != margin) {
            satrecomp::SetRam32(at, margin);
        }
    }
}

// Le titre et les options sont des images faites pour le 4:3 : au-delà, leur motif recommence au hasard
bool FlatScreen() {
    return satrecomp::Ram32(0x060513A4) == 0 && g_sinceGround > 40; // (l'introduction : une vraie descente)
}

// L'affichage de jeu en 16/9 : les lettres (à plat, 16 couleurs, banque 0) sont dessinées en dernier. Une ligne de
// lettres voisines va avec le bord dont elle est proche ; ce qui est au milieu y reste.
void ArrangeHud(satrecomp::video::Frame &frame, float extra) {
    using satrecomp::video::Quad;
    const auto letter = [](const Quad &q) { return !q.solid && !q.key && (q.mode & 0xFF38) == 0x1400 && q.color == 0; };
    for (const satrecomp::video::Vdp1Event &event : frame.events) {
        if (event.kind != satrecomp::video::Vdp1Event::Kind::Draw) {
            continue;
        }
        const uint32_t end = event.firstQuad + event.quadCount;
        if (g_sinceGround > 30) { // (pas une descente : un menu garde sa mise en page)
            continue;
        }
        // La saisie du nom (« INPUT YOUR NAME ») se lit d'un bloc au milieu : les lettres choisies, la colonne, les tirets
        static constexpr uint32_t kInput[] = {0x112C0, 0x115C0, 0x11740, 0x11A00, 0x11980};
        const auto first = frame.quads.begin() + event.firstQuad, last = first + event.quadCount;
        if (std::search(first, last, std::begin(kInput), std::end(kInput),
                        [&](const Quad &q, uint32_t texture) { return q.texture == texture && letter(q); }) != last) {
            continue;
        }
        for (uint32_t i = event.firstQuad; i < end;) {
            if (!letter(frame.quads[i])) {
                i++;
                continue;
            }
            uint32_t to = i + 1;
            float left = frame.quads[i].raw[0][0], right = frame.quads[i].raw[1][0];
            while (to < end && letter(frame.quads[to]) && std::fabs(frame.quads[to].raw[0][1] - frame.quads[i].raw[0][1]) < 3 &&
                   std::fabs(frame.quads[to].raw[0][0] - right) < 40) {
                left = std::min(left, frame.quads[to].raw[0][0]);
                right = std::max(right, frame.quads[to].raw[1][0]);
                to++;
            }
            const float shift = right < 150 ? -extra : left > 202 ? extra : 0;
            for (; i < to; i++) {
                for (int c = 0; c < 4; c++) {
                    frame.quads[i].corner[c][0] += shift;
                    frame.quads[i].raw[c][0] += shift;
                }
            }
        }
    }
}

// La nuit, le jeu retire 128 à chaque couleur : on n'y voit plus ni le surfeur ni les rochers. Un clair de lune, plus bleu
bool Moonlight(Guest &guest) { // ce qui est retiré au rouge, au vert et au bleu : r12, r11, r0
    static const char *asked = getenv("SSS_LUNE"); // (essai : rouge,vert,bleu)
    unsigned take[3] = {96, 84, 60};
    if (satrecomp::FeatureOn("daytime") && guest.R(12) == 128 && guest.R(11) == 128 && guest.R(0) == 128) {
        if (asked) {
            sscanf(asked, "%u,%u,%u", &take[0], &take[1], &take[2]);
        }
        guest.R(12) = take[0];
        guest.R(11) = take[1];
        guest.R(0) = take[2];
    }
    return false;
}

// Le nom d'un record : cinq lettres (0 vide, 1 à 26 A à Z, 38 fin) en 060660BC, celle qu'on choisit en 060660C4. Le dernier
// nom entré est remis, le curseur à la fin : un appui sur A suffit, B revient en arrière
constexpr uint32_t kName = 0x060660BC, kNamePlace = 0x060660C4;
constexpr char kNameFile[] = "last_name.txt";
bool NameStart(Guest &) {
    uint8_t *name = Ram(kName);
    if (!satrecomp::FeatureOn("lastname") || !name || name[0] != 1 || name[1] || name[2] || name[3] || name[4] || Ram32(kNamePlace) != 0) {
        return false; // (déjà remis, ou en cours)
    }
    static const std::string path = satrecomp::DataFilePath(kNameFile);
    int letters[5] = {};
    FILE *file = path.empty() ? nullptr : fopen(path.c_str(), "r");
    if (!file) {
        return false;
    }
    const bool whole = fscanf(file, "%d %d %d %d %d", &letters[0], &letters[1], &letters[2], &letters[3], &letters[4]) == 5;
    fclose(file);
    for (int letter : letters) {
        if (!whole || letter < 0 || letter > 37) {
            return false;
        }
    }
    int count = 5;
    while (count > 0 && letters[count - 1] == 0) {
        count--;
    }
    if (count == 0) {
        return false;
    }
    for (int i = 0; i < 5; i++) {
        name[i] = static_cast<uint8_t>(letters[i]);
    }
    if (count < 5) { // (la roue sur END, juste après le nom ; un nom de cinq lettres reste sur la dernière)
        name[count] = 38;
    }
    SetRam32(kNamePlace, static_cast<uint32_t>(std::min(count, 4)));
    return false;
}
bool NameDone(Guest &) {
    static const std::string path = satrecomp::DataFilePath(kNameFile);
    static std::array<int, 5> written{};
    std::array<int, 5> letters{};
    const uint8_t *name = Ram(kName);
    if (!name || path.empty() || satrecomp::RunningAhead() || !satrecomp::FeatureOn("lastname")) {
        return false;
    }
    int filled = 0;
    for (int i = 0; i < 5; i++) {
        letters[i] = name[i] > 37 ? 0 : name[i];
        filled += letters[i];
    }
    if (filled == 0 || letters == written) {
        return false;
    }
    if (FILE *file = fopen(path.c_str(), "w")) {
        fprintf(file, "%d %d %d %d %d\n", letters[0], letters[1], letters[2], letters[3], letters[4]);
        fclose(file);
        written = letters;
    }
    return false;
}

// Réactivité : entre un appui et l'image qui le montre, le jeu met 9 images d'écran, à cause de ses étapes (lire, calculer,
// préparer, dessiner, montrer). Il est donc calculé un peu en avance, et c'est cette image future qui est montrée
int Ahead() {
    static const char *asked = getenv("SSS_AVANCE");
    return !satrecomp::FeatureOn("responsive") ? 0 : asked ? atoi(asked) : 4;
}
// Ce qui est noté plus haut des images en préparation, gardé avant les images en avance et remis après
// (deux places : l'image elle-même, et la plus en avance)
void KeepNotes(bool putBack, int place) {
    struct Kept {
        decltype(g_view) view;
        decltype(g_from) from;
        decltype(g_body) body;
        decltype(g_parts) parts;
        decltype(g_camera) camera;
        std::remove_reference_t<decltype(g_far[0])> far[2];
        uint32_t farFrom, sinceGround;
        decltype(g_day) day;
        decltype(g_choice) choice;
        decltype(g_logos) logos;
        decltype(g_riders) riders;
        decltype(g_board) board;
        bool raced;
    };
    static Kept places[2];
    auto &[view, from, body, parts, camera, far, farFrom, sinceGround, day, choice, logos, riders, board, raced] = places[place];
    const auto keep = [putBack](auto &kept, auto &now) {
        if constexpr (std::is_trivially_copyable_v<std::remove_reference_t<decltype(now)>>) {
            putBack ? memcpy(&now, &kept, sizeof(now)) : memcpy(&kept, &now, sizeof(now));
        } else {
            putBack ? void(now = kept) : void(kept = now);
        }
    };
    keep(view, g_view);
    keep(from, g_from);
    keep(body, g_body);
    keep(parts, g_parts);
    keep(camera, g_camera);
    keep(far[0], g_far[0]);
    keep(far[1], g_far[1]);
    keep(farFrom, g_farFrom);
    keep(sinceGround, g_sinceGround);
    keep(day, g_day);
    keep(choice, g_choice);
    keep(logos, g_logos);
    keep(riders, g_riders);
    keep(board, g_board);
    keep(raced, g_raced);
    KeepRun(putBack, place);
}

// Au premier appui sur l'affiche d'une piste, avant d'aller aux surfeurs : le choix de l'heure et du temps. Le menu du jeu
// attend, sans voir les boutons ; quand le choix est validé, il reçoit l'appui sur A
bool Location(Guest &guest) {
    constexpr uint32_t kPressed = 0x060513AC, kHeld = 0x060513A8; // (0 : appuyé)
    constexpr uint16_t kGo = 0x0600, kSecret = 0x0088;
    const uint16_t pressed = static_cast<uint16_t>(~(Ram32(kPressed) >> 16));
    const auto leave = [&guest](uint16_t buttons) { guest.Write16(kPressed, static_cast<uint16_t>(~buttons)); };
    g_choice.since = 0;
    if (!Choosing()) {
        g_choice.open = false;
        return false;
    }
    if (g_choice.passed) { // (la même arrivée, vue deux fois ; ou le menu qui revient à l'affiche)
        g_choice.passed = (pressed & kGo) != 0;
        return false;
    }
    if (!g_choice.open) { // (L et R tenus avec A : les pistes cachées du jeu, tout de suite)
        if ((pressed & kGo) && ((Ram32(kHeld) >> 16) & kSecret) != 0) {
            g_choice.open = true;
            g_choice.row = 0;
            g_choice.before[0] = g_choice.time;
            g_choice.before[1] = g_choice.weather;
            leave(0);
            satrecomp::AskMenuSound(3);
        }
        return false;
    }
    int &value = g_choice.row == 0 ? g_choice.time : g_choice.weather;
    const int count = g_choice.row == 0 ? static_cast<int>(kTimes) : static_cast<int>(kWeathers);
    if (pressed & (kGo | 0x0800)) {
        g_choice.open = false;
        g_choice.passed = true;
        satrecomp::AskMenuSound(2);
        leave(0x0400);
        return false;
    }
    if (pressed & 0x0100) {
        g_choice.open = false;
        g_choice.time = g_choice.before[0];
        g_choice.weather = g_choice.before[1];
        satrecomp::AskMenuSound(7); // (la bulle du retour)
    } else if (pressed & 0x3000) {
        g_choice.row ^= 1;
        satrecomp::AskMenuSound(0);
    } else if (pressed & 0xC000) {
        const int way = pressed & 0x8000 ? 1 : -1;
        value = (value + way + count) % count;
        g_choice.slide[g_choice.row] = way * kSlideTime;
        satrecomp::AskMenuSound(0);
    }
    leave(0);
    return false;
}
// Les surfeurs. Le jeu a un second écran, celui des surfeurs cachés, où l'on va par L ou R sans que rien ne le dise. Dès
// qu'un surfeur y est, on y va aussi en continuant à droite. À gauche du premier surfeur vient le tableau de progression,
// que le menu du jeu attend sans voir les boutons. Des flèches montrent les deux (StanceArrows)
bool Riders(Guest &guest) {
    constexpr uint32_t kPressed = 0x060513AC, kUnlocked = 0x0605F2E0, kFirst = 0x0605F6C4, kSecond = 0x0605F6C8;
    const uint32_t menu = guest.R(14), page = guest.Read32(menu + 80);
    if (page != 1 && page != 2) {
        return false;
    }
    static const char *asked = getenv("SSS_PERSOS"); // (essais)
    if (asked) {
        guest.Write32(kUnlocked, static_cast<uint32_t>(strtoul(asked, nullptr, 0)));
    }
    const uint32_t there = guest.Read32(kUnlocked) >> 1 & 15;
    g_riders.since = 0;
    g_riders.more = there != 0;
    g_riders.page = page;
    const uint16_t pressed = static_cast<uint16_t>(~guest.Read16(kPressed));
    if (g_board.open) {
        if (pressed & 0x8F00) { // (la droite, START, A, B ou C)
            g_board.open = false;
            satrecomp::AskMenuSound(7);
        }
        guest.Write16(kPressed, 0xFFFF);
        return false;
    }
    if (g_board.shown > 0) { // (elle s'en va)
        guest.Write16(kPressed, 0xFFFF);
        return false;
    }
    const int way = pressed & 0x8000 ? 1 : pressed & 0x4000 ? -1 : 0;
    const bool busy = guest.Read32(menu + 112) != 0 || (page == 1 && guest.Read32(menu + 84) != 0);
    if (busy || way == 0 || (pressed & 0x0F88)) {
        return false;
    }
    if (page == 1 && way < 0 && guest.Read32(kFirst) == 0) {
        g_board.open = true;
        satrecomp::AskMenuSound(3);
        guest.Write16(kPressed, 0xFFFF);
        return false;
    }
    if (!there) {
        return false;
    }
    const auto next = [&](int from) { // le prochain surfeur de cet écran dans cette direction (4 ou -1 : aucun)
        while (from >= 0 && from < 4 && page == 2 && !(there >> from & 1)) {
            from += way;
        }
        return from;
    };
    const int now = next(static_cast<int>(guest.Read32(page == 1 ? kFirst : kSecond)) + way);
    if (now >= 0 && now < 4) {
        return false; // (le jeu s'en charge)
    }
    if (page == 2 && way > 0) { // (rien au-delà)
        guest.Write16(kPressed, 0xFFFF);
        return false;
    }
    int arrival = way > 0 ? 0 : 3;
    while (page == 1 && !(there >> arrival & 1)) {
        arrival += way;
    }
    guest.Write32(page == 1 ? kSecond : kFirst, static_cast<uint32_t>(arrival));
    guest.Write16(kPressed, static_cast<uint16_t>(~((pressed & ~0xC000) | 0x0008)));
    return false;
}

// Après une course : le jeu revient à l'écran titre. Ici il reprend au choix de la piste, comme si START venait d'y être choisi
// (de là, B mène toujours au titre)
bool RaceOver(Guest &) { // (dans la boucle principale)
    g_raced = true;
    return false;
}
bool TitleScreen(Guest &guest) { // (l'ancienne image effacée, le titre pas encore commencé)
    if (!g_raced) {
        return false;
    }
    g_raced = false;
    guest.R(0) = 0;
    guest.Leave(0x06016EB8, guest.PR()); // (la fin de la routine, qui rend r0)
    return true;
}

// Au démarrage, les logos passés : l'écran reste noir un instant, pour que le portage y mette son information
bool LogosOver(Guest &guest) {
    constexpr uint32_t kWait = 0x06005604, kHere = 0x06019A6E, kBlack = 10;
    if (g_logos.since > 30) {
        g_logos.clock = 0;
    }
    g_logos.since = 0;
    if (g_logos.clock >= kBlack) {
        return false;
    }
    guest.Leave(kWait, kHere);
    return true;
}
bool LogosDone() {
    return g_logos.since < 30;
}

void ChoiceTime() { // une image d'écran de plus
    g_riders.since = std::min(g_riders.since + 1, 1000u);
    g_board.open = g_board.open && g_riders.since < 8;
    g_board.shown = std::clamp(g_board.shown + (g_board.open ? 1 : -2), 0, 14);
    g_logos.since = std::min(g_logos.since + 1, 1000u);
    g_logos.clock++;
    static bool asked = false;
    if (const char *choice = asked ? nullptr : getenv("SSS_CHOIX")) { // (essai : heure,temps)
        sscanf(choice, "%d,%d", &g_choice.time, &g_choice.weather);
    }
    asked = true;
    g_choice.since = std::min(g_choice.since + 1, 1000u);
    if (g_choice.since > 8) {
        g_choice.open = g_choice.passed = false;
    }
    g_choice.shown = std::clamp(g_choice.shown + (g_choice.open ? 1 : -2), 0, kPanelTime);
    for (int &slide : g_choice.slide) {
        slide -= (slide > 0) - (slide < 0);
    }
    g_choice.clock = g_choice.shown ? g_choice.clock + 1 : 0;
}

#include "panneaux.inc"
#include "succes.inc"
void KeepRun(bool putBack, int place) {
    static decltype(g_run) runs[2];
    auto &run = runs[place];
    putBack ? void(g_run = run) : void(run = g_run);
}

// La pause : Start montre tout de suite CONTINUE, RESTART et QUIT (le jeu n'écrivait que PAUSE et attendait un autre bouton).
// CONTINUE, B et Start reprennent la course, une fois le bouton relâché : sinon le surfeur sauterait
bool PauseMenu(Guest &guest) {
    guest.R(8) = 0;  // (ne pas écrire PAUSE)
    guest.R(10) = 0; // (comme si un bouton venait d'être appuyé)
    return false;
}
constexpr uint32_t kPauseChosen = 0x0600B472;
bool PauseKeys(Guest &guest) { // (dans la boucle du menu à choix, qui sert aussi ailleurs ; r12 : la ligne choisie)
    constexpr uint32_t kHeld = 0x060513A8, kNew = 0x060513AC, kAgain = 0x060513AE; // (la manette ; 0 : appuyé)
    constexpr uint32_t kStart = 0x800, kCancel = 0x100, kOk = 0x600, kLeaving = 2;
    if (guest.Read32(guest.R(14) + 0xAC) != kPauseChosen) {
        return false;
    }
    const uint32_t open = guest.R(14) + 0xA8, again = guest.Read16(kAgain); // (open : le menu reste, tant que ce n'est pas 0)
    if (guest.Read32(open) == kLeaving) {
        const bool released = (guest.Read16(kHeld) & (kStart | kCancel | kOk)) == (kStart | kCancel | kOk);
        guest.Write16(kAgain, released ? 0xFFFF & ~kCancel : 0xFFFF);
    } else if ((guest.Read16(kNew) & kStart) == 0 || (again & kCancel) == 0 || (guest.R(12) == 0 && (again & kOk) != kOk)) {
        guest.Write32(open, kLeaving);
        guest.Write16(kAgain, 0xFFFF);
    }
    return false;
}
bool PauseChosen(Guest &guest) { // r0 : la ligne choisie, -1 annulé, -2 le jeu s'arrête
    if (guest.R(0) != 0 && guest.R(0) != 0xFFFFFFFF) {
        return false;
    }
    guest.R(9) = 0;
    guest.Leave(0x0600B49C, guest.PR()); // (la suite de la course, sans repasser par PAUSE)
    return true;
}

const satrecomp::Lift kLifts[] = {
    {"Landing", 0x0600DAA0, 0x20, 0x715A3C52CFEFEFD5ull, Landing},
    {"Judged", 0x0600D75C, 0x20, 0xFA037714D34F6B83ull, Judged},
    {"GateMissed", 0x0600DE20, 0x10, 0xAF045DFB45BFD109ull, GateMissed},
    {"Finished", 0x0600C33C, 0x20, 0x151DE7C11BBE0C2Full, Finished},
    {"Location", 0x06017480, 0xC, 0x6E9B014218FC57DEull, Location},
    {"SlaveModel", 0x06046FD0, 0x2C, 0x2D236D0A0E47FB79ull, SlaveModel},
    {"MasterModel", 0x060437C4, 0x2A, 0xBABD23B5FB4063C4ull, MasterModel},
    {"SlaveFace", 0x0604726C, 0x20, 0xC5DF7D8F1E6B137Dull, Face},
    {"MasterFace", 0x06042B98, 0x1E, 0x92DC4367A451A1DCull, Face},
    {"LastPiece", 0x0600FCFA, 0x8, 0xDDAE7A03546C9EB5ull, LastPiece},
    {"FarObject", 0x060156E2, 0x8, 0xD1595E2BCD6F1404ull, FarObject},
    {"ChairLeft", 0x0601887E, 0x6, 0xECE05AEF61C90C8Cull, ChairLeft},
    {"ChairsBefore", 0x06017326, 0xA, 0xD1209EB9169C170Eull, ChairsBefore},
    {"RaceTime", 0x0600A95E, 0x8, 0x5C1376B7DAFB4C4Cull, RaceTime},
    {"Moonlight", 0x0600D01C, 0xE, 0x65465777BBFB1FCCull, Moonlight},
    {"NameStart", 0x0600B57E, 0x6, 0x4F5C01B31E3C155Bull, NameStart},
    {"NameDone", 0x0600B94A, 0x6, 0xB37E92F187757A36ull, NameDone},
    {"RaceAgain", 0x0600A9E6, 0x8, 0x84DF4338767A20D5ull, RaceAgain},
    {"Riders", 0x060175C6, 0xA, 0x65B425447EB8AC2Full, Riders},
    {"RaceOver", 0x060055B6, 0x4, 0x779141CA39195BC4ull, RaceOver},
    {"TitleScreen", 0x06016CF4, 0x8, 0x3293636FDAF76BCEull, TitleScreen},
    {"LogosOver", 0x06019A6E, 0x6, 0x626AF28E4D75C7C9ull, LogosOver},
    {"PauseMenu", 0x0600B44C, 0x14, 0xD9747B09FCC84AE1ull, PauseMenu},
    {"PauseChosen", 0x0600B472, 0x8, 0xD02CC936FEA0F7B7ull, PauseChosen},
    {"PauseKeys", 0x0600AD8A, 0x8, 0xE76998887A2D463Eull, PauseKeys},
    {"WholePiece", 0x0600F99E, 0x14, 0xD6F73C5CE4B33715ull, WholePiece},
};

} // namespace

namespace satrecomp {

void RegisterGame() {
    keys::g_list = kList;
    keys::g_listBytes = kListEnd - kList;
    keys::g_stride = 36;
    keys::g_second = kSecond;
    RegisterLifts(kLifts, std::size(kLifts));
    Game &game = TheGame();
    // (en anglais, comme tout le menu)
    game.features.push_back({"fluid", "Display", "60 frames per second",
                             "The game makes 30 pictures a second; the ones in between are drawn. "
                             "The picture comes about 17 ms later.",
                             kFeatureEnhanced});
    game.features.push_back({"responsive", "Game", "Faster controls",
                             "The original game answers a press about 150 ms later. It is run a little ahead, which takes away "
                             "nearly half of that. The game itself does not change. On a machine that cannot keep up, it is left out by itself.",
                             kFeatureEnhanced});
    game.features.push_back({"lastname", "Game", "Remember my name",
                             "The last name entered for a record is there again the next time, even after quitting: press "
                             "A to keep it, B to go back and change it.",
                             kFeatureEnhanced});
    game.features.push_back({"smooth", "Display", "Smooth textures and colours",
                             "Each texture is smoothed according to what it shows (drawing, material or gradient), and the "
                             "lighting has no more steps.",
                             kFeatureEnhanced});
    game.features.push_back({"distance", "Display", "Longer view, with mist",
                             "The course is seen six times farther, and banks of mist lie on the land in the distance. "
                             "Off: the disc's own distance and fade.",
                             kFeatureEnhanced});
    game.features.push_back({"clouds", "Display", "Volumetric clouds",
                             "The clouds that hang over the course are soft volumes one goes through, instead of flat cut-out "
                             "pictures. Needs the longer view.",
                             kFeatureEnhanced});
    game.features.push_back({"snowfall", "Display", "Fuller snowfall",
                             "Where it snows, thousands of flakes fall in depth around you, instead of about a hundred dots. "
                             "Needs the longer view.",
                             kFeatureEnhanced});
    game.features.push_back({"daytime", "Display", "New sky and weather each race",
                             "Each start of a race draws a time of day (dawn, day, dusk or night) and how hard it snows, never "
                             "the same twice running. Hold a direction with A on the course's picture to choose the time yourself.",
                             kFeatureEnhanced});
    game.features.push_back({"conditions", "Game", "Choose the sky and weather",
                             "Before the riders, a panel on the course's picture asks for the time of day and the weather. Both "
                             "are drawn at random until you choose. Needs the new sky and weather.",
                             kFeatureEnhanced});
    game.features.push_back({"buttons", "Display", "Show the buttons",
                             "During a run, what each button does is written on the right: jump, grab, flip, turn and spin. "
                             "A short press of Select hides them, or brings them back.",
                             kFeatureEnhanced});
    game.features.push_back({"backdrops", "Display", "Backdrops redrawn in HD",
                             "The mountains in the background, redrawn four times finer after those on the disc.",
                             kFeatureEnhanced});
    game.achievements = kAchievements;
    game.overlayShown = OverlayShown;
    game.overlaySerial = OverlaySerial;
    game.overlay = Overlay;
    game.selectTap = SelectTap;
    game.frame = ApplyMargins;
    game.scene = Scene;
    game.arrange = ArrangeHud;
    game.runAhead = Ahead;
    game.keepNotes = KeepNotes;
    game.pillarbox = FlatScreen;
    game.logosDone = LogosDone;
    video::Filters::byUse = true;
    video::Motion::lostShade = 0x3800; // (la brume : huit dosages, un par morceau du relief, à tour de rôle)
}

} // namespace satrecomp
