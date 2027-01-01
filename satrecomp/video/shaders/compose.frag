#version 450
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of satrecomp: https://github.com/tmcleroy/satrecomp
// The picture: what the VDP2 makes of the sprite framebuffer and its own layers. For every pixel the layer
// with the highest priority that has something there shows (between equals: sprites, RBG0, NBG0..NBG3); where
// none has, the back screen. Sprite shadows darken what is below them.
layout(location = 0) in vec2 uv;

layout(set = 2, binding = 0) uniform usampler2D sprites; // the VDP1 framebuffer on display
layout(set = 2, binding = 1) uniform sampler2D colors;   // colour RAM, 2048 colours in a row
layout(set = 2, binding = 2) uniform sampler2D rbg0;     // layers: colour, priority in alpha (0: nothing)
layout(set = 2, binding = 3) uniform sampler2D nbg0;
layout(set = 2, binding = 4) uniform sampler2D nbg1;
layout(set = 2, binding = 5) uniform sampler2D nbg2;
layout(set = 2, binding = 6) uniform sampler2D nbg3;
layout(set = 2, binding = 7) uniform sampler2D window;   // where the sprite layer is cut out
layout(set = 2, binding = 8) uniform sampler2D back;     // per row: back screen colour; alpha 0: display off; second column: the line colour screen
layout(set = 2, binding = 9) uniform usampler2D vram2;   // VDP2 video memory, 1024 bytes a row
layout(set = 2, binding = 10) uniform sampler2D floorLines; // the rotation screen, per line: [0] where its first
                                                            // and last dots look in the map, [1].x what the line is

layout(set = 2, binding = 11) uniform sampler2D effect; // what NBG1 shows, drawn at this resolution (misc.w)

layout(set = 2, binding = 12) uniform sampler2D effectNear; // 1 / the distance from which something hides the effect
layout(set = 2, binding = 13) uniform sampler2D spritesNear; // 1 / the distance of the sprites on display

layout(set = 2, binding = 14) uniform sampler2D over; // what is translucent over the sprites (gpu.h)
layout(set = 2, binding = 15) uniform sampler2D veil;

layout(set = 3, binding = 0, std140) uniform FragmentUniforms {
    vec4 size;      // xy: the VDP2 picture's size; zw: the sprite target's size
    ivec4 sprite;   // sprite type, mixed RGB/palette, flags (1 window used, 2 enabled, 4 inverted, 8 sprites on), colour offset
    ivec4 priLow;   // the sprite priority registers
    ivec4 priHigh;
    ivec4 misc;     // x: which layers take sprite shadows (bit 1 RBG0 .. bit 5 NBG3, bit 6 back); y: samples a side;
                    // z: columns at each side of the picture that show black (widescreen, in a scene without)
    vec4 colorOffset[7]; // added to the colour of the layer shown (sprites, RBG0, NBG0..3, back), for fades
    ivec4 floorSize;     // the rotation screen: lines of a field, dots a line, flags, priority
    ivec4 floorMore;     // its colour offset, the extra bits of its character numbers and palettes, memory access
    uvec4 floorPlanes[4]; // the addresses of the 4x4 planes of its map
    ivec4 calc;           // colour calculation: a bit a layer, flags (1 add, 2 the ratio is the second layer's), which
                          // sprite pixels take part (priority <=, ==, >=; 3: the colour's bit 15), that priority
    ivec4 calcRatio[2];   // per layer, 0..31
    ivec4 calcSpriteRatio[2];
    vec4 fog;          // over the 3D models: its colour, the distance where it is whole (0: none)
    vec4 fogMore;      // x: where it starts; y: how dense; z: where it is at its thickest; w: how thick then
    ivec4 backdrop;    // a picture (in effect) instead of the rotation screen's map: rows from, to; dots across; mirrored
    vec4 backdropGain; // times this; w: is there one
    vec4 mist;         // banks lying on the ground far away: from where, how dense (0: none), how high, seconds
    vec4 mistEye;      // the eye; w: how many pixels one unit is at a distance of one
    vec4 mistAcross;   // the camera's directions in the world; w: the pixel it looks at
    vec4 mistDown;
    vec4 mistAhead;
    vec4 mistGround[8]; // the height of the ground (it grows downwards) at 32 distances up to the fog's end
    vec4 cloud[16];     // two for each cloud: its middle, how high (0: none); half its length along x and z, how deep
};

layout(location = 0) out vec4 out_color;

// How each of the 16 sprite data formats packs colour and priority: colour bits, priority shift, priority
// bits, and whether bit 15 is the shadow / window bit
const ivec4 kFormats[16] = ivec4[16](
    ivec4(11, 14, 2, 0), ivec4(11, 13, 3, 0), ivec4(11, 14, 1, 1), ivec4(11, 13, 2, 1),
    ivec4(10, 13, 2, 1), ivec4(11, 12, 3, 1), ivec4(10, 12, 3, 1), ivec4(9, 12, 3, 1),
    ivec4(7, 7, 1, 0),   ivec4(6, 7, 1, 0),   ivec4(6, 6, 2, 0),   ivec4(6, 0, 0, 0),
    ivec4(8, 7, 1, 0),   ivec4(8, 7, 1, 0),   ivec4(8, 6, 2, 0),   ivec4(8, 0, 0, 0));

