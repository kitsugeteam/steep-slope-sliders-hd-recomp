// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of satrecomp: https://github.com/tmcleroy/satrecomp
// What the renderer hands to a GPU backend for every frame: the VDP1's work since the frame before (its
// drawing commands as quads, framebuffer erases and swaps) and the VDP2's layers, with what is needed to put
// them together. Nothing here depends on a graphics API.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace satrecomp::video {

// One VDP1 drawing command, ready to draw. Positions are in VDP1 framebuffer pixels, a pixel's centre at .5.
struct Quad {
    float corner[4][2]; // A, B, C, D, moved outwards by half a pixel so the pixels the hardware touches are inside
    float clip[4];      // only inside this rectangle (x0, y0, x1, y1; system and user clipping)
    float clipOut[4];   // and outside this one (user clipping in "outside" mode; empty otherwise)
    uint32_t texture;   // address of the character data in VRAM
    uint16_t width, height;
    uint16_t color; // CMDCOLR: the colour of a polygon, the colour bank or table of a sprite
    uint16_t mode;  // CMDPMOD
    uint16_t flags; // kQuad...
    uint16_t lines; // how many lines the hardware draws it in (the longer of its edges A-D and B-C, in pixels)
    uint16_t gouraud[4];
    float raw[4][2] = {}; // the corners as the game gave them
    uint64_t key = 0;     // which of the game's polygons it is (runtime/command_keys.h; 0: not known)
    bool rests = false;   // from Motion: stood still in the world since the picture before
    bool lone = false;    // from Motion: in only one of the two pictures it is shown between
    bool gone = false;    // from Motion: lone, and in the picture before
    bool pops = false;    // from Motion: came into being in plain sight, and is shown only once its picture is reached
    uint8_t kept = 0;     // from Motion: for how many pictures it was shown though the game left it out
    uint8_t body = 0;     // as in command_keys.h: hidden by what is nearer of the same figure, whatever the order (Motion's pictures)
    uint32_t part = 0;    // (command_keys.h)
    float pose[12] = {};
    float pull = 0;       // from Motion: how much nearer than it is this one counts as, where depths are compared
    bool solid = false;   // a face of a 3D model, and then (as in command_keys.h):
    float view[4][3] = {}, focal[2] = {}, place[3] = {};
    float depth = 0;      // how far, as the game sorts it (0: not known)
    // For Shown and Effect: 1 / how far each corner is (0: nothing is hidden behind it, or not known). In an
    // Effect: 1 / the distance at which something in front of it hides it.
    float nearness[4] = {};
    // For Effect: what it showed in the picture before, and how much of the present image is there by now (1: all)
    uint32_t oldTexture = 0;
    uint16_t oldWidth = 0, oldHeight = 0, oldColor = 0, oldFlags = 0;
    float blend = 1;
    int8_t fade = 0; // 1: it was not there before; -1: it is gone in the present picture
    float center[2] = {}; // the pixel x = y = 0 is at (without widescreen)
};

// Does a VDP1 drawing mode leave something of what is there: shadow, half transparent, or a mesh (every other
// pixel, which is drawn here as half transparent)
inline bool Translucent(uint16_t mode) {
    return (mode & 1) != 0 || (mode & 0x100) != 0;
}

enum : uint16_t {
    kQuadFlat = 1,
    kQuadFlipH = 2,
    kQuadFlipV = 4,
    kQuadErase = 8,
    kQuadSpace = 32, // from Motion: corners in space: corner = where on the screen times how far, nearness = how far
    kQuadFilterShift = 6, // (two bits, 64 and 128: how its texture is smoothed; 0 not, 1 line art, 2 noise, 3 gradient: filter.h)
    kQuadNet = 256, // (with a filter of 1: wire netting, drawn as wires: filter.cpp)
    kQuadOddColumns = 16, // when shrinking at high speed, the odd texture columns are the ones used
};

struct Vdp1Event {
    // (Shown, Effect: from Motion: drawn straight to the framebuffer on display, or to the effect layer)
    enum class Kind { Erase, Swap, Draw, Shown, Effect } kind;
    uint32_t firstQuad = 0, quadCount = 0; // Erase: one quad; Draw: the commands of a frame
    uint32_t vram = 0;                     // Draw: which VRAM snapshot the quads' addresses refer to
    bool readBack = false;                 // the game read the framebuffer before this event
    float camera[12] = {};                 // Draw: the camera of the picture's 3D models
    bool clear = false;                    // Shown, Effect: empty the target first
};

struct FrameView {
    bool readBack = false;    // the game read the framebuffer after the last event
    uint8_t nbg1Priority = 0; // 0: that layer is off
    float hardwareWidth = 352; // the framebuffer's width shown without widescreen
    uint32_t spriteWidth = 352, spriteHeight = 224; // the part of the VDP1 framebuffer that is shown
    bool resetSprites = false; // the backend's framebuffers are of another moment (a state was loaded): empty them first

