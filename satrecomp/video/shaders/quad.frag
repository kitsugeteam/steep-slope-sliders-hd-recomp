#version 450
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of satrecomp: https://github.com/tmcleroy/satrecomp
// A VDP1 quad's pixels. The target holds what the VDP1's framebuffer holds: a 16-bit value per pixel, an RGB
// colour (bit 15 set) or palette data with priority bits, 0 for nothing.
layout(location = 0) flat in vec4 v_ab;
layout(location = 1) flat in vec4 v_cd;
layout(location = 2) flat in vec4 v_clip;
layout(location = 3) flat in vec4 v_clipOut;
layout(location = 4) flat in uvec4 v_tex;
layout(location = 5) flat in uvec4 v_gouraud;
layout(location = 6) flat in vec4 v_nearness; // 1 / distance of the corners (frame.h)

layout(set = 2, binding = 0) uniform usampler2D vram; // VDP1 video memory, 1024 bytes a row
layout(set = 2, binding = 1) uniform sampler2D colors; // colour RAM, 2048 colours in a row

layout(set = 3, binding = 0, std140) uniform FragmentUniforms {
    vec4 scale; // x: target pixels per VDP1 pixel; y: smooth (2: dust has soft edges, filter.h); z: which bits of a sprite's word are its colour; w: where
                // the sprites' colours start in colour RAM
    vec4 taken; // what the VDP2 will take away from a sprite's colour (0..1 a channel): what is darker than that is black
};

layout(location = 7) flat in uvec4 v_old;
#ifdef EFFECT // an effect's picture: colours with how much they cover, smoothed, from one image to the next
layout(location = 0) out vec4 out_effect;
#else
layout(location = 0) out uint out_word;
layout(location = 1) out vec4 out_over; // what is translucent (gpu.h): blended where the quad is, set to nothing where not
layout(location = 2) out vec4 out_veil;
#endif
#ifdef EFFECT
layout(location = 1) out float out_nearness;
#else
layout(location = 3) out float out_nearness; // (only there for the pictures Motion makes)
#endif

#if !defined(FLAT) && !defined(EFFECT)
layout(depth_less) out float gl_FragDepth;
#endif

float cross2(vec2 a, vec2 b) {
    return a.x * b.y - a.y * b.x;
}

uint fetch8(uint address) {
    return texelFetch(vram, ivec2(int(address & 1023u), int((address >> 10) & 511u)), 0).r;
}
uint fetch16(uint address) {
    return (fetch8(address) << 8) | fetch8(address + 1u);
}

// Where p lies in the quad a, b, c, d: p = a + u (b - a) + v (d - a) + u v (a - b + c - d). The hardware
// steps v down the edges a-d and b-c and u along the line between. A quad in space that is not flat may be met twice by
// a line of sight: the nearest place in front of the camera counts (`far`: how far the corners are).
bool locate(vec2 p, vec2 a, vec2 b, vec2 c, vec2 d, vec4 far, bool space, out vec2 uv) {
    bool found = false;
    float best = 1e30;
    vec2 e = b - a, f = d - a, g = a - b + c - d, h = p - a;
    float k2 = cross2(g, f);
    float k1 = cross2(e, f) + cross2(h, g);
    float k0 = cross2(h, e);
    float w = k1 * k1 - 4.0 * k0 * k2;
    if (w < 0.0) {
        return false;
    }
    w = sqrt(w);
    float q = -0.5 * (k1 + (k1 < 0.0 ? -w : w));
    float roots[2] = float[2](k0 / q, q / k2);
    for (int i = 0; i < 2; i++) {
        float v = roots[i];
        if (!(v >= 0.0 && v <= 1.0)) {
            continue;
        }
        vec2 den = e + g * v, num = h - f * v;
        float u;
        if (abs(den.x) > abs(den.y)) {
            u = num.x / den.x;
        } else if (abs(den.y) > 1e-6) {
            u = num.y / den.y;
        } else {
            u = 0.5; // (a side of no length: any column)
            if (dot(num, num) > 0.5) {
                continue;
            }
        }
        if (u >= 0.0 && u <= 1.0) {
            if (!space) {
                uv = vec2(u, v);
                return true;
            }
            float away = mix(mix(far.x, far.y, u), mix(far.w, far.z, u), v);
            if (away >= 4.0 && away < best) {
                best = away;
                uv = vec2(u, v);
                found = true;
            }
        }
    }
    return found;
}