// ... and the number of the colour calculation ratio: lowest bit, bits
const ivec2 kRatioBits[16] = ivec2[16](
    ivec2(11, 3), ivec2(11, 2), ivec2(11, 3), ivec2(11, 2), ivec2(10, 3), ivec2(11, 1), ivec2(10, 2), ivec2(9, 3),
    ivec2(0, 0),  ivec2(6, 1),  ivec2(0, 0),  ivec2(6, 2),  ivec2(0, 0),  ivec2(6, 1),  ivec2(0, 0),  ivec2(6, 2));

int spritePriority(int index) {
    return index < 4 ? priLow[index] : priHigh[index - 4];
}

uint vram2Byte(uint address) {
    return texelFetch(vram2, ivec2(int(address & 1023u), int((address >> 10) & 511u)), 0).r;
}

// One dot of the rotation screen's map
vec4 floorDot(ivec2 m) {
    int flags = floorSize.z;
    uint fourCell = uint(flags & 1);
    bool twoWord = (flags & 2) != 0, extended = (flags & 4) != 0, wide = (flags & 8) != 0;
    int over = (flags >> 8) & 3;
    int pageShiftH = (flags >> 12) & 1, pageShiftV = (flags >> 13) & 1;
    if (over != 0) {
        // (outside the map there is nothing)
        ivec2 size = over == 2 ? ivec2(512) : ivec2(2048 << pageShiftH, 2048 << pageShiftV);
        if (m.x < 0 || m.y < 0 || m.x >= size.x || m.y >= size.y) {
            return vec4(0.0);
        }
    }
    uint x = uint(m.x), y = uint(m.y);
    uint plane = ((x >> (9 + pageShiftH)) & 3u) + (((y >> (9 + pageShiftV)) & 3u) << 2);
    uint planeAddress = floorPlanes[plane >> 2][plane & 3u];
    uint page = (((x >> 9) & 1u) & uint(pageShiftH)) + ((((y >> 9) & 1u) & uint(pageShiftV)) << 1);
    uint charIndex = (((x >> 3) & 63u) >> fourCell) + ((((y >> 3) & 63u) >> fourCell) << (6u - fourCell));
    uint pageShift = (fourCell != 0u ? 11u : 13u) + (twoWord ? 1u : 0u);
    uint pageAddress = planeAddress + (page << pageShift);
    uint access = uint(floorMore.w);

    // The pattern name: which character, its palette and flips
    uint number = 0u, palette = 0u;
    bool flipH = false, flipV = false, special = false;
    if (twoWord) {
        uint address = pageAddress + charIndex * 4u;
        if ((access & (1u << ((address >> 17) & 3u))) != 0u) {
            uint hi = (vram2Byte(address) << 8) | vram2Byte(address + 1u), lo = (vram2Byte(address + 2u) << 8) | vram2Byte(address + 3u);
            number = lo & 0x7FFFu;
            palette = hi & 0x7Fu;
            special = (hi & 0x2000u) != 0u;
            flipH = (hi & 0x4000u) != 0u;
            flipV = (hi & 0x8000u) != 0u;
        }
    } else {
        uint address = pageAddress + charIndex * 2u;
        if ((access & (1u << ((address >> 17) & 3u))) != 0u) {
            uint word = (vram2Byte(address) << 8) | vram2Byte(address + 1u);
            uint more = uint(floorMore.y);
            uint numberBits = extended ? 12u : 10u;
            uint moreStart = 2u * fourCell + (extended ? 2u : 0u);
            number = (word & ((1u << numberBits) - 1u)) << (2u * fourCell);
            number |= ((more & 0x1Fu) >> moreStart) << (10u + moreStart);
            if (fourCell != 0u) {
                number |= more & 3u;
            }
            number &= 0x7FFFu;
            palette = wide ? ((word >> 12) & 7u) << 4 : (((word >> 12) & 0xFu) | uint(floorMore.z));
            palette &= 0x7Fu;
            special = (flags & 64) != 0;
            flipH = !extended && (word & 0x400u) != 0u;
            flipV = !extended && (word & 0x800u) != 0u;
        }
    }
    uint cell = ((x >> 3) & fourCell) + (((y >> 3) & fourCell) << 1);
    uint dotX = x & 7u, dotY = y & 7u;
    if (flipH) {
        dotX ^= 7u;
        cell ^= fourCell;
    }
    if (flipV) {
        dotY ^= 7u;
        cell ^= fourCell << 1;
    }
    uint row = ((number + (wide ? cell << 1 : cell)) << 5) + dotY * (wide ? 8u : 4u);
    uint dot = 0u;
    if ((access & (16u << ((row >> 17) & 3u))) != 0u) {
        dot = wide ? vram2Byte(row + dotX) : (vram2Byte(row + (dotX >> 1)) >> ((~dotX & 1u) * 4u)) & 0xFu;
    }
    if (dot == 0u && (flags & 16) != 0) {
        return vec4(0.0);
    }
    uint index = uint(floorMore.x) + (wide ? (((palette << 4) & 0x700u) | dot) : ((palette << 4) | dot));
    int priority = floorSize.w;
    if ((flags & 32) != 0) {
        priority = (priority & ~1) | (special ? 1 : 0);
    }
    return vec4(texelFetch(colors, ivec2(int(index & 2047u), 0), 0).rgb, float(priority) / 255.0);
}