    // VDP2: the picture's size, and for every layer an image of that size, colour in RGB and priority (0: no
    // pixel) in A. Rows are those of the picture (an interlaced picture keeps the other field's rows).
    uint32_t width = 0, height = 0;
    bool interlaced = false;
    // Widescreen: the picture is wider than the hardware's on both sides (the sizes above include that). In a
    // scene that is not meant to be seen beyond the hardware's picture, this many columns on each side show
    // black instead.
    uint32_t blankSides = 0;
    const uint32_t *layers[5] = {}; // RBG0, NBG0..NBG3
    const uint8_t *spriteWindow = nullptr; // 1 where the sprite layer is cut out
    const uint32_t *lineColors = nullptr;  // per row: the line colour screen's colour
    const uint32_t *back = nullptr;        // per row: the back screen's colour; A = 0 where the display is off
    const uint32_t *colors = nullptr;      // colour RAM as 2048 colours

    // The rotation screen (the floor, in most 3D games), for a backend to draw at its own resolution. Per line
    // of a field 8 floats: where the line's first and last dots look in the map (x, y, x, y; in dots), then
    // 1 if the line shows the map there, 0 if nothing, 2 if the line is in layers[0] instead (drawn by the
    // renderer because of something a backend does not do).
    struct Floor {
        const float *lines = nullptr;
        uint32_t lineCount = 0, dots = 0; // lines of a field, dots a line
        const uint8_t *vram = nullptr;    // VDP2 video memory, 512 KiB
        uint32_t planes[16] = {};         // address of each of the map's 4x4 planes
        bool fourCell = false, twoWord = false, extended = false, colors256 = false, transparency = true;
        bool priorityPerCharacter = false, specialPriority = false;
        uint8_t over = 0; // outside the map: 0 it repeats, 1 nothing, 2 nothing outside the first 512x512
        uint8_t pageShiftH = 0, pageShiftV = 0, priority = 0, access = 0xFF;
        uint32_t colorOffset = 0, moreNumber = 0, morePalette = 0;
    } floor;

    bool backdrops = false; // the rotation screen's map may show as a picture drawn again more finely (backdrop.h)
    // A fog over the 3D models, by their distance (Motion's pictures only), instead of the game's own colour
    // calculation on them: from fogStart to fogEnd (0: none), of the colour of the rotation screen's horizon
    float fogStart = 0, fogEnd = 0, fogDensity = 2; // (density: how soon it is thick)
    float fogWhole = 0, fogMost = 1; // where it is at its thickest (0: at fogEnd), and how thick that is
    // Mist: banks of it lying on the ground in the distance, a volume the eye looks through (Motion's pictures only)
    struct Mist {
        float start = 0, density = 0, height = 0;   // from how far, how dense (0: none), how high its banks rise
        std::vector<std::array<float, 3>> ground;   // places on the ground, in the world (y grows downwards)
        // Clouds that hang in the air, volumes too: where their middle is, half their length along the ground (x, z), how
        // high they rise from the middle, how deep they are
        std::vector<std::array<float, 7>> clouds;
        float snow = 0; // how thick snow falls (0: none, 1: as much as there can be)
        float camera[12] = {}, focal = 0, center[2] = {}, time = 0; // from Motion: who looks, and when (seconds)
    } mist;

    // How the VDP2 reads the sprite framebuffer
    bool levelDepth = false; // the 3D models' faces hide each other point by point, whatever the order (Motion's pictures only)
    bool smooth = false; // shaded in 8 bits a channel, and textures filtered (filter.h)
    uint32_t spriteType = 0;
    bool spriteMixed = false, spriteWindowUsed = false, spriteWindowEnabled = false, spriteWindowInverted = false;
    bool spritesEnabled = true;
    uint32_t spriteColorOffset = 0;
    uint8_t spritePriorities[8] = {};
    bool shadow[7] = {}; // which layers take sprite shadows: sprites (unused), RBG0, NBG0..3, back
    // Colour calculation (see ColorCalc in regs.h)
    uint32_t calcLine = 0; // a bit a layer: it mixes with the line colour screen, not with the layer behind
    uint32_t calcEnable = 0; // a bit a layer, in the order of colorOffset
    bool calcAdd = false, calcRatioOfSecond = false;
    uint8_t calcRatio[7] = {}, calcSpriteRatio[8] = {}, calcSpriteCondition = 0, calcSpritePriority = 0;
    int16_t colorOffset[7][3] = {}; // added to the colour (0..255 a channel) of the layer shown: sprites, RBG0, NBG0..3, back
};

struct Frame : FrameView {
    // VDP1
    std::vector<Vdp1Event> events;
    std::vector<Quad> quads;
    std::vector<std::vector<uint8_t>> vram; // 512 KiB each
    // The game puts an effect it drew with the VDP1 (and read back) in NBG1: that layer's picture is the one the
    // Effect events drew
    bool effect = false;
};

} // namespace satrecomp::video