// Is p outside a quad in space by less than a pixel or so? Then it is moved to just inside.
bool beside(inout vec2 p) {
    vec3 corner[4] = vec3[4](vec3(v_ab.xy, v_nearness.x), vec3(v_ab.zw, v_nearness.y), vec3(v_cd.xy, v_nearness.z), vec3(v_cd.zw, v_nearness.w));
    vec3 edge[4];
    float low = 1e9, high = -1e9;
    for (int i = 0; i < 4; i++) {
        vec3 a = corner[i], b = corner[(i + 1) & 3];
        edge[i] = cross(a, b); // (the edge's line on the screen, wherever its ends are)
        float size = length(edge[i].xy);
        edge[i] = size > 1e-4 ? edge[i] / size : vec3(0.0);
        if (size > 1e-4) {
            float away = dot(edge[i], vec3(p, 1.0));
            low = min(low, away);
            high = max(high, away);
        }
    }
    const float kBeside = 0.6;
    float way = low > -kBeside ? 1.0 : high < kBeside ? -1.0 : 0.0; // (which side of its edges is inside)
    if (way == 0.0) {
        return false;
    }
    vec2 from = p;
    for (int i = 0; i < 4; i++) {
        float away = dot(edge[i], vec3(from, 1.0)) * way;
        p += edge[i].xy * way * max(0.02 - away, 0.0);
    }
    return true;
}

// Which of `count` texels shows at `along` (0..1) of `length` pixels. Shrinking, each pixel takes the texel
// under its centre; stretching, the first pixel shows the first texel and the last the last.
uint step_texel(float along, float length, uint count) {
    float n = float(count);
    float texel;
    if (length <= n - 1.0) {
        texel = floor(along * n);
    } else if (length <= 1.0) {
        texel = 0.0;
    } else {
        float pixel = along * length - 0.5;
        texel = floor((pixel * (n - 1.0) - 0.5) / (length - 1.0) + 0.5);
    }
    return uint(clamp(texel, 0.0, n - 1.0));
}

// Gouraud shading: the four corners' colours, spread over the quad, shift each channel up or down (from 16)
vec3 gouraud(vec2 uv, bool space) {
    vec3 ga = vec3(v_gouraud.x & 31u, (v_gouraud.x >> 5) & 31u, (v_gouraud.x >> 10) & 31u);
    vec3 gb = vec3(v_gouraud.y & 31u, (v_gouraud.y >> 5) & 31u, (v_gouraud.y >> 10) & 31u);
    vec3 gc = vec3(v_gouraud.z & 31u, (v_gouraud.z >> 5) & 31u, (v_gouraud.z >> 10) & 31u);
    vec3 gd = vec3(v_gouraud.w & 31u, (v_gouraud.w >> 5) & 31u, (v_gouraud.w >> 10) & 31u);
    vec2 at = uv;
    if (!space) { // (the corners' colours are those of the first and last pixel of the first and last line)
        vec2 span = abs(mix(v_ab.zw, v_cd.xy, uv.y) - mix(v_ab.xy, v_cd.zw, uv.y));
        vec2 count = vec2(max(max(span.x, span.y), 1.0), float(max(v_tex.y >> 18, 1u)));
        at = clamp((uv * count - 0.5) / max(count - 1.0, vec2(1.0)), 0.0, 1.0);
    }
    return mix(mix(ga, gb, at.x), mix(gd, gc, at.x), at.y);
}

// The colour a word of the framebuffer stands for: itself, or one of colour RAM
vec3 shownColor(uint word) {
    if ((word & 0x8000u) != 0u) {
        return vec3(word & 31u, (word >> 5) & 31u, (word >> 10) & 31u) * 8.0 / 255.0;
    }
    return texelFetch(colors, ivec2(int((uint(scale.w) + (word & uint(scale.z))) & 2047u), 0), 0).rgb;
}