// The rotation screen at `at`, read from its map in video memory: a plane seen in perspective, each line of
// the screen a straight line across the map. Lines are given for the original's resolution; between two of
// them the positions are taken in between, so the plane is drawn as finely as the picture is. Returns the
// colour, and the priority in alpha (0: nothing); negative alpha: this line is in the layer's image instead.
vec4 floorMap(vec2 where);
vec4 floorLayer(vec2 at) {
    int lines = floorSize.x;
    float line = at.y * float(lines) - 0.5;
    int l0 = clamp(int(floor(line)), 0, lines - 1), l1 = min(l0 + 1, lines - 1);
    float kind0 = texelFetch(floorLines, ivec2(1, l0), 0).x, kind1 = texelFetch(floorLines, ivec2(1, l1), 0).x;
    int nearest = clamp(int(floor(at.y * float(lines))), 0, lines - 1);
    float kind = texelFetch(floorLines, ivec2(1, nearest), 0).x;
    if (kind > 1.5) {
        return vec4(0.0, 0.0, 0.0, -1.0);
    }
    if (kind < 0.5) {
        return vec4(0.0);
    }
    vec4 ends;
    if (kind0 > 0.5 && kind0 < 1.5 && kind1 > 0.5 && kind1 < 1.5) {
        ends = mix(texelFetch(floorLines, ivec2(0, l0), 0), texelFetch(floorLines, ivec2(0, l1), 0), clamp(line - float(l0), 0.0, 1.0));
    } else {
        ends = texelFetch(floorLines, ivec2(0, nearest), 0);
    }
    float dots = float(floorSize.y);
    vec2 where = mix(ends.xy, ends.zw, (at.x * dots - 0.5) / max(dots - 1.0, 1.0));
    vec4 here = floorMap(where);
    if (backdropGain.w > 0.0 && here.a > 0.0) {
        float row = mod(where.y, 1024.0);
        if (backdrop.w != 0 && row >= 512.0) {
            row = 1024.0 - row;
        }
        vec2 rows = vec2(backdrop.xy);
        // (beyond its first and last rows the map is of one colour: over two dots to it)
        float part = min(rows.x > 0.0 ? clamp((row - rows.x) * 0.5, 0.0, 1.0) : 1.0,
                         backdrop.w == 0 && rows.y < 1024.0 ? clamp((rows.y - row) * 0.5, 0.0, 1.0) : 1.0);
        if (part > 0.0) {
            vec3 finer = textureLod(effect, vec2(where.x / float(backdrop.z), (row - rows.x) / (rows.y - rows.x)), 0.0).rgb;
            here.rgb = mix(here.rgb, min(finer * backdropGain.rgb, vec3(1.0)), part);
        }
    }
    return here;
}
vec4 floorMap(vec2 where) {
    if (calcRatio[1].w < 2) {
        return floorDot(ivec2(floor(where)));
    }
    // (a picture seen from near: soft from one dot to the next; the priority is that of the nearest dot)
    ivec2 a = ivec2(floor(where - 0.5));
    vec2 f = where - 0.5 - vec2(a);
    vec4 sum = vec4(0.0), here = vec4(0.0);
    ivec2 nearest = ivec2(floor(where)) - a;
    for (int i = 0; i < 4; i++) {
        ivec2 o = ivec2(i & 1, i >> 1);
        vec4 one = floorDot(a + o);
        here = o == nearest ? one : here;
        sum += one.a > 0.0 ? vec4(one.rgb, 1.0) * (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y) : vec4(0.0);
    }
    return here.a > 0.0 && sum.a > 0.0 ? vec4(sum.rgb / sum.a, here.a) : here;
}


