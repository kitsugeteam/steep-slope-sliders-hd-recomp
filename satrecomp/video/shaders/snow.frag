#version 450
// SPDX-License-Identifier: GPL-3.0-only
// A snowflake (snow.vert), where nothing is before it: the models by their distance, and what is flat on the screen always
layout(location = 0) in vec2 v_at;
layout(location = 1) flat in vec4 v_flake;
layout(location = 2) flat in float v_depth;
layout(location = 0) out vec4 color;

layout(set = 2, binding = 0) uniform usampler2D sprites;
layout(set = 2, binding = 1) uniform sampler2D near;

layout(set = 3, binding = 0, std140) uniform FragmentUniforms {
    vec4 tint; // w: its share of the size of the sprites' picture (y the other way: pixels of the output)
    vec4 size; // the output's size
};

void main() {
    ivec2 whole = textureSize(near, 0), at = clamp(ivec2(gl_FragCoord.xy / size.xy * vec2(whole)), ivec2(0), whole - 1);
    float there = texelFetch(near, at, 0).r;
    if (there <= 0.0 && texelFetch(sprites, at, 0).r != 0u) {
        discard; // (letters)
    }
    if (there * v_depth > 1.0) {
        discard;
    }
    float len = dot(v_flake.xy, v_flake.xy), t = len > 0.0 ? clamp(dot(v_at, v_flake.xy) / len, 0.0, 1.0) : 0.0;
    float r = length(v_at - v_flake.xy * t) / v_flake.z;
    float cover = v_flake.w * smoothstep(1.15, 0.0, r);
    if (cover < 0.004) {
        discard;
    }
    // (white, and a little blue at its edge, as the disc's own: it can be told from the snow behind it)
    color = vec4(clamp(mix(vec3(0.76, 0.82, 0.93), vec3(1.0), smoothstep(0.95, 0.35, r)) + tint.rgb, 0.0, 1.0), cover);
}