// One texel, as colour and cover (both 0 where it is transparent)
vec4 texel(uint address, uint width, uint tx, uint ty, uint mode, uint bank) {
    uint index = tx + ty * width, color;
    bool transparent, endCode;
    uint kind = (mode >> 3) & 7u;
    if (kind <= 1u) {
        color = (fetch8(address + (index >> 1)) >> ((~tx & 1u) * 4u)) & 0xFu;
        endCode = color == 0xFu;
        transparent = color == 0u;
        color = kind == 0u ? color | (bank & 0xFFF0u) : fetch16(color * 2u + (bank << 3));
    } else if (kind <= 4u) {
        color = fetch8(address + index);
        endCode = color == 0xFFu;
        transparent = color == 0u;
        uint bits = kind == 2u ? 0x3Fu : kind == 3u ? 0x7Fu : 0xFFu;
        color = (color & bits) | (bank & (0xFFFFu ^ bits));
    } else {
        color = fetch16(address + index * 2u);
        endCode = color == 0x7FFFu;
        transparent = (color & 0x8000u) == 0u;
    }
    if ((endCode && (mode & 0x80u) == 0u) || (transparent && (mode & 0x40u) == 0u)) {
        return vec4(0.0);
    }
    if ((color & 0x8000u) == 0u) {
#ifdef EFFECT
        return vec4(0.0); // (colours of a palette: not in a picture the game puts in a layer of RGB)
#else
        return vec4(shownColor(color), 1.0);
#endif
    }
    return vec4(vec3(color & 31u, (color >> 5) & 31u, (color >> 10) & 31u) * 8.0 / 255.0, 1.0);
}
vec4 image(uint address, uint width, uint height, uint flags, uint mode, uint bank, vec2 uv) {
    if (width == 0u || height == 0u) {
        return vec4(0.0);
    }
    uv = vec2((flags & 2u) != 0u ? 1.0 - uv.x : uv.x, (flags & 4u) != 0u ? 1.0 - uv.y : uv.y);
    vec2 at = clamp(uv * vec2(width, height) - 0.5, vec2(0.0), vec2(width - 1u, height - 1u));
    uvec2 a = uvec2(at), b = min(a + 1u, uvec2(width - 1u, height - 1u));
    vec2 f = at - vec2(a);
    return mix(mix(texel(address, width, a.x, a.y, mode, bank), texel(address, width, b.x, a.y, mode, bank), f.x),
               mix(texel(address, width, a.x, b.y, mode, bank), texel(address, width, b.x, b.y, mode, bank), f.x), f.y);
}