// A layer at `at`, its slanted edges cut (Scale2x), then soft over half a dot. Colours mix, priorities do not: the
// edge of what the layer shows stays an edge, and the priority is that of the dot which weighs most
bool same(vec4 a, vec4 b) {
    return a == b || (a.a == 0.0 && b.a == 0.0);
}
vec4 half2(vec4 d[9], ivec2 q) { // the part q of the 3x3 dots d, in the image twice as large (0..5)
    ivec2 c = clamp(q >> 1, ivec2(0), ivec2(2)), s = (q & 1) * 2 - 1;
    vec4 here = d[c.y * 3 + c.x];
    int x = c.x + s.x, y = c.y + s.y, bx = c.x - s.x, by = c.y - s.y;
    if (x < 0 || x > 2 || y < 0 || y > 2) {
        return here;
    }
    vec4 side = d[c.y * 3 + x], over = d[y * 3 + c.x];
    if (!same(side, over) || same(side, here)) {
        return here;
    }
    bool apart = (bx < 0 || bx > 2 || !same(d[c.y * 3 + bx], over)) && (by < 0 || by > 2 || !same(d[by * 3 + c.x], side));
    return apart ? side : here;
}
vec4 dotOf(sampler2D layer, int which, vec2 at, ivec2 cell) {
    if ((sprite.z & (256 << which)) != 0) { // (nothing anywhere in it)
        return vec4(0.0);
    }
    vec4 here = texelFetch(layer, cell, 0);
    if (calcRatio[1].w == 0) {
        return here;
    }
    ivec2 last = ivec2(size.xy) - 1;
    vec4 d[9];
    bool plain = true;
    for (int i = 0; i < 9; i++) {
        d[i] = texelFetch(layer, clamp(cell + ivec2(i % 3, i / 3) - 1, ivec2(0), last), 0);
        plain = plain && same(d[i], here);
    }
    if (plain) {
        return here;
    }
    vec2 where = (at * size.xy - vec2(cell) + 1.0) * 2.0 - 0.5;
    ivec2 a = ivec2(floor(where));
    vec2 f = clamp((where - vec2(a) - 0.5) * 2.0 + 0.5, 0.0, 1.0);
    vec3 sum = vec3(0.0);
    float shown = 0.0, most = 0.0, priority = 0.0;
    for (int i = 0; i < 4; i++) {
        ivec2 o = ivec2(i & 1, i >> 1);
        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
        vec4 seen = half2(d, a + o);
        if (seen.a > 0.0) {
            sum += seen.rgb * w;
            shown += w;
            if (w > most) {
                most = w;
                priority = seen.a;
            }
        }
    }
    return shown < 0.5 ? vec4(0.0) : vec4(sum / shown, priority);
}

// What is translucent, with nothing behind it
vec4 alone(vec4 seen) {
    bool some = seen.a < 0.002 || (seen.a < 0.999 && seen.r + seen.g + seen.b > 0.0);
    return some ? vec4(min(seen.rgb / (1.0 - seen.a), vec3(1.0)), 0.0) : vec4(0.0, 0.0, 0.0, 1.0);
}

float hash3(uint n) {
    n *= 1597334673u;
    n ^= n >> 15;
    return float((n * 2246822519u) >> 8) / 16777215.0;
}
float noise3(vec3 p) {
    vec3 f = fract(p);
    f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    // (the eight corners: each of the two places along an axis multiplied once, products of whole numbers cost)
    const uvec3 kBy = uvec3(1597334673u, 3812015801u, 2798796415u);
    uvec3 a = uvec3(ivec3(floor(p))) * kBy, b = a + kBy;
    return mix(mix(mix(hash3(a.x ^ a.y ^ a.z), hash3(b.x ^ a.y ^ a.z), f.x), mix(hash3(a.x ^ b.y ^ a.z), hash3(b.x ^ b.y ^ a.z), f.x), f.y),
               mix(mix(hash3(a.x ^ a.y ^ b.z), hash3(b.x ^ a.y ^ b.z), f.x), mix(hash3(a.x ^ b.y ^ b.z), hash3(b.x ^ b.y ^ b.z), f.x), f.y), f.z);
}
float groundAt(float z) {
    float at = clamp(z / fog.w, 0.0, 1.0) * 31.0;
    int i = min(int(at), 30);
    return mix(mistGround[i >> 2][i & 3], mistGround[(i + 1) >> 2][(i + 1) & 3], at - float(i));
}
// What is behind the mist at each of a pixel's samples: how far (0: the mist is not over it), and the mist there: how lit it
// is, how much it hides. Worked out together, along one line of sight: the noise is what costs, by far the most of the picture
const int kMost = 16;
float depthOf[kMost];
vec2 mistOf[kMost];
void mistTo(vec2 pixelAt, int count) {
    vec3 way = mistAhead.xyz + mistAcross.xyz * ((pixelAt.x - mistAcross.w) / mistEye.w) + mistDown.xyz * ((pixelAt.y - mistDown.w) / mistEye.w);
    float clear[kMost], lit[kMost], seen[kMost];
    float along = length(way), end = 0.0;
    for (int k = 0; k < count; k++) {
        clear[k] = 1.0;
        lit[k] = seen[k] = 0.0;
        end = max(end, min(depthOf[k], fog.w));
    }
    const int kSteps = 28;
    // (steps that grow with the distance, always at the same places: nothing swims when what is behind moves)
    float grow = pow(fog.w / mist.x, 1.0 / float(kSteps)), z = mist.x, most = 1.0;
    for (int i = 0; i < kSteps && z < end && most > 0.02; i++) {
        float next = z * grow, middle = sqrt(z * next);
        vec3 p = mistEye.xyz + way * middle;
        float up = groundAt(middle) - p.y;
        // (it thins over more height the farther it is, so as much of the screen, and is less dense there)
        float tall = mist.z + middle * 0.16;
        // (where even its thickest would hide less than three parts in ten thousand, no need to know how thick)
        if (up < tall * 3.0 && exp(max(up, 0.0) / tall * -1.882) * mist.y / (1.0 + middle / 1800.0) * smoothstep(mist.x, mist.x * 2.6, middle) * along * (next - z) > 0.0003) {
            vec3 q = p + vec3(mist.w * 38.0, 0.0, mist.w * 22.0);
            // (flat and diffuse: large soft waves only, and thinner little by little with the height, so that no edge
            // shows: a crest would look like a cloud)
            float n = noise3(q * vec3(0.0009, 0.0007, 0.0009)) * 0.75 + noise3(q * vec3(0.0024, 0.0016, 0.0024) + 7.3) * 0.25;
            float high = max(up, 0.0) / (tall * (0.35 + 0.5 * n));
            float body = exp(-high * 1.6) * smoothstep(3.0, 1.5, up / tall) * (0.3 + 0.7 * smoothstep(0.2, 0.8, n));
            float dense = body * mist.y / (1.0 + middle / 1800.0) * smoothstep(mist.x, mist.x * 2.6, middle) * along;
            float light = clamp(0.45 + 0.25 * up / tall + (n - 0.5) * 0.3, 0.0, 1.0);
            most = 0.0;
            for (int k = 0; k < count; k++) {
                float last = min(depthOf[k], fog.w);
                if (z < last && clear[k] > 0.02) {
                    float amount = 1.0 - exp(-dense * (min(next, last) - z));
                    lit[k] += clear[k] * amount * light;
                    seen[k] += clear[k] * amount;
                    clear[k] *= 1.0 - amount;
                    most = max(most, clear[k]);
                }
            }
        }
        z = next;
    }
    for (int k = 0; k < count; k++) {
        mistOf[k] = vec2(seen[k] > 0.0 ? lit[k] / seen[k] : 0.0, 1.0 - clear[k]);
    }
}

