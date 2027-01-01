#version 450
// SPDX-License-Identifier: GPL-3.0-only
// Falling snow: flakes in a box that follows the eye (what leaves it on one side comes in on the other), each a soft dot
// drawn out along the way it went on the screen since the picture before.
layout(set = 1, binding = 0, std140) uniform VertexUniforms {
    vec4 eye;    // w: how many pixels one unit is at a distance of one
    vec4 across; // the camera's directions; w: the pixel it looks at
    vec4 down;
    vec4 ahead;  // w: the box's side
    vec4 oldEye; // the picture before; w: how large a flake is
    vec4 oldAcross, oldDown, oldAhead;
    vec4 drift;  // how far the wind has carried them; w: how far since the picture before (in parts of drift's own way: wind.xyz)
    vec4 wind;   // since the picture before; w: seconds
    vec4 size;   // xy: the picture's size, z: how many output pixels one of its pixels is, w: how strong
};
layout(location = 0) out vec2 v_at;         // in output pixels, from the first end
layout(location = 1) flat out vec4 v_flake; // xy: from one end to the other; z: radius; w: how strong
layout(location = 2) flat out float v_depth;

// Four numbers from 0 to 1 for each flake
vec4 random(uint id) {
    uvec4 v = uvec4(id, id ^ 0x9E3779B9u, id * 3u + 7u, id * 5u + 11u) * 1664525u + 1013904223u;
    v += v.yzxy * v.wxyz;
    v ^= v >> 16u;
    v += v.yzxy * v.wxyz;
    return vec4(v >> 8u) / 16777216.0;
}

void main() {
    uint id = uint(gl_VertexIndex) / 6u, corner = uint(gl_VertexIndex) % 6u;
    float side = ahead.w;
    vec4 drawn = random(id);
    vec3 seed = drawn.xyz;
    float kind = drawn.w;
    float quick = kind < 0.33 ? 2.0 / 3.0 : kind < 0.75 ? 1.0 : 4.0 / 3.0; // (drift goes round after three sides)
    float turn = wind.w * (0.8 + seed.x * 1.4) + seed.z * 6.283;
    vec3 sway = vec3(sin(turn), 0.0, cos(turn * 0.8)) * 4.0;
    vec3 middle = eye.xyz + ahead.xyz * side * 0.42;
    vec3 p = middle + mod(seed * side + drift.xyz * quick + sway - middle + side * 0.5, side) - side * 0.5;
    vec3 now = p - eye.xyz, then = p - wind.xyz * quick - oldEye.xyz;
    vec3 a = vec3(dot(now, across.xyz), dot(now, down.xyz), dot(now, ahead.xyz));
    vec3 b = vec3(dot(then, oldAcross.xyz), dot(then, oldDown.xyz), dot(then, oldAhead.xyz));
    float edge = max(abs(dot(p - middle, vec3(1, 0, 0))), max(abs(p.y - middle.y), abs(p.z - middle.z))) / (side * 0.5);
    float strong = size.w * smoothstep(14.0, 40.0, a.z) * smoothstep(1.0, 0.75, edge);
    if (a.z < 14.0 || b.z < 10.0 || strong <= 0.0) {
        gl_Position = vec4(2.0, 2.0, 0.0, 1.0);
        v_at = vec2(0.0);
        v_flake = vec4(0.0);
        v_depth = 1.0;
        return;
    }
    vec2 pa = (a.xy / a.z * eye.w + vec2(across.w, down.w)) * size.z, pb = (b.xy / b.z * eye.w + vec2(across.w, down.w)) * size.z;
    vec2 way = (pb - pa) * 0.3; // (the shutter is open about a third of the time)
    float most = 20.0 * size.z, length_ = length(way);
    way *= length_ > most ? most / length_ : 1.0;
    float radius = oldEye.w * (0.6 + 0.8 * seed.y) / a.z * eye.w * size.z;
    // (never thinner than a pixel: fainter instead; and what is drawn out is fainter too)
    float least = 0.9;
    strong *= min(radius / least, 1.0);
    radius = max(radius, least);
    strong *= mix(1.0, sqrt(radius / (radius + length(way) * 0.5)), 0.8);
    strong *= mix(1.0, 0.5, smoothstep(5.0, 18.0, radius / size.z)); // (one right before the eye is a soft blur)
    vec2 along = length(way) > 0.01 ? normalize(way) : vec2(1.0, 0.0), aside = vec2(-along.y, along.x);
    vec2 place = corner == 0u || corner == 3u ? vec2(0, -1) : corner == 1u ? vec2(1, -1) : corner == 2u || corner == 4u ? vec2(1, 1) : vec2(0, 1);
    float wide = radius + 1.0;
    v_at = way * place.x + along * (place.x * 2.0 - 1.0) * wide + aside * place.y * wide;
    v_flake = vec4(way, radius, strong);
    v_depth = a.z;
    gl_Position = vec4((pa + v_at) / (size.xy * size.z) * vec2(2.0, -2.0) + vec2(-1.0, 1.0), 0.0, 1.0);
}