#ifndef EFFECT
// (kept in the layers as how much it covers, and not as how much still shows: nothing is then 0 in all four channels, like
// in every other target. With 0, 0, 0, 1 for nothing, a Legion Go (Ryzen Z1 Extreme) went on showing what a quad had just
// wiped)
vec4 kept(vec4 one) {
    return vec4(one.rgb, 1.0 - one.a);
}
vec4 tex(ivec2 p, bool clamped) {
    ivec2 size = ivec2(v_tex.y & 0x3FFu, (v_tex.y >> 10) & 0xFFu);
    p = clamp(p, ivec2(0), size - 1);
    return texel(v_tex.x, uint(size.x), uint(p.x), uint(p.y), v_tex.z & 0xFFFFu, v_tex.w);
}
// The word the hardware would write, for colours of a palette
uint nearestWord(vec2 uv, uint flags) {
    uint width = v_tex.y & 0x3FFu, height = (v_tex.y >> 10) & 0xFFu, kind = (v_tex.z >> 3) & 7u;
    uv = vec2((flags & 2u) != 0u ? 1.0 - uv.x : uv.x, (flags & 4u) != 0u ? 1.0 - uv.y : uv.y);
    uvec2 at = min(uvec2(uv * vec2(width, height)), uvec2(width - 1u, height - 1u));
    uint index = at.x + at.y * width;
    uint bits = kind == 0u ? 0xFu : kind == 2u ? 0x3Fu : kind == 3u ? 0x7Fu : 0xFFu;
    uint dot = kind == 0u ? (fetch8(v_tex.x + (index >> 1)) >> ((~index & 1u) * 4u)) & 0xFu : fetch8(v_tex.x + index);
    if (dot == 0u && (v_tex.z & 0x40u) == 0u) {
        dot = 1u; // (the soft edge of a cut out image)
    }
    return (dot & bits) | (v_tex.w & (0xFFFFu ^ bits));
}
// One of the four parts of a texel, its corner cut where the picture has a slanted edge (Scale2x)
vec4 part(ivec2 p) {
    ivec2 t = p >> 1;
    ivec2 s = ivec2((p.x & 1) != 0 ? 1 : -1, (p.y & 1) != 0 ? 1 : -1);
    vec4 here = tex(t, true), side = tex(t + ivec2(s.x, 0), true), over = tex(t + ivec2(0, s.y), true);
    if (side == over && side != here) {
        if (tex(t - ivec2(s.x, 0), true) != over && tex(t - ivec2(0, s.y), true) != side) {
            return side;
        }
    }
    return here;
}
// The texture smoothed: 1 line art (slanted edges, soft over half a texel), 2 noise (soft over a quarter), 3 gradient
vec4 smoothed(uint kind, vec2 uv, uint flags) {
    vec2 size = vec2(v_tex.y & 0x3FFu, (v_tex.y >> 10) & 0xFFu);
    uv = vec2((flags & 2u) != 0u ? 1.0 - uv.x : uv.x, (flags & 4u) != 0u ? 1.0 - uv.y : uv.y);
    vec2 at = uv * size * (kind == 1u ? 2.0 : 1.0) - 0.5;
    ivec2 a = ivec2(floor(at));
    vec2 f = at - vec2(a);
    if (kind == 1u) {
        f = clamp((f - 0.5) * 2.0 + 0.5, 0.0, 1.0);
        ivec2 last = ivec2(size) * 2 - 1;
        ivec2 b = min(a + 1, last);
        a = max(a, ivec2(0));
        // (only those that weigh something: most often one or two)
        vec4 sum = vec4(0.0);
        for (int i = 0; i < 4; i++) {
            bvec2 o = bvec2((i & 1) != 0, (i & 2) != 0);
            float w = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
            if (w > 0.0) {
                sum += part(ivec2(o.x ? b.x : a.x, o.y ? b.y : a.y)) * w;
            }
        }
        return sum;
    }
    if (kind == 2u && scale.y < 1.5) {
        f = clamp((f - 0.5) * 4.0 + 0.5, 0.0, 1.0);
    }
    vec4 dots[4] = vec4[4](tex(a, true), tex(a + ivec2(1, 0), true), tex(a + ivec2(0, 1), true), tex(a + 1, true));
    vec4 mean = mix(mix(dots[0], dots[1], f.x), mix(dots[2], dots[3], f.x), f.y);
    if (taken.x + taken.y + taken.z > 0.0) {
        // (in the dark: the mean of a bright dot and a black one, each as it will show, and not that of what is on the disc)
        for (int i = 0; i < 4; i++) {
            dots[i].rgb = max(dots[i].rgb - taken.rgb * dots[i].a, 0.0);
        }
        vec3 seen = mix(mix(dots[0].rgb, dots[1].rgb, f.x), mix(dots[2].rgb, dots[3].rgb, f.x), f.y);
        mean.rgb = max(mean.rgb, mix(mean.rgb, seen + taken.rgb * mean.a, smoothstep(0.0, 0.06, seen)));
    }
    return mean;
}
ivec2 once(ivec2 dot, bool twice) {
    return twice ? dot + ivec2(greaterThan(dot, ivec2(15))) : dot;
}
// Wire netting: a wire from each dot to those it touches, thin, and whole where dots make a post or a rail. Far away, when
// a pixel holds several wires, how much they cover together. `wide`: how many dots a pixel spans.
vec4 net(vec2 uv, uint flags, float wide) {
    ivec2 size = ivec2(v_tex.y & 0x3FFu, (v_tex.y >> 10) & 0xFFu);
    uv = vec2((flags & 2u) != 0u ? 1.0 - uv.x : uv.x, (flags & 4u) != 0u ? 1.0 - uv.y : uv.y);
    vec2 at = uv * vec2(size) - 0.5;
    // (a netting of 32 by 32 dots is one of 16 twice: its middle column and row are there twice, which bends the wires; the
    // second is passed over)
    bool twice = size == ivec2(32);
    // (and from the middle of its first dot to that of its last: two panels side by side share the dots of their edge, and
    // the wires go straight on)
    at = twice ? uv * vec2(30.0, 30.5) : at; // (the rail along the last ones: whole)
    ivec2 c = ivec2(floor(at + 0.5));
    const float kHalf = 0.25;
    float far = smoothstep(0.5, 1.0, wide);
    vec4 near = vec4(0.0), mean = vec4(0.0);
    if (far < 1.0) {
        vec4 d[25];
        for (int y = 0; y < 5; y++) {
            for (int x = 0; x < 5; x++) {
                d[y * 5 + x] = tex(once(c + ivec2(x, y) - 2, twice), true);
            }
        }
        float best = 1e3;
        vec3 rgb = vec3(0.0);
        for (int y = 1; y < 4; y++) {
            for (int x = 1; x < 4; x++) {
                vec4 one = d[y * 5 + x];
                if (one.a == 0.0) {
                    continue;
                }
                vec2 from = at - vec2(c + ivec2(x, y) - 2);
                bool l = d[y * 5 + x - 1].a > 0.0, r = d[y * 5 + x + 1].a > 0.0, u = d[y * 5 + x - 5].a > 0.0, w = d[y * 5 + x + 5].a > 0.0;
                if ((l && r) || (u && w)) { // (a post, a rail: the whole dot)
                    vec2 out2 = abs(from) - 0.5;
                    float away = max(out2.x, out2.y) + kHalf;
                    if (away < best) {
                        best = away;
                        rgb = one.rgb;
                    }
                    continue;
                }
                for (int ny = -1; ny <= 1; ny++) {
                    for (int nx = -1; nx <= 1; nx++) {
                        vec4 two = d[(y + ny) * 5 + x + nx];
                        if (two.a == 0.0) {
                            continue;
                        }
                        vec2 to = vec2(nx, ny);
                        float along = nx == 0 && ny == 0 ? 0.0 : clamp(dot(from, to) / dot(to, to), 0.0, 1.0);
                        float away = length(from - to * along);
                        if (away < best) {
                            best = away;
                            rgb = mix(one.rgb, two.rgb, along);
                        }
                    }
                }
            }
        }
        // (how much of the pixel the wire takes: never more than its own width)
        float half_ = max(wide, 0.02) * 0.5;
        float cover = clamp((min(best + half_, kHalf) - max(best - half_, -kHalf)) / (2.0 * half_), 0.0, 1.0);
        near = vec4(rgb * cover, cover);
    }
    if (far > 0.0) { // (four dots each way: the pattern once, whole)
        // (their colour over eight: the light and the dark ones together, or the panel shimmers)
        ivec2 a = ivec2(floor(at)) - 3;
        vec4 all = vec4(0.0);
        for (int y = 0; y < 8; y++) {
            for (int x = 0; x < 8; x++) {
                vec4 one = tex(once(a + ivec2(x, y), twice), true);
                all += one;
                mean.a += (x > 1 && x < 6 && y > 1 && y < 6) ? one.a / 16.0 : 0.0;
            }
        }
        mean.a *= twice ? 0.86 : 1.0; // (as much as the thin wires)
        mean.rgb = all.a > 0.0 ? all.rgb / all.a * mean.a : vec3(0.0);
    }
    return mix(near, mean, far);
}
#endif