// How dense a cloud is at p, given in its own size (a ball of radius 1): heaps of round puffs, flatter below, thin at the edge
float cloudBody(vec3 p, vec3 q) {
    float r = dot(p, p) + 0.9 * max(p.y, 0.0) * max(p.y, 0.0);
    float n = noise3(q * 0.022) * 0.55 + noise3(q * 0.05 + 3.7) * 0.3 + noise3(q * 0.11 + 9.1) * 0.15;
    return smoothstep(0.0, 0.55, 1.0 - r + (n - 0.62) * 1.5);
}
// The cloud `i` between the eye and something `depth` away: how lit it is, how much it hides
vec2 cloudTo(int i, vec3 way, float depth) {
    vec4 c = cloud[i * 2], s = cloud[i * 2 + 1];
    float wide = length(s.xy);
    vec3 a = vec3(s.x, 0.0, s.y) / (wide * wide), b = vec3(-s.y, 0.0, s.x) / (wide * s.z);
    vec3 from = mistEye.xyz - c.xyz;
    vec3 o = vec3(dot(from, a), from.y / c.w, dot(from, b)), d = vec3(dot(way, a), way.y / c.w, dot(way, b));
    // (where the line of sight goes through the ball of radius 1.25)
    float dd = dot(d, d), od = dot(o, d), w = od * od - dd * (dot(o, o) - 1.5625);
    if (w <= 0.0) {
        return vec2(0.0);
    }
    w = sqrt(w);
    float near = max((-od - w) / dd, 6.0), far = min((-od + w) / dd, depth);
    if (far <= near) {
        return vec2(0.0);
    }
    const int kSteps = 22;
    float part = (far - near) / float(kSteps), along = part * length(way), clear = 1.0, lit = 0.0, seen = 0.0;
    vec3 wind = vec3(mist.w * 3.0, mist.w * 0.7, mist.w * 2.0) + float(i) * 37.0;
    for (int k = 0; k < kSteps && clear > 0.02; k++) {
        float z = near + part * (float(k) + 0.5);
        vec3 p = o + d * z, q = mistEye.xyz + way * z + wind;
        float body = cloudBody(p, q);
        if (body > 0.002) {
            // (the light comes from above, a little from one side: less of it where there is cloud on its way)
            float over = cloudBody(p + vec3(0.12, -0.38, 0.1), q + vec3(0.12 * wide, -0.38 * c.w, 0.1 * s.z));
            float amount = 1.0 - exp(-body * 0.02 * along);
            lit += clear * amount * clamp(1.0 - 0.75 * over - 0.2 * p.y, 0.0, 1.0);
            seen += clear * amount;
            clear *= 1.0 - amount;
        }
    }
    return vec2(seen > 0.0 ? lit / seen : 0.0, 1.0 - clear);
}

vec3 shown(vec3 color, int layer, int row);
// All the clouds before something `depth` away: their colour, and how much still shows of what is behind
vec4 cloudsTo(vec2 pixelAt, float depth, int row) {
    vec3 way = mistAhead.xyz + mistAcross.xyz * ((pixelAt.x - mistAcross.w) / mistEye.w) + mistDown.xyz * ((pixelAt.y - mistDown.w) / mistEye.w);
    vec3 light = clamp(shown(fog.rgb, 1, row) * 1.3 + 0.04, vec3(0.0), vec3(1.0)), dark = shown(fog.rgb, 1, row) * vec3(0.66, 0.72, 0.82);
    float clear = 1.0; // (they come sorted, the nearest first)
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 8 && cloud[i * 2].w > 0.0 && clear > 0.02; i++) {
        float away = dot(cloud[i * 2].xyz - mistEye.xyz, mistAhead.xyz);
        float there = smoothstep(2300.0, 1300.0, away); // (those far away are in the mist)
        if (there > 0.0) {
            vec2 one = cloudTo(i, way, depth);
            one.y *= there * 0.88;
            sum += clear * one.y * clamp(mix(dark, light, one.x) + colorOffset[1].rgb, 0.0, 1.0);
            clear *= 1.0 - one.y;
        }
    }
    return vec4(sum, clear);
}

// The colour of a layer that lies alone, as the picture shows it: mixed with the line colour screen where the game asks so
vec3 shown(vec3 color, int layer, int row) {
    if ((calc.x & (1 << layer)) != 0 && ((calc.y >> (8 + layer)) & 1) != 0) {
        vec3 line = texelFetch(back, ivec2(1, row), 0).rgb;
        if ((calc.y & 1) != 0) {
            return min(color + line, vec3(1.0));
        }
        int ratio = calcRatio[layer >> 2][layer & 3];
        return (color * float(31 - ratio) + line * float(ratio + 1)) / 32.0;
    }
    return color;
}