// The pixel's colours; false: nothing there. Every way out goes through here to the one `discard` in main: with one at each of
// those places, the driver of a Ryzen Z1 Extreme (RDNA 3) lost whole blocks of 4 x 4 pixels wherever a quad in space covered
// only some of the block (shadows in slices, edges in steps).
bool paint() {
    vec2 p = gl_FragCoord.xy / scale.x;
    if (p.x < v_clip.x || p.y < v_clip.y || p.x >= v_clip.z || p.y >= v_clip.w) {
        return false;
    }
    if (p.x >= v_clipOut.x && p.y >= v_clipOut.y && p.x < v_clipOut.z && p.y < v_clipOut.w) {
        return false;
    }
    uint mode = v_tex.z & 0xFFFFu;
    uint flags = v_tex.z >> 16;
#ifndef EFFECT
    if ((flags & 8u) != 0u) { // erasing: the value as it is
        out_word = v_tex.w;
        out_over = out_veil = vec4(0.0);
        out_nearness = 0.0;
#ifndef FLAT
        gl_FragDepth = 0.0;
#endif
        return true;
    }
#endif
    vec2 uv;
    bool space = (flags & 32u) != 0u; // the corners are in space (times how far they are, which is in v_nearness)
    float nearness;
    if (space) {
        // Where the line of sight through p meets the quad: seen along it, the quad is a flat one again
        vec2 q = p;
        if (!locate(vec2(0.0), v_ab.xy - q * v_nearness.x, v_ab.zw - q * v_nearness.y, v_cd.xy - q * v_nearness.z,
                    v_cd.zw - q * v_nearness.w, v_nearness, true, uv)) {
            // (just past an edge: the edge itself, so that nothing shows between two faces)
            if ((mode & 0x101u) != 0u || (flags & 256u) != 0u || !beside(q) ||
                !locate(vec2(0.0), v_ab.xy - q * v_nearness.x, v_ab.zw - q * v_nearness.y, v_cd.xy - q * v_nearness.z,
                        v_cd.zw - q * v_nearness.w, v_nearness, true, uv)) {
                return false;
            }
        }
        float far = mix(mix(v_nearness.x, v_nearness.y, uv.x), mix(v_nearness.w, v_nearness.z, uv.x), uv.y);
        if (far < 4.0) { // (behind the camera, or against it)
            return false;
        }
        nearness = 1.0 / far;
    } else {
        if (!locate(p, v_ab.xy, v_ab.zw, v_cd.xy, v_cd.zw, vec4(1.0), false, uv)) {
            return false;
        }
        nearness = mix(mix(v_nearness.x, v_nearness.y, uv.x), mix(v_nearness.w, v_nearness.z, uv.x), uv.y);
    }
#ifdef EFFECT
    vec4 seen;
    if ((flags & 1u) != 0u) {
        seen = vec4(vec3(v_tex.w & 31u, (v_tex.w >> 5) & 31u, (v_tex.w >> 10) & 31u) * 8.0 / 255.0, 1.0);
    } else {
        seen = image(v_tex.x, v_tex.y & 0x3FFu, (v_tex.y >> 10) & 0xFFu, flags, mode, v_tex.w, uv);
        float share = uintBitsToFloat(v_old.w);
        if (share < 1.0) {
            seen = mix(image(v_old.x, v_old.y & 0x3FFu, (v_old.y >> 10) & 0xFFu, v_old.y >> 18, mode, v_old.z, uv), seen, share);
        }
    }
    if ((mode & 0x100u) != 0u) { // (every other pixel: half there)
        seen *= 0.5;
    }
    if (seen.a <= 0.0) {
        return false;
    }
    if ((mode & 4u) != 0u) {
        seen.rgb = clamp(seen.rgb + (gouraud(uv, space) - 16.0) * 8.0 / 255.0 * seen.a, vec3(0.0), vec3(248.0 / 255.0 * seen.a));
    }
    if ((mode & 3u) == 2u) { // half luminance
        seen.rgb *= 0.5;
    } else if ((mode & 3u) == 1u) { // a shadow
        seen = vec4(0.0, 0.0, 0.0, seen.a * 0.5);
    }
    out_effect = seen;
#else

    uint color;
    vec3 exact = vec3(0.0); // the colour before it is cut down to 5 bits a channel
    bool isExact = false, isPalette = false;
    float dust = 1.0; // (how much of it there is)
    uint filterKind = (flags >> 6) & 3u;
    if (filterKind != 0u) {
        bool wires = (flags & 256u) != 0u && scale.y > 1.5;
        vec4 seen;
        if (wires) {
            // (how far the next pixel's place in the picture is, or the one before where the quad ends)
            vec2 dots = vec2(v_tex.y & 0x3FFu, (v_tex.y >> 10) & 0xFFu);
            float wide = 0.0;
            for (int axis = 0; axis < 2; axis++) {
                for (int way = 0; way < 2; way++) {
                    vec2 q = p + (axis == 0 ? vec2(1.0, 0.0) : vec2(0.0, 1.0)) * (way == 0 ? 1.0 : -1.0) / scale.x, there;
                    bool hit = space ? locate(vec2(0.0), v_ab.xy - q * v_nearness.x, v_ab.zw - q * v_nearness.y, v_cd.xy - q * v_nearness.z,
                                              v_cd.zw - q * v_nearness.w, v_nearness, true, there)
                                     : locate(q, v_ab.xy, v_ab.zw, v_cd.xy, v_cd.zw, vec4(1.0), false, there);
                    if (hit) {
                        wide = max(wide, length((there - uv) * dots));
                        break;
                    }
                }
            }
            seen = net(uv, flags, wide);
        } else {
            seen = smoothed(filterKind, uv, flags);
        }
        if (wires || (filterKind == 2u && scale.y > 1.5)) {
            if (seen.a < 0.02) {
                return false;
            }
            dust = seen.a;
        } else if (seen.a < 0.5) {
            return false;
        }
        exact = seen.rgb / seen.a;
        isExact = true;
        color = 0x8000u;
        if (((mode >> 3) & 7u) != 1u && ((mode >> 3) & 7u) != 5u) {
            // Colours of a palette: the word keeps the bank, which holds the priority and what the VDP2 does with it
            color = nearestWord(uv, flags);
            isPalette = true;
            if ((color & 0x7FFFu) == 0u || (color & uint(scale.z)) == uint(scale.z) - 1u) {
                isExact = isPalette = false; // (nothing: the game clears with it; or a shadow's number)
            }
        }
    } else if ((flags & 1u) != 0u) {
        color = v_tex.w;
    } else {
        uint width = v_tex.y & 0x3FFu, height = (v_tex.y >> 10) & 0xFFu;
        uint tx = 0u, ty = 0u;
        if (width != 0u) {
            // The hardware draws the quad as `lines` lines from its edge a-d to its edge b-c, each `across`
            // pixels long, and steps through the character's rows and columns as it goes
            vec2 span = abs(mix(v_ab.zw, v_cd.xy, uv.y) - mix(v_ab.xy, v_cd.zw, uv.y));
            float across = space ? 0.0 : max(max(span.x, span.y), 1.0); // (0: the texel at that place)
            float lines = space ? 0.0 : float(max(v_tex.y >> 18, 1u));
            bool halved = !space && (mode & 0x1000u) != 0u && across < float(width); // high speed shrink: every other column
            uint columns = halved ? width / 2u : width;
            tx = step_texel(uv.x, across, columns);
            if ((flags & 2u) != 0u) {
                tx = columns - 1u - tx;
            }
            if (halved) {
                tx = (tx << 1) | ((flags >> 4) & 1u);
            }
            ty = step_texel(uv.y, lines, max(height, 1u));
            if ((flags & 4u) != 0u) {
                ty = max(height, 1u) - 1u - ty;
            }
        }
        uint index = tx + ty * max(width, 1u);
        uint address = v_tex.x;
        bool transparent, endCode;
        switch ((mode >> 3) & 7u) {
        case 0u: // 16 colours, of the colour bank
            color = (fetch8(address + (index >> 1)) >> ((~tx & 1u) * 4u)) & 0xFu;
            endCode = color == 0xFu;
            transparent = color == 0u;
            color |= v_tex.w & 0xFFF0u;
            break;
        case 1u: // 16 colours, through a table in video memory
            color = (fetch8(address + (index >> 1)) >> ((~tx & 1u) * 4u)) & 0xFu;
            endCode = color == 0xFu;
            transparent = color == 0u;
            color = fetch16(color * 2u + (v_tex.w << 3));
            break;
        case 2u:
            color = fetch8(address + index);
            endCode = color == 0xFFu;
            transparent = color == 0u;
            color = (color & 0x3Fu) | (v_tex.w & 0xFFC0u);
            break;
        case 3u:
            color = fetch8(address + index);
            endCode = color == 0xFFu;
            transparent = color == 0u;
            color = (color & 0x7Fu) | (v_tex.w & 0xFF80u);
            break;
        case 4u:
            color = fetch8(address + index);
            endCode = color == 0xFFu;
            transparent = color == 0u;
            color |= v_tex.w & 0xFF00u;
            break;
        default: // RGB
            color = fetch16(address + index * 2u);
            endCode = color == 0x7FFFu;
            transparent = (color & 0x8000u) == 0u;
            break;
        }
        if ((endCode && (mode & 0x80u) == 0u) || (transparent && (mode & 0x40u) == 0u)) {
            return false;
        }
    }

    if ((mode & 4u) != 0u && !isPalette) {
        vec3 shade = gouraud(uv, space);
        ivec3 rgb = ivec3(color & 31u, (color >> 5) & 31u, (color >> 10) & 31u);
        rgb = clamp(rgb + ivec3(floor(shade + 0.5)) - 16, 0, 31);
        if ((scale.y > 0.5) && !isExact && (color & 0x8000u) != 0u) {
            exact = vec3(color & 31u, (color >> 5) & 31u, (color >> 10) & 31u) * 8.0 / 255.0;
            isExact = true;
        }
        exact = clamp(exact + (shade - 16.0) * 8.0 / 255.0, 0.0, 248.0 / 255.0);
        color = (color & 0x8000u) | uint(rgb.x) | (uint(rgb.y) << 5) | (uint(rgb.z) << 10);
    }
    if ((mode & 3u) == 2u) { // half luminance
        color = isPalette ? color : (color & 0x8000u) | ((color >> 1) & 0x3DEFu);
        exact *= isPalette ? 1.0 : 0.5;
    }
    if (!isExact && scale.y > 0.5 && filterKind == 0u && (color & 0x8000u) == 0u && (color & 0x7FFFu) != 0u && (color & uint(scale.z)) != uint(scale.z) - 1u) {
        exact = shownColor(color); // (so that every colour of the picture is mixed the same way; not a shadow's number)
        isExact = isPalette = true;
    }
    if (isExact && !isPalette) {
        uvec3 five = uvec3(clamp(floor(exact * 255.0 / 8.0 + 0.5), 0.0, 31.0));
        color = 0x8000u | five.x | (five.y << 5) | (five.z << 10);
    }
    out_word = color;
    out_over = isExact ? vec4(exact, 0.0) : vec4(0.0, 0.0, 0.0, 1.0);
    out_veil = out_over;
    bool mesh = (mode & 0x100u) != 0u;
    if ((mode & 1u) != 0u || mesh || ((filterKind == 2u || (flags & 256u) != 0u) && scale.y > 1.5)) {
        // Translucent: a mesh draws every other pixel, and those only (so meshes over each other hide half of what is
        // behind, never more): out_over is what is over those pixels, out_veil over the others
        bool shadow = (mode & 3u) == 1u;
        float cover = (mode & 1u) != 0u ? 0.5 * dust : dust;
        vec3 rgb = shadow ? vec3(0.0) : isExact ? exact : shownColor(color);
        if (scale.y > 1.5) {
            // (each pixel of a mesh has the night's light taken away by itself, and none is less than black: mixed before that,
            // a shadow at night would be far blacker than what the console shows)
            rgb = max(rgb, taken.rgb);
            // (a plain black mesh is a shadow: the console's leaves half of the ground's own pixels to be seen. Smoothed, as much
            // black reads as a solid disc: a little less of it)
            cover *= mesh && (flags & 1u) != 0u && (color & 0x7FFFu) == 0u ? 0.74 : 1.0;
        }
        out_over = vec4(rgb * cover, 1.0 - cover);
        out_veil = mesh ? vec4(0.0, 0.0, 0.0, 1.0) : out_over;
    }
#endif
#ifndef EFFECT
    out_over = kept(out_over);
    out_veil = kept(out_veil);
#endif
    out_nearness = nearness;
#if !defined(FLAT) && !defined(EFFECT)
    // (only looked at for a figure, or for every model: gpu.cpp. The nearest is 1)
    gl_FragDepth = space ? clamp(4.0 / max(1.0 / nearness - uintBitsToFloat(v_old.x), 4.0), 0.0, 1.0) : 1.0;
#endif
    return true;
}

void main() {
#ifdef EFFECT
    out_effect = vec4(0.0);
#else
    out_word = 0u;
    out_over = out_veil = vec4(0.0);
#endif
    out_nearness = 0.0;
#if !defined(FLAT) && !defined(EFFECT)
    gl_FragDepth = 0.0;
#endif
    if (!paint()) {
        discard;
    }
}