// One sample without the mist. `depth`: how far what it shows is, if the mist is over it (0: it is not); `late`: what is laid over
// it after the mist
vec3 pixel(vec2 at, out float depth, out vec4 late) {
    depth = 0.0;
    late = vec4(0.0, 0.0, 0.0, 1.0); // (what covers part of a pixel, over nothing: laid over the finished picture)
    ivec2 cell = clamp(ivec2(floor(at * size.xy)), ivec2(0), ivec2(size.xy) - 1);
    if (cell.x < misc.z || cell.x >= int(size.x) - misc.z) {
        return vec3(0.0);
    }
    vec4 backColor = texelFetch(back, ivec2(0, cell.y), 0);
    if (backColor.a < 0.5) {
        return backColor.rgb;
    }

    // The sprite layer's pixel
    uint word = texelFetch(sprites, clamp(ivec2(floor(at * size.zw)), ivec2(0), ivec2(size.zw) - 1), 0).r;
    int type = sprite.x;
    bool mixed = sprite.y != 0;
    bool windowUsed = (sprite.z & 1) != 0;
    vec3 spriteColor = vec3(0.0);
    int spriteRatio = 0;
    bool spriteMsb = (word & 0x8000u) != 0u;
    int priority = 0;
    int special = 0; // 0: nothing, 1: a pixel, 2: a shadow
    bool shadowBit = false;
    bool cut = texelFetch(window, cell, 0).r > 0.5;
    bool rgb = mixed && (word & 0x8000u) != 0u;
    bool rgbNothing = rgb && (type >= 8 ? (word & 0xFFu) == 0u : (type >= 2 && windowUsed && (word & 0x7FFFu) == 0u));
    if (cut || rgbNothing) {
    } else if (rgb) {
        spriteColor = vec3(word & 31u, (word >> 5) & 31u, (word >> 10) & 31u) / 31.0;
        // (5 bits to 8 as the hardware does: the 5 bits shifted up, not stretched)
        spriteColor = floor(spriteColor * 31.0 + 0.5) * 8.0 / 255.0;
        priority = priLow.x;
        special = 1;
    } else {
        ivec4 format = kFormats[type & 15];
        uint colorData = word & ((1u << uint(format.x)) - 1u);
        int priorityIndex = int((word >> uint(format.y)) & ((1u << uint(format.z)) - 1u));
        shadowBit = format.w != 0 && (word & 0x8000u) != 0u;
        special = (word & 0x7FFFu) == 0u ? 0 : (colorData == (1u << uint(format.x)) - 2u ? 2 : 1);
        if (windowUsed && (sprite.z & 2) != 0 && shadowBit != ((sprite.z & 4) != 0)) {
            shadowBit = true;
            special = 0;
        } else {
            vec4 entry = texelFetch(colors, ivec2(int((uint(sprite.w) + colorData) & 2047u), 0), 0);
            spriteColor = entry.rgb;
            spriteMsb = entry.a > 0.5;
            spriteRatio = int((word >> uint(kRatioBits[type & 15].x)) & ((1u << uint(kRatioBits[type & 15].y)) - 1u));
            priority = (special == 0 && !shadowBit) ? 0 : spritePriority(priorityIndex);
        }
    }

    vec4 above = vec4(0.0, 0.0, 0.0, 1.0); // (a mesh over nothing: laid over the picture at the end)
    if (!cut) {
        ivec2 overAt = clamp(ivec2(floor(at * size.zw)), ivec2(0), ivec2(size.zw) - 1);
        vec4 one = texelFetch(over, overAt, 0), other = texelFetch(veil, overAt, 0); // (the pixels of a mesh, the others)
        one.a = 1.0 - one.a; // (from here on: how much still shows)
        other.a = 1.0 - other.a;
        if (one.a < 0.999 || other.a < 0.999) {
            if (rgb && special == 1) {
                spriteColor = 0.5 * (spriteColor * (one.a + other.a) + one.rgb + other.rgb);
            } else if (special == 1 && one.a + other.a < 0.004) {
                spriteColor = 0.5 * (one.rgb + other.rgb); // a colour of a palette, smoothed (quad.frag)
            } else if (misc.x < 0 && special == 0 && one == other) {
                late = one; // (wire netting, spray: as thin over the sky as over the ground)
            } else {
                // (over nothing, or over a colour of a palette, the VDP1 draws it as it is; a shadow does nothing)
                one = alone(one);
                other = alone(other);
                if (one.a + other.a == 0.0) {
                    spriteColor = 0.5 * (one.rgb + other.rgb);
                    priority = priLow.x;
                    special = 1;
                    shadowBit = false;
                } else {
                    above = 0.5 * (one + other);
                }
            }
        }
    }

    // The layer on top
    int top = 6;
    int topPriority = 0;
    vec3 color = backColor.rgb;
    int second = 6; // the layer behind it
    int secondPriority = 0;
    vec3 behind = backColor.rgb;
    if ((sprite.z & 8) != 0 && special == 1) {
        if (priority > 0) {
            top = 0;
            color = spriteColor;
        }
        topPriority = priority;
    }
    vec4 layer;
    int layerPriority;
    // (under a sprite which hides it and lets nothing through, it is not looked at)
    float nearness = fog.w > 0.0 && top == 0 ? texelFetch(spritesNear, clamp(ivec2(floor(at * size.zw)), ivec2(0), ivec2(size.zw) - 1), 0).r : 0.0;
    bool through = nearness > 0.0 ? 1.0 / nearness > 0.25 * min(fog.w, fogMore.z) : (calc.x & 1) != 0;
    if (top == 0 && priority > (floorSize.w | 1) && !through) {
        layer = vec4(0.0);
    } else {
        layer = floorLayer(at);
        if (layer.a < 0.0) {
            layer = texelFetch(rbg0, cell, 0);
        }
    }
    layerPriority = int(layer.a * 255.0 + 0.5);
    if (layerPriority > topPriority) {
        second = top; secondPriority = topPriority; behind = color;
        top = 1; topPriority = layerPriority; color = layer.rgb;
    } else if (layerPriority > secondPriority) { second = 1; secondPriority = layerPriority; behind = layer.rgb; }
    layer = dotOf(nbg0, 0, at, cell);
    layerPriority = int(layer.a * 255.0 + 0.5);
    if (layerPriority > topPriority) {
        second = top; secondPriority = topPriority; behind = color;
        top = 2; topPriority = layerPriority; color = layer.rgb;
    } else if (layerPriority > secondPriority) { second = 2; secondPriority = layerPriority; behind = layer.rgb; }
    if (misc.w > 0) {
        ivec2 effectAt = clamp(ivec2(floor(at * size.zw)), ivec2(0), ivec2(size.zw) - 1);
        vec4 dot = texelFetch(effect, effectAt, 0);
        layer = dot.a > 0.0 ? vec4(dot.rgb, float(misc.w) / 255.0) : vec4(0.0);
        float limit = texelFetch(effectNear, effectAt, 0).r;
        if (limit > 0.0) { // (it fades over the last fifth, so that nothing cuts it in a straight line)
            layer.rgb *= 1.0 - smoothstep(1.0, 1.25, texelFetch(spritesNear, effectAt, 0).r / limit);
        }
    } else {
        layer = dotOf(nbg1, 1, at, cell);
    }
    layerPriority = int(layer.a * 255.0 + 0.5);
    if (layerPriority > topPriority) {
        second = top; secondPriority = topPriority; behind = color;
        top = 3; topPriority = layerPriority; color = layer.rgb;
    } else if (layerPriority > secondPriority) { second = 3; secondPriority = layerPriority; behind = layer.rgb; }
    layer = dotOf(nbg2, 2, at, cell);
    layerPriority = int(layer.a * 255.0 + 0.5);
    if (layerPriority > topPriority) {
        second = top; secondPriority = topPriority; behind = color;
        top = 4; topPriority = layerPriority; color = layer.rgb;
    } else if (layerPriority > secondPriority) { second = 4; secondPriority = layerPriority; behind = layer.rgb; }
    layer = dotOf(nbg3, 3, at, cell);
    layerPriority = int(layer.a * 255.0 + 0.5);
    if (layerPriority > topPriority) {
        second = top; secondPriority = topPriority; behind = color;
        top = 5; topPriority = layerPriority; color = layer.rgb;
    } else if (layerPriority > secondPriority) { second = 5; secondPriority = layerPriority; behind = layer.rgb; }

    // The fog: over the models by their distance; at its very end they give way to what is behind them, so that
    // nothing is seen to appear
    nearness = top == 0 ? nearness : 0.0;
    float gone = 0.0;
    if (nearness > 0.0) {
        float far = clamp((1.0 / nearness - fogMore.x) / (fogMore.z - fogMore.x), 0.0, 1.0);
        // (as mist: slow at first, so that no line shows where it starts, then soon thick)
        float thick = (1.0 - exp(-fogMore.y * pow(min(far / 0.8, 1.0), 1.3))) / (1.0 - exp(-fogMore.y));
        color = mix(color, shown(fog.rgb, 1, cell.y), thick * fogMore.w);
        gone = fogMore.z < fog.w ? smoothstep(0.7, 1.0, 1.0 / (nearness * fog.w)) : smoothstep(0.3, 0.95, far);
    } else if ((calc.x & (1 << top)) != 0) {
        bool applies = top != 0 || (calc.z == 0 ? topPriority <= calc.w : calc.z == 1 ? topPriority == calc.w :
                                    calc.z == 2 ? topPriority >= calc.w : spriteMsb);
        if (applies) {
            if (((calc.y >> (8 + top)) & 1) != 0) {
                behind = texelFetch(back, ivec2(1, cell.y), 0).rgb; // the line colour screen comes between
            }
            if ((calc.y & 1) != 0) {
                color = min(color + behind, vec3(1.0));
            } else {
                int of = (calc.y & 2) != 0 ? second : top;
                int ratio = of == 0 ? calcSpriteRatio[spriteRatio >> 2][spriteRatio & 3] : calcRatio[of >> 2][of & 3];
                color = (color * float(31 - ratio) + behind * float(ratio + 1)) / 32.0;
            }
        }
    }

    // A shadow pixel of the sprite layer halves the brightness of the layer shown, if that layer takes shadows
    if (special == 2 || (!windowUsed && shadowBit)) {
        bool takes = top == 0 ? shadowBit : ((misc.x >> top) & 1) != 0;
        if (takes) {
            color = floor(color * 255.0 + 0.5) * 0.5 / 255.0;
            color = floor(color * 255.0) / 255.0;
        }
    }
    color = color * above.a + above.rgb;
    color = clamp(color + colorOffset[top].rgb, 0.0, 1.0);
    if (gone > 0.0) {
        color = mix(color, clamp(shown(behind, second, cell.y) + colorOffset[second].rgb, 0.0, 1.0), gone);
    }
    // The mist lies over the models and over the scenery behind them, not over what is flat on the screen
    if (mist.y > 0.0 && (nearness > 0.0 || top == 1)) {
        depth = nearness > 0.0 ? 1.0 / nearness : fog.w;
    }
    return color;
}

void main() {
    int n = clamp(misc.y, 1, 4), count = n * n;
    vec2 dx = dFdx(uv), dy = dFdy(uv);
    vec3 color[kMost];
    vec4 late[kMost];
    float nearest = 1e9, farthest = 0.0;
    for (int k = 0; k < count; k++) {
        vec2 offset = (vec2(float(k % n), float(k / n)) + 0.5) / float(n) - 0.5;
        color[k] = pixel(uv + dx * offset.x + dy * offset.y, depthOf[k], late[k]);
        if (depthOf[k] > 0.0) {
            nearest = min(nearest, depthOf[k]);
            farthest = max(farthest, depthOf[k]);
        }
    }
    if (farthest > 0.0) {
        vec2 pixelAt = uv * size.xy;
        int row = clamp(int(floor(pixelAt.y)), 0, int(size.y) - 1);
        mistTo(pixelAt, count);
        vec3 base = shown(fog.rgb, 1, row);
        // (the clouds: once where all is about as far, else for each sample)
        bool together = farthest < nearest * 1.03;
        vec4 over = cloud[0].w > 0.0 && together ? cloudsTo(pixelAt, 0.5 * (nearest + farthest), row) : vec4(0.0, 0.0, 0.0, 1.0);
        for (int k = 0; k < count; k++) {
            if (depthOf[k] > 0.0) {
                vec3 tint = clamp(mix(base * 0.9, min(base * 1.18, vec3(1.0)), mistOf[k].x) + colorOffset[1].rgb, 0.0, 1.0);
                color[k] = mix(color[k], tint, mistOf[k].y);
                if (cloud[0].w > 0.0) {
                    vec4 one = together ? over : cloudsTo(pixelAt, depthOf[k], row);
                    color[k] = color[k] * one.a + one.rgb;
                }
            }
        }
    }
    vec3 sum = vec3(0.0);
    for (int k = 0; k < count; k++) {
        sum += late[k].a < 0.999 ? color[k] * late[k].a + clamp(late[k].rgb + colorOffset[0].rgb * (1.0 - late[k].a), 0.0, 1.0) : color[k];
    }
    out_color = vec4(sum / float(count), 1.0);
}
