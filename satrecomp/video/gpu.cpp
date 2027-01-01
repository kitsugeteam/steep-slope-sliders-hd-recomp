// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of satrecomp: https://github.com/tmcleroy/satrecomp
#include "filter.h"
#include "gpu.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace satrecomp::video {

namespace {
#include "shaders.inc"

    struct Vertex {
        float position[3];
        float ab[4], cd[4];
        float clip[4], clipOut[4];
        uint32_t tex[4];
        uint32_t gouraud[4];
        float nearness[4];
        uint32_t old[4];
    };

    struct ComposeUniforms {
        float size[4];
        int32_t sprite[4];
        int32_t priLow[4], priHigh[4];
        int32_t misc[4];
        float colorOffset[7][4];
        int32_t floor[4];       // lines of a field, dots a line, flags, priority
        int32_t floorMore[4];   // colour offset, more character number bits, more palette bits, access
        uint32_t floorPlanes[16];
        int32_t calc[4];        // colour calculation: layers, flags (1 add, 2 the second layer's ratio), sprite condition, its priority
        int32_t calcRatio[2][4];
        int32_t calcSpriteRatio[2][4];
        float fog[4];           // colour, where it is whole (0: none)
        float fogMore[4];       // where it starts, how dense, where at its thickest, how thick then
        int32_t backdrop[4];    // the picture instead of the rotation screen's map: rows from, to; dots across; mirrored
        float backdropGain[4];  // times this; is there one
        float mist[4];          // from where, how dense (0: none), how high, seconds
        float mistEye[4];       // where the eye is; how many pixels one unit is at a distance of one
        float mistAcross[4], mistDown[4], mistAhead[4]; // the camera's directions; (w) the pixel it looks at
        float mistGround[8][4]; // how high the ground is, at 32 distances up to the fog's end
        float cloud[8][2][4];   // the clouds: middle, how high (0: none); half their length along x and z, how deep
    };

    constexpr uint32_t kVramWidth = 1024, kVramHeight = 512;
} // namespace

SDL_GPUShader *Gpu::Shader(SDL_GPUShaderStage stage, const unsigned char *spirv, size_t spirvSize, const char *msl,
                           uint32_t samplers, uint32_t uniforms) {
    SDL_GPUShaderCreateInfo info{};
    info.stage = stage;
    info.num_samplers = samplers;
    info.num_uniform_buffers = uniforms;
    if (SDL_GetGPUShaderFormats(m_device) & SDL_GPU_SHADERFORMAT_MSL) {
        info.format = SDL_GPU_SHADERFORMAT_MSL;
        info.code = reinterpret_cast<const Uint8 *>(msl);
        info.code_size = strlen(msl);
        info.entrypoint = "main0";
    } else {
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
        info.code = spirv;
        info.code_size = spirvSize;
        info.entrypoint = "main";
    }
    SDL_GPUShader *shader = SDL_CreateGPUShader(m_device, &info);
    if (!shader) {
        fprintf(stderr, "video: shader: %s\n", SDL_GetError());
    }
    return shader;
}

// (SATRECOMP_LAYERS, for a graphics chip that shows them wrong: 1 the layers of what is translucent in 16-bit floats, 2 as
// textures a compute shader could write, which some drivers then keep uncompressed, 3 both)
static int LayerWay() {
    static const int way = getenv("SATRECOMP_LAYERS") ? atoi(getenv("SATRECOMP_LAYERS")) : 0;
    return way;
}
static SDL_GPUTextureFormat LayerFormat() {
    return LayerWay() & 1 ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

SDL_GPUTexture *Gpu::Texture(SDL_GPUTextureFormat format, uint32_t width, uint32_t height, bool target, bool layer) {
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | (target ? SDL_GPU_TEXTUREUSAGE_COLOR_TARGET : 0) | (layer && (LayerWay() & 2) ? SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE : 0);
    info.width = width;
    info.height = height;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    SDL_GPUTexture *texture = SDL_CreateGPUTexture(m_device, &info);
    if (!texture) {
        fprintf(stderr, "video: texture %ux%u: %s\n", width, height, SDL_GetError());
    }
    return texture;
}

void Gpu::Release(SDL_GPUTexture *&texture) {
    if (texture) {
        SDL_ReleaseGPUTexture(m_device, texture);
        texture = nullptr;
    }
}

#define SATRECOMP_SHADER(stage, name, samplers, uniforms) \
    Shader(stage, k_##name##_spirv, sizeof(k_##name##_spirv), k_##name##_msl, samplers, uniforms)

bool Gpu::Init(SDL_GPUDevice *device) {
    m_device = device;
    if (const char *way = getenv("SATRECOMP_QUADS")) {
        m_quadWay = atoi(way) & 3; // (to compare them)
    }
    SDL_GPUShader *quadVertex = SATRECOMP_SHADER(SDL_GPU_SHADERSTAGE_VERTEX, quad_vert, 0, 1);
    SDL_GPUShader *quadFragment = SATRECOMP_SHADER(SDL_GPU_SHADERSTAGE_FRAGMENT, quad_frag, 2, 1);
    SDL_GPUShader *flatFragment = SATRECOMP_SHADER(SDL_GPU_SHADERSTAGE_FRAGMENT, quad_flat_frag, 2, 1);
    SDL_GPUShader *effectFragment = SATRECOMP_SHADER(SDL_GPU_SHADERSTAGE_FRAGMENT, quad_effect_frag, 2, 1);
    SDL_GPUShader *screenVertex = SATRECOMP_SHADER(SDL_GPU_SHADERSTAGE_VERTEX, screen_vert, 0, 0);
    SDL_GPUShader *composeFragment = SATRECOMP_SHADER(SDL_GPU_SHADERSTAGE_FRAGMENT, compose_frag, 16, 1);
    SDL_GPUShader *hudFragment = SATRECOMP_SHADER(SDL_GPU_SHADERSTAGE_FRAGMENT, hud_frag, 1, 0);
    if (!quadVertex || !quadFragment || !flatFragment || !effectFragment || !screenVertex || !composeFragment) {
        return false;
    }
    if (hudFragment) {
        // The readout: a picture blended over the output by its alpha
        SDL_GPUColorTargetDescription target{};
        target.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        target.blend_state.enable_blend = true;
        target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = screenVertex;
        info.fragment_shader = hudFragment;
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.rasterizer_state.enable_depth_clip = true; // (no depth clamping: CreateDevice)
        info.target_info.color_target_descriptions = &target;
        info.target_info.num_color_targets = 1;
        m_hudPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info);
        SDL_ReleaseGPUShader(m_device, hudFragment);
        SDL_GPUShader *snowVertex = SATRECOMP_SHADER(SDL_GPU_SHADERSTAGE_VERTEX, snow_vert, 0, 1);
        SDL_GPUShader *snowFragment = SATRECOMP_SHADER(SDL_GPU_SHADERSTAGE_FRAGMENT, snow_frag, 2, 1);
        if (snowVertex && snowFragment) {
            info.vertex_shader = snowVertex;
            info.fragment_shader = snowFragment;
            m_snowPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info);
        }
        for (SDL_GPUShader *shader : {snowVertex, snowFragment}) {
            if (shader) {
                SDL_ReleaseGPUShader(m_device, shader);
            }
        }
        SDL_GPUSamplerCreateInfo sampler{};
        sampler.min_filter = sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
        sampler.address_mode_u = sampler.address_mode_v = sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        m_linear = SDL_CreateGPUSampler(m_device, &sampler);
    }

    {
        SDL_GPUVertexBufferDescription buffer{};
        buffer.slot = 0;
        buffer.pitch = sizeof(Vertex);
        buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        const SDL_GPUVertexAttribute attributes[] = {
            {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex, position)},
            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vertex, ab)},
            {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vertex, cd)},
            {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vertex, clip)},
            {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vertex, clipOut)},
            {5, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT4, offsetof(Vertex, tex)},
            {6, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT4, offsetof(Vertex, gouraud)},
            {7, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vertex, nearness)},
            {8, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT4, offsetof(Vertex, old)},
        };
        SDL_GPUColorTargetDescription target{};
        target.format = SDL_GPU_TEXTUREFORMAT_R16_UINT;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        SDL_GPUShader *const plain = m_quadWay & 2 ? flatFragment : quadFragment; // (all but figures)
        info.vertex_shader = quadVertex;
        info.fragment_shader = plain;
        info.vertex_input_state.vertex_buffer_descriptions = &buffer;
        info.vertex_input_state.num_vertex_buffers = 1;
        info.vertex_input_state.vertex_attributes = attributes;
        info.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(SDL_arraysize(attributes));
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.rasterizer_state.enable_depth_clip = true; // (no depth clamping: CreateDevice)
        // (the framebuffer's words, what is translucent over them (two: gpu.h), and how near: only for Motion's pictures)
        SDL_GPUColorTargetDescription all[4] = {target, {}, {}, {}};
        all[1].format = all[2].format = LayerFormat();
        all[3].format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
        info.target_info.color_target_descriptions = all;
        info.target_info.num_color_targets = 3;
        m_quadPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info);
        info.target_info.num_color_targets = 4;
        info.target_info.has_depth_stencil_target = true;
        info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
        m_quadNearPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info);
        // (a figure's faces: hidden by its nearer ones already drawn)
        info.fragment_shader = quadFragment;
        // (the nearest is 1: more exact far away. Drawn from the last of the game's order to the first, so that most of what is
        // hidden is never worked out; of two as near, the last of its order shows all the same)
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER;
        info.depth_stencil_state.enable_depth_test = info.depth_stencil_state.enable_depth_write = true;
        m_bodyPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info);
        // (a translucent quad: the shader's alpha is how much of what is there it covers)
        all[0].blend_state.enable_color_write_mask = all[3].blend_state.enable_color_write_mask = true;
        for (int i = 1; i <= 2; i++) {
            SDL_GPUColorTargetBlendState &blend = all[i].blend_state;
            blend.enable_blend = true;
            blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            blend.dst_color_blendfactor = blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            blend.color_blend_op = blend.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        }
        info.depth_stencil_state.enable_depth_write = false;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
        m_bodyVeilPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info);
        info.depth_stencil_state.enable_depth_test = false;
        info.fragment_shader = plain;
        m_veilNearPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info);
        info.target_info.has_depth_stencil_target = false;
        info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
        info.target_info.num_color_targets = 3;
        m_veilPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info);
        SDL_GPUColorTargetDescription both[2] = {target, {}};
        both[1].format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
        info.target_info.color_target_descriptions = both;
        info.target_info.num_color_targets = 2;
        // (an effect: colours already multiplied by how much they cover)
        both[0].format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        both[0].blend_state.enable_blend = true;
        both[0].blend_state.src_color_blendfactor = both[0].blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        both[0].blend_state.dst_color_blendfactor = both[0].blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        both[0].blend_state.color_blend_op = both[0].blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        info.fragment_shader = effectFragment;
        m_effectPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info);
    }
    {
        SDL_GPUColorTargetDescription target{};
        target.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = screenVertex;
        info.fragment_shader = composeFragment;
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.rasterizer_state.enable_depth_clip = true; // (no depth clamping: CreateDevice)
        info.target_info.color_target_descriptions = &target;
        info.target_info.num_color_targets = 1;
        m_composePipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info);
    }
    SDL_ReleaseGPUShader(m_device, quadVertex);
    SDL_ReleaseGPUShader(m_device, quadFragment);
    SDL_ReleaseGPUShader(m_device, flatFragment);
    SDL_ReleaseGPUShader(m_device, effectFragment);
    SDL_ReleaseGPUShader(m_device, screenVertex);
    SDL_ReleaseGPUShader(m_device, composeFragment);
    if (!m_quadPipeline || !m_quadNearPipeline || !m_veilPipeline || !m_veilNearPipeline || !m_bodyPipeline || !m_bodyVeilPipeline || !m_effectPipeline || !m_composePipeline) {
        fprintf(stderr, "video: pipeline: %s\n", SDL_GetError());
        return false;
    }

    SDL_GPUSamplerCreateInfo sampler{};
    sampler.min_filter = sampler.mag_filter = SDL_GPU_FILTER_NEAREST;
    sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    sampler.address_mode_u = sampler.address_mode_v = sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    m_nearest = SDL_CreateGPUSampler(m_device, &sampler);
    sampler.min_filter = sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
    sampler.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    m_across = SDL_CreateGPUSampler(m_device, &sampler);
    const char *base = SDL_GetBasePath();
    m_backdrops.folder = getenv("SATRECOMP_FONDS") ? getenv("SATRECOMP_FONDS") : std::string(base ? base : "") + "fonds";

    m_vram = Texture(SDL_GPU_TEXTUREFORMAT_R8_UINT, kVramWidth, kVramHeight, false);
    m_colors = Texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 2048, 1, false);
    m_back = Texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 2, 512, false);
    m_vram2 = Texture(SDL_GPU_TEXTUREFORMAT_R8_UINT, kVramWidth, kVramHeight, false);
    m_floorLines = Texture(SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT, 2, 512, false);
    return m_nearest && m_vram && m_colors && m_back && m_vram2 && m_floorLines;
}

void Gpu::Shutdown() {
    if (!m_device) {
        return;
    }
    SDL_WaitForGPUIdle(m_device);
    for (SDL_GPUTexture **one : {&m_effect, &m_effectNear, &m_spritesNear}) {
        Release(*one);
        *one = nullptr;
    }
    for (auto *&texture : m_sprites) {
        Release(texture);
    }
    for (auto *textures : {m_keptSprites, m_over, m_veil, m_keptOver, m_keptVeil}) {
        Release(textures[0]);
        Release(textures[1]);
    }
    for (SDL_GPUGraphicsPipeline **one : {&m_veilPipeline, &m_veilNearPipeline}) {
        if (*one) {
            SDL_ReleaseGPUGraphicsPipeline(m_device, *one);
            *one = nullptr;
        }
    }
    for (auto *&texture : m_layers) {
        Release(texture);
    }
    Release(m_vram);
    Release(m_colors);
    Release(m_back);
    Release(m_window);
    Release(m_vram2);
    Release(m_floorLines);
    Release(m_output);
    Release(m_hud);
    Release(m_plain);
    Release(m_windowLayer);
    if (m_windowLayerPipeline) {
        SDL_ReleaseGPUGraphicsPipeline(m_device, m_windowLayerPipeline);
        m_windowLayerPipeline = nullptr;
    }
    if (m_hudPipeline) {
        SDL_ReleaseGPUGraphicsPipeline(m_device, m_hudPipeline);
        m_hudPipeline = nullptr;
    }
    if (m_snowPipeline) {
        SDL_ReleaseGPUGraphicsPipeline(m_device, m_snowPipeline);
        m_snowPipeline = nullptr;
    }
    if (m_linear) {
        SDL_ReleaseGPUSampler(m_device, m_linear);
        m_linear = nullptr;
    }
    if (m_vertices) {
        SDL_ReleaseGPUBuffer(m_device, m_vertices);
    }
    if (m_transfer) {
        SDL_ReleaseGPUTransferBuffer(m_device, m_transfer);
    }
    if (m_download) {
        SDL_ReleaseGPUTransferBuffer(m_device, m_download);
    }
    for (SDL_GPUTransferBuffer *&reading : m_readings) {
        if (reading) {
            SDL_ReleaseGPUTransferBuffer(m_device, reading);
            reading = nullptr;
        }
    }
    if (m_nearest) {
        SDL_ReleaseGPUSampler(m_device, m_nearest);
    }
    if (m_across) {
        SDL_ReleaseGPUSampler(m_device, m_across);
        m_across = nullptr;
    }
    Release(m_backdrop);
    m_backdrop = nullptr;
    m_backdropShown = nullptr;
    if (m_quadPipeline) {
        SDL_ReleaseGPUGraphicsPipeline(m_device, m_quadPipeline);
    }
    if (m_quadNearPipeline) {
        SDL_ReleaseGPUGraphicsPipeline(m_device, m_quadNearPipeline);
        m_quadNearPipeline = nullptr;
    }
    for (SDL_GPUGraphicsPipeline *one : {m_bodyPipeline, m_bodyVeilPipeline}) {
        if (one) {
            SDL_ReleaseGPUGraphicsPipeline(m_device, one);
        }
    }
    Release(m_bodyDepth);
    if (m_effectPipeline) {
        SDL_ReleaseGPUGraphicsPipeline(m_device, m_effectPipeline);
        m_effectPipeline = nullptr;
    }
    if (m_composePipeline) {
        SDL_ReleaseGPUGraphicsPipeline(m_device, m_composePipeline);
    }
    m_device = nullptr;
}

void Gpu::SetOutputSize(uint32_t width, uint32_t height) {
    m_wantedWidth = std::max<uint32_t>(width, 16);
    m_wantedHeight = std::max<uint32_t>(height, 16);
}

void Gpu::CopySprites(SDL_GPUTexture *const from[2], SDL_GPUTexture *const to[2]) {
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(m_device);
    SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(cmd);
    for (int i = 0; i < 2; i++) {
        SDL_GPUTextureLocation source{}, destination{};
        source.texture = from[i];
        destination.texture = to[i];
        SDL_CopyGPUTextureToTexture(pass, &source, &destination, m_spriteWidth * m_scale, m_spriteHeight * m_scale, 1, false);
    }
    SDL_EndGPUCopyPass(pass);
    SDL_SubmitGPUCommandBuffer(cmd);
}

void Gpu::KeepSprites() {
    if (!m_device || !m_sprites[0]) {
        return;
    }
    if (!m_keptSprites[0] || m_keptWidth != m_spriteWidth || m_keptHeight != m_spriteHeight || m_keptScale != m_scale) {
        for (auto *&texture : m_keptSprites) {
            Release(texture);
            texture = Texture(SDL_GPU_TEXTUREFORMAT_R16_UINT, m_spriteWidth * m_scale, m_spriteHeight * m_scale, true);
        }
        for (auto *textures : {m_keptOver, m_keptVeil}) {
            for (int i = 0; i < 2; i++) {
                Release(textures[i]);
                textures[i] = Texture(LayerFormat(), m_spriteWidth * m_scale, m_spriteHeight * m_scale, true, true);
            }
        }
        if (!m_keptSprites[0] || !m_keptSprites[1] || !m_keptOver[0] || !m_keptOver[1] || !m_keptVeil[0] || !m_keptVeil[1]) {
            return;
        }
    }
    m_keptWidth = m_spriteWidth;
    m_keptHeight = m_spriteHeight;
    m_keptScale = m_scale;
    CopySprites(m_sprites, m_keptSprites);
    CopySprites(m_over, m_keptOver);
    CopySprites(m_veil, m_keptVeil);
}

void Gpu::PutSpritesBack() {
    // (not when the frames run ahead changed the framebuffers' size: those are new, and what is drawn next
    // fills them)
    if (!m_device || !m_sprites[0] || !m_keptSprites[0] || m_keptWidth != m_spriteWidth || m_keptHeight != m_spriteHeight ||
        m_keptScale != m_scale) {
        return;
    }
    CopySprites(m_keptSprites, m_sprites);
    CopySprites(m_keptOver, m_over);
    CopySprites(m_keptVeil, m_veil);
}

// Textures and buffers of the sizes this frame needs
bool Gpu::Prepare(const Frame &frame) {
    // The VDP1's targets: enough resolution for the output (twice over, so edges can be smoothed), at most 16x
    uint32_t scale = m_fixedScale;
    if (scale == 0) {
        scale = (m_wantedHeight * (2 + m_edges) / 2 + frame.spriteHeight - 1) / frame.spriteHeight; // (half as fine again still gives four samples a pixel)
    }
    scale = std::clamp<uint32_t>(scale, 1, 16);
    if (!m_sprites[0] || frame.spriteWidth != m_spriteWidth || frame.spriteHeight != m_spriteHeight || scale != m_scale) {
        m_spriteWidth = frame.spriteWidth;
        m_spriteHeight = frame.spriteHeight;
        m_scale = scale;
        SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(m_device);
        for (SDL_GPUTexture **one : {&m_sprites[0], &m_sprites[1], &m_effect, &m_effectNear, &m_spritesNear, &m_over[0], &m_over[1], &m_veil[0], &m_veil[1]}) {
            SDL_GPUTexture *&texture = *one;
            Release(texture);
            const bool near_ = one == &m_effectNear || one == &m_spritesNear;
            const bool words = one == &m_sprites[0] || one == &m_sprites[1];
            const bool layer = one == &m_over[0] || one == &m_over[1] || one == &m_veil[0] || one == &m_veil[1];
            texture = Texture(layer ? LayerFormat() : near_ ? SDL_GPU_TEXTUREFORMAT_R32_FLOAT : words ? SDL_GPU_TEXTUREFORMAT_R16_UINT : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                               m_spriteWidth * scale, m_spriteHeight * scale, true, layer);
            if (!texture) {
                return false;
            }
            SDL_GPUColorTargetInfo target{};
            target.texture = texture;
            target.load_op = SDL_GPU_LOADOP_CLEAR;
            target.store_op = SDL_GPU_STOREOP_STORE;
            SDL_EndGPURenderPass(SDL_BeginGPURenderPass(cmd, &target, 1, nullptr));
        }
        SDL_SubmitGPUCommandBuffer(cmd);
        Release(m_bodyDepth);
        SDL_GPUTextureCreateInfo depth{};
        depth.type = SDL_GPU_TEXTURETYPE_2D;
        depth.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
        depth.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
        depth.width = m_spriteWidth * scale;
        depth.height = m_spriteHeight * scale;
        depth.layer_count_or_depth = depth.num_levels = 1;
        m_bodyDepth = SDL_CreateGPUTexture(m_device, &depth);
        if (!m_bodyDepth) {
            return false;
        }
    }
    if (!m_layers[0] || frame.width != m_layerWidth || frame.height != m_layerHeight) {
        m_layerWidth = frame.width;
        m_layerHeight = frame.height;
        for (auto *&texture : m_layers) {
            Release(texture);
            texture = Texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, m_layerWidth, m_layerHeight, false);
        }
        Release(m_window);
        m_window = Texture(SDL_GPU_TEXTUREFORMAT_R8_UNORM, m_layerWidth, m_layerHeight, false);
        if (!m_layers[4] || !m_window) {
            return false;
        }
    }
    if (!m_output || m_outputWidth != m_wantedWidth || m_outputHeight != m_wantedHeight) {
        Release(m_output);
        m_outputWidth = m_wantedWidth;
        m_outputHeight = m_wantedHeight;
        m_output = Texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, m_outputWidth, m_outputHeight, true);
        if (!m_output) {
            return false;
        }
    }
    return true;
}

// How a quad is drawn: 1: translucent, 2: hidden by what is nearer
int Gpu::Way(const Frame &frame, const Vdp1Event &event, const Quad &quad) {
    const bool veil = event.kind != Vdp1Event::Kind::Effect && !(quad.flags & kQuadErase) &&
                      (Translucent(quad.mode) || (Filters::byUse && (((quad.flags >> kQuadFilterShift) & 3) == 2 || (quad.flags & kQuadNet))));
    return (veil ? 1 : 0) | (event.kind == Vdp1Event::Kind::Shown && (quad.body || (frame.levelDepth && (quad.flags & kQuadSpace))) ? 2 : 0);
}

// Where on the target each quad is drawn, and in which order. The shader tells for each pixel whether the quad is there, and that
// costs the most of the whole picture: so no more than what is just around it, and the nearest first where depths are compared
void Gpu::LayOut(const Frame &frame) {
    const uint32_t count = static_cast<uint32_t>(frame.quads.size());
    m_order.resize(count);
    for (uint32_t i = 0; i < count; i++) {
        m_order[i] = i;
    }
    for (const Vdp1Event &event : frame.events) {
        const uint32_t end = std::min(event.firstQuad + event.quadCount, count);
        for (uint32_t from = event.firstQuad, to; from < end; from = to) {
            const int now = Way(frame, event, frame.quads[from]);
            for (to = from + 1; to < end && Way(frame, event, frame.quads[to]) == now;) {
                to++;
            }
            if (now == 2) {
                std::reverse(m_order.begin() + from, m_order.begin() + to);
            }
        }
    }
    m_shapes.resize(count);
    m_firstVertex.resize(count + 1);
    m_corners.clear();
    uint32_t vertices = 0;
    for (uint32_t at = 0; at < count; at++) {
        const Quad &quad = frame.quads[m_order[at]];
        const bool space = (quad.flags & kQuadSpace) != 0;
        Shape &shape = m_shapes[at];
        float around[8][2]; // its corners on the screen: those in front of the camera, and where the edges come to it
        int n = 0;
        shape.depth = 1;
        if (space) {
            constexpr float kFront = 4; // (as in quad.frag)
            float nearest = 1e9f;
            for (int i = 0; i < 4; i++) {
                const int j = (i + 1) & 3;
                const float *a = quad.corner[i], *b = quad.corner[j], za = quad.nearness[i], zb = quad.nearness[j];
                nearest = std::min(nearest, za);
                if (za >= kFront) {
                    around[n][0] = a[0] / za;
                    around[n++][1] = a[1] / za;
                }
                if ((za >= kFront) != (zb >= kFront)) {
                    const float way = (kFront - za) / (zb - za);
                    around[n][0] = (a[0] + (b[0] - a[0]) * way) / kFront;
                    around[n++][1] = (a[1] + (b[1] - a[1]) * way) / kFront;
                }
            }
            // (a little more than the shader works out, never less)
            shape.depth = std::min(kFront / std::max((nearest - quad.pull) * 0.9999f - 0.001f, kFront), 1.0f);
        } else {
            for (; n < 4; n++) {
                around[n][0] = quad.corner[n][0];
                around[n][1] = quad.corner[n][1];
            }
        }
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (int i = 0; i < n; i++) {
            x0 = std::min(x0, around[i][0]);
            x1 = std::max(x1, around[i][0]);
            y0 = std::min(y0, around[i][1]);
            y1 = std::max(y1, around[i][1]);
        }
        const float beside = space ? 1.0f : 0.0f; // (quad.frag, beside(): its edges reach a little past it)
        x0 = std::max(x0 - beside, quad.clip[0]);
        y0 = std::max(y0 - beside, quad.clip[1]);
        x1 = std::max(x0, std::min(x1 + beside, quad.clip[2]));
        y1 = std::max(y0, std::min(y1 + beside, quad.clip[3]));
        shape.around[0] = x0;
        shape.around[1] = y0;
        shape.around[2] = x1;
        shape.around[3] = y1;
        shape.count = 1;
        m_firstVertex[at] = vertices;
        if (!(x1 > x0 && y1 > y0)) { // (nothing of it in the picture)
            shape.count = 0;
            continue;
        }
        if (m_quadWay & 1 && (x1 - x0) * (y1 - y0) > 6) {
            // The rectangle, less what is past each side of the smallest convex shape around its corners
            float shapeNow[16][2] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, cut[16][2];
            int m = 4;
            const auto area = [](const float (*p)[2], int of) {
                float sum = 0;
                for (int i = 0; i < of; i++) {
                    const float *a = p[i], *b = p[(i + 1) % of];
                    sum += (a[0] - p[0][0]) * (b[1] - p[0][1]) - (b[0] - p[0][0]) * (a[1] - p[0][1]);
                }
                return std::fabs(sum) * 0.5f;
            };
            float size = area(shapeNow, m);
            for (int i = 0; i < n && m < 12; i++) {
                for (int j = i + 1; j < n && m < 12; j++) {
                    float nx = around[j][1] - around[i][1], ny = around[i][0] - around[j][0];
                    const float length = std::hypot(nx, ny);
                    if (length < 0.01f || length > 1e7f) {
                        continue;
                    }
                    nx /= length;
                    ny /= length;
                    float low = 0, high = 0;
                    for (int k = 0; k < n; k++) {
                        const float d = (around[k][0] - around[i][0]) * nx + (around[k][1] - around[i][1]) * ny;
                        low = std::min(low, d);
                        high = std::max(high, d);
                    }
                    const float slack = 0.01f + length * 2e-5f;
                    if (low < -slack && high > slack) {
                        continue; // (it goes across: not a side)
                    }
                    if (high > slack) {
                        nx = -nx;
                        ny = -ny;
                    }
                    const float margin = (space ? 0.85f : 0.1f) + slack; // (all of it is where d <= margin)
                    int kept = 0;
                    for (int k = 0; k < m; k++) {
                        const float *a = shapeNow[k], *b = shapeNow[(k + 1) % m];
                        const float da = (a[0] - around[i][0]) * nx + (a[1] - around[i][1]) * ny - margin;
                        const float db = (b[0] - around[i][0]) * nx + (b[1] - around[i][1]) * ny - margin;
                        if (da <= 0) {
                            cut[kept][0] = a[0];
                            cut[kept++][1] = a[1];
                        }
                        if ((da <= 0) != (db <= 0)) {
                            const float way = da / (da - db);
                            cut[kept][0] = a[0] + (b[0] - a[0]) * way;
                            cut[kept++][1] = a[1] + (b[1] - a[1]) * way;
                        }
                    }
                    if (kept < 3) { // (wholly outside what may be drawn)
                        m = 0;
                        break;
                    }
                    const float left = area(cut, kept);
                    if (left < size * 0.95f) { // (else not worth another triangle)
                        memcpy(shapeNow, cut, sizeof(cut));
                        m = kept;
                        size = left;
                    }
                }
                if (!m) {
                    break;
                }
            }
            shape.count = m;
            shape.first = static_cast<uint32_t>(m_corners.size());
            for (int i = 0; i < m; i++) {
                m_corners.push_back({shapeNow[i][0], shapeNow[i][1]});
            }
        }
        vertices += shape.count == 1 ? 3 : shape.count ? (shape.count - 2) * 3 : 0;
    }
    m_firstVertex[count] = vertices;
}

void Gpu::Draw(const Frame &frame) {
    if (!m_device || !frame.width || !frame.height || !Prepare(frame)) {
        return;
    }
    m_hudApplied = false;
    if (frame.resetSprites) {
        SDL_GPUCommandBuffer *clear = SDL_AcquireGPUCommandBuffer(m_device);
        for (SDL_GPUTexture *texture : {m_sprites[0], m_sprites[1], m_over[0], m_over[1], m_veil[0], m_veil[1]}) {
            SDL_GPUColorTargetInfo target{};
            target.texture = texture;
            target.load_op = SDL_GPU_LOADOP_CLEAR;
            target.store_op = SDL_GPU_STOREOP_STORE;
            SDL_EndGPURenderPass(SDL_BeginGPURenderPass(clear, &target, 1, nullptr));
        }
        SDL_SubmitGPUCommandBuffer(clear);
    }
    const uint32_t layerBytes = frame.width * frame.height * 4;
    LayOut(frame);
    const uint32_t vertexBytes = m_firstVertex.back() * static_cast<uint32_t>(sizeof(Vertex));
    const uint32_t vramBytes = kVramWidth * kVramHeight;
    const uint32_t backRows = std::min<uint32_t>(frame.height, 512);

    // Everything to upload goes through one transfer buffer: [vertices][VRAM snapshots][layers][window][back][colours]
    uint32_t offset = 0;
    auto reserve = [&](uint32_t size) {
        const uint32_t at = offset;
        offset += (size + 15) & ~15u;
        return at;
    };
    const uint32_t vertexAt = reserve(vertexBytes);
    std::vector<uint32_t> vramAt;
    for (size_t i = 0; i < frame.vram.size(); i++) {
        vramAt.push_back(reserve(vramBytes));
    }
    uint32_t layerAt[5];
    for (uint32_t &at : layerAt) {
        at = reserve(layerBytes);
    }
    const uint32_t windowAt = reserve(frame.width * frame.height);
    const uint32_t backAt = reserve(512 * 8);
    const uint32_t colorsAt = reserve(2048 * 4);
    const uint32_t vram2At = reserve(vramBytes);
    const uint32_t floorAt = reserve(512 * 8 * sizeof(float));
    if (offset > m_transferCapacity) {
        if (m_transfer) {
            SDL_ReleaseGPUTransferBuffer(m_device, m_transfer);
        }
        m_transferCapacity = offset + offset / 2;
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size = m_transferCapacity;
        m_transfer = SDL_CreateGPUTransferBuffer(m_device, &info);
    }
    if (vertexBytes > m_vertexCapacity) {
        if (m_vertices) {
            SDL_ReleaseGPUBuffer(m_device, m_vertices);
        }
        m_vertexCapacity = std::max<uint32_t>(vertexBytes * 2, 1024 * 6 * sizeof(Vertex));
        SDL_GPUBufferCreateInfo info{};
        info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        info.size = m_vertexCapacity;
        m_vertices = SDL_CreateGPUBuffer(m_device, &info);
    }
    auto *bytes = static_cast<uint8_t *>(SDL_MapGPUTransferBuffer(m_device, m_transfer, true));
    if (!bytes) {
        return;
    }

    auto *vertex = reinterpret_cast<Vertex *>(bytes + vertexAt);
    for (size_t at = 0; at < m_order.size(); at++) {
        const Quad &quad = frame.quads[m_order[at]];
        Vertex v{};
        memcpy(v.ab, quad.corner[0], sizeof(float) * 4);
        memcpy(v.cd, quad.corner[2], sizeof(float) * 4);
        memcpy(v.clip, quad.clip, sizeof(v.clip));
        memcpy(v.clipOut, quad.clipOut, sizeof(v.clipOut));
        v.tex[0] = quad.texture;
        v.tex[1] = quad.width | (static_cast<uint32_t>(quad.height) << 10) | (static_cast<uint32_t>(quad.lines) << 18);
        v.tex[2] = quad.mode | (static_cast<uint32_t>(quad.flags) << 16);
        v.tex[3] = quad.color;
        for (int i = 0; i < 4; i++) {
            v.gouraud[i] = quad.gouraud[i];
            v.nearness[i] = quad.nearness[i];
        }
        v.old[0] = quad.oldTexture;
        if (quad.flags & kQuadSpace && !quad.oldTexture) {
            memcpy(&v.old[0], &quad.pull, sizeof(float));
        }
        v.old[1] = quad.oldWidth | (static_cast<uint32_t>(quad.oldHeight) << 10) | (static_cast<uint32_t>(quad.oldFlags) << 18);
        v.old[2] = quad.oldColor;
        memcpy(&v.old[3], &quad.blend, sizeof(float));
        const Shape &shape = m_shapes[at];
        v.position[2] = shape.depth;
        const auto put = [&](float x, float y) {
            v.position[0] = x;
            v.position[1] = y;
            *vertex++ = v;
        };
        if (shape.count == 1) { // (the rest of the triangle is cut off by the shader)
            memcpy(v.clip, shape.around, sizeof(v.clip));
            const float x0 = shape.around[0], y0 = shape.around[1];
            put(x0, y0);
            put(x0 + (shape.around[2] - x0) * 2.1f + 2, y0);
            put(x0, y0 + (shape.around[3] - y0) * 2.1f + 2);
            continue;
        }
        for (uint32_t i = 2; i < shape.count; i++) {
            put(m_corners[shape.first][0], m_corners[shape.first][1]);
            put(m_corners[shape.first + i - 1][0], m_corners[shape.first + i - 1][1]);
            put(m_corners[shape.first + i][0], m_corners[shape.first + i][1]);
        }
    }
    for (size_t i = 0; i < frame.vram.size(); i++) {
        memcpy(bytes + vramAt[i], frame.vram[i].data(), std::min<size_t>(vramBytes, frame.vram[i].size()));
    }
    for (int i = 0; i < 5; i++) {
        memcpy(bytes + layerAt[i], frame.layers[i], layerBytes);
    }
    for (uint32_t i = 0; i < frame.width * frame.height; i++) {
        bytes[windowAt + i] = frame.spriteWindow[i] ? 255 : 0;
    }
    for (uint32_t row = 0; row < backRows; row++) { // (two columns: the back screen, the line colour screen)
        memcpy(bytes + backAt + row * 8, frame.back + row, 4);
        memcpy(bytes + backAt + row * 8 + 4, frame.lineColors + row, 4);
    }
    memcpy(bytes + colorsAt, frame.colors, 2048 * 4);
    memcpy(bytes + vram2At, frame.floor.vram, vramBytes);
    memcpy(bytes + floorAt, frame.floor.lines, 512 * 8 * sizeof(float));
    SDL_UnmapGPUTransferBuffer(m_device, m_transfer);

    float gain[3];
    const Backdrop *backdrop = frame.backdrops && !frame.effect ? m_backdrops.Find(frame, gain) : nullptr;
    if (backdrop && !ShowBackdrop(*backdrop)) {
        backdrop = nullptr;
    }
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(m_device);
    auto uploadTexture = [&](SDL_GPUCopyPass *pass, SDL_GPUTexture *texture, uint32_t at, uint32_t width, uint32_t height) {
        SDL_GPUTextureTransferInfo source{};
        source.transfer_buffer = m_transfer;
        source.offset = at;
        source.pixels_per_row = width;
        source.rows_per_layer = height;
        SDL_GPUTextureRegion region{};
        region.texture = texture;
        region.w = width;
        region.h = height;
        region.d = 1;
        SDL_UploadToGPUTexture(pass, &source, &region, true);
    };
    {
        SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(cmd);
        if (vertexBytes) {
            SDL_GPUTransferBufferLocation source{m_transfer, vertexAt};
            SDL_GPUBufferRegion region{m_vertices, 0, vertexBytes};
            SDL_UploadToGPUBuffer(pass, &source, &region, true);
        }
        for (int i = 0; i < 5; i++) {
            uploadTexture(pass, m_layers[i], layerAt[i], frame.width, frame.height);
        }
        uploadTexture(pass, m_window, windowAt, frame.width, frame.height);
        uploadTexture(pass, m_back, backAt, 2, 512);
        uploadTexture(pass, m_colors, colorsAt, 2048, 1);
        uploadTexture(pass, m_vram2, vram2At, kVramWidth, kVramHeight);
        uploadTexture(pass, m_floorLines, floorAt, 2, 512);
        SDL_EndGPUCopyPass(pass);
    }

    // The VDP1's work, in the order it happened
    static constexpr uint8_t kSpriteColorBits[16] = {11, 11, 11, 11, 10, 11, 10, 9, 7, 6, 6, 6, 8, 8, 8, 8}; // (compose.frag)
    const float vertexUniforms[4] = {static_cast<float>(m_spriteWidth), static_cast<float>(m_spriteHeight), 0, 0};
    const auto taken = [&](int c) { return Filters::byUse ? std::max(0.0f, -frame.colorOffset[0][c] / 255.0f) : 0.0f; };
    const float fragmentUniforms[8] = {static_cast<float>(m_scale), frame.smooth ? (Filters::byUse ? 2.0f : 1.0f) : 0.0f,
                                       static_cast<float>((1u << kSpriteColorBits[frame.spriteType & 15]) - 1), static_cast<float>(frame.spriteColorOffset),
                                       taken(0), taken(1), taken(2), 0};
    for (const Vdp1Event &event : frame.events) {
        if (event.kind == Vdp1Event::Kind::Swap) {
            std::swap(m_sprites[0], m_sprites[1]);
            std::swap(m_over[0], m_over[1]);
            std::swap(m_veil[0], m_veil[1]);
            continue;
        }
        const bool erase = event.kind == Vdp1Event::Kind::Erase, effect = event.kind == Vdp1Event::Kind::Effect;
        const bool shown = event.kind == Vdp1Event::Kind::Shown;
        if (!erase) {
            SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(cmd);
            uploadTexture(pass, m_vram, vramAt[event.vram], kVramWidth, kVramHeight);
            SDL_EndGPUCopyPass(pass);
        }
        if (!event.quadCount && !event.clear) {
            continue;
        }
        SDL_GPUColorTargetInfo targets[4] = {}, &target = targets[0];
        const int which = erase || shown ? 0 : 1;
        target.texture = effect ? m_effect : m_sprites[which];
        target.load_op = event.clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        target.store_op = SDL_GPU_STOREOP_STORE;
        targets[1] = targets[2] = targets[3] = target;
        targets[1].texture = effect ? m_effectNear : m_over[which];
        targets[2].texture = m_veil[which];
        targets[3].texture = m_spritesNear;
        SDL_GPUDepthStencilTargetInfo depth{};
        depth.texture = m_bodyDepth;
        depth.clear_depth = 0;
        depth.load_op = SDL_GPU_LOADOP_CLEAR;
        depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, targets, effect ? 2 : shown ? 4 : 3, shown ? &depth : nullptr);
        SDL_BindGPUGraphicsPipeline(pass, effect ? m_effectPipeline : shown ? m_quadNearPipeline : m_quadPipeline);
        const SDL_GPUBufferBinding binding{m_vertices, 0};
        SDL_BindGPUVertexBuffers(pass, 0, &binding, 1);
        const SDL_GPUTextureSamplerBinding samplers[2] = {{m_vram, m_nearest}, {m_colors, m_nearest}};
        SDL_BindGPUFragmentSamplers(pass, 0, samplers, 2);
        SDL_PushGPUVertexUniformData(cmd, 0, vertexUniforms, sizeof(vertexUniforms));
        SDL_PushGPUFragmentUniformData(cmd, 0, fragmentUniforms, sizeof(fragmentUniforms));
        // (in the order of the game's list: one draw for each run of opaque or of translucent quads)
        const uint32_t end = event.firstQuad + event.quadCount;
        auto way = [&](uint32_t i) { return Way(frame, event, frame.quads[i]); };
        int bound = 0;
        for (uint32_t from = event.firstQuad, to; from < end; from = to) {
            const int now = way(from);
            for (to = from + 1; to < end && way(to) == now;) {
                to++;
            }
            if (now != bound) {
                SDL_BindGPUGraphicsPipeline(pass, now & 2 ? (now & 1 ? m_bodyVeilPipeline : m_bodyPipeline)
                                                  : now ? (shown ? m_veilNearPipeline : m_veilPipeline) : shown ? m_quadNearPipeline : m_quadPipeline);
                bound = now;
            }
            SDL_DrawGPUPrimitives(pass, m_firstVertex[to] - m_firstVertex[from], 1, m_firstVertex[from], 0);
        }
        SDL_EndGPURenderPass(pass);
    }

    // The picture
    {
        ComposeUniforms uniforms{};
        uniforms.size[0] = static_cast<float>(frame.width);
        uniforms.size[1] = static_cast<float>(frame.height);
        uniforms.size[2] = static_cast<float>(m_spriteWidth * m_scale);
        uniforms.size[3] = static_cast<float>(m_spriteHeight * m_scale);
        uniforms.sprite[0] = static_cast<int32_t>(frame.spriteType);
        uniforms.sprite[1] = frame.spriteMixed;
        uniforms.sprite[2] = (frame.spriteWindowUsed ? 1 : 0) | (frame.spriteWindowEnabled ? 2 : 0) |
                             (frame.spriteWindowInverted ? 4 : 0) | (frame.spritesEnabled ? 8 : 0);
        for (int i = 1; i < 5; i++) { // (a layer with nothing in it is not even looked at: compose.frag)
            const uint32_t *dots = frame.layers[i];
            uint32_t any = 0;
            for (uint32_t k = 0; k < frame.width * frame.height; k++) {
                any |= dots[k];
            }
            uniforms.sprite[2] |= (any >> 24) ? 0 : 128 << i;
        }
        uniforms.sprite[3] = static_cast<int32_t>(frame.spriteColorOffset);
        for (int i = 0; i < 4; i++) {
            uniforms.priLow[i] = frame.spritePriorities[i];
            uniforms.priHigh[i] = frame.spritePriorities[i + 4];
        }
        for (int i = 0; i < 7; i++) {
            uniforms.misc[0] |= frame.shadow[i] ? 1 << i : 0;
        }
        for (int i = 0; i < 7; i++) {
            for (int c = 0; c < 3; c++) {
                uniforms.colorOffset[i][c] = frame.colorOffset[i][c] / 255.0f;
            }
        }
        const Frame::Floor &floor = frame.floor;
        uniforms.floor[0] = static_cast<int32_t>(floor.lineCount);
        uniforms.floor[1] = static_cast<int32_t>(floor.dots);
        uniforms.floor[2] = (floor.fourCell ? 1 : 0) | (floor.twoWord ? 2 : 0) | (floor.extended ? 4 : 0) | (floor.colors256 ? 8 : 0) |
                            (floor.transparency ? 16 : 0) | (floor.priorityPerCharacter ? 32 : 0) | (floor.specialPriority ? 64 : 0) |
                            (floor.over << 8) | (floor.pageShiftH << 12) | (floor.pageShiftV << 13);
        uniforms.floor[3] = floor.priority;
        uniforms.floorMore[0] = static_cast<int32_t>(floor.colorOffset);
        uniforms.floorMore[1] = static_cast<int32_t>(floor.moreNumber);
        uniforms.floorMore[2] = static_cast<int32_t>(floor.morePalette);
        uniforms.floorMore[3] = floor.access;
        memcpy(uniforms.floorPlanes, floor.planes, sizeof(uniforms.floorPlanes));
        uniforms.calc[0] = static_cast<int32_t>(frame.calcEnable);
        uniforms.calc[1] = (frame.calcAdd ? 1 : 0) | (frame.calcRatioOfSecond ? 2 : 0) | static_cast<int32_t>(frame.calcLine << 8);
        uniforms.calc[2] = frame.calcSpriteCondition;
        uniforms.calc[3] = frame.calcSpritePriority;
        for (int i = 0; i < 8; i++) {
            uniforms.calcRatio[i >> 2][i & 3] = i < 7 ? frame.calcRatio[i] : frame.smooth ? (Filters::byUse ? 2 : 1) : 0; // (the last: smoother layers; 2: the rotation screen too)
            uniforms.calcSpriteRatio[i >> 2][i & 3] = frame.calcSpriteRatio[i];
        }
        // (several samples a pixel when the VDP1's target has more pixels than the output shows)
        const uint32_t samples = std::clamp<uint32_t>((m_spriteHeight * m_scale + m_outputHeight / 2) / m_outputHeight, 1, 4);
        uniforms.misc[0] |= frame.levelDepth ? INT32_MIN : 0; // (compose.frag, `late`)
        uniforms.misc[1] = static_cast<int32_t>(samples);
        uniforms.misc[2] = static_cast<int32_t>(frame.blankSides);
        uniforms.misc[3] = frame.effect ? frame.nbg1Priority : 0;

        if (frame.fogEnd > 0) {
            float color[3];
            Backdrops::Horizon(frame, color);
            std::copy(color, color + 3, uniforms.fog);
            uniforms.fog[3] = frame.fogEnd;
            uniforms.fogMore[0] = frame.fogStart;
            uniforms.fogMore[1] = frame.fogDensity;
            uniforms.fogMore[2] = frame.fogWhole > 0 ? frame.fogWhole : frame.fogEnd;
            uniforms.fogMore[3] = frame.fogMost;
            const Frame::Mist &mist = frame.mist;
            if (mist.density > 0 && mist.focal > 0 && !mist.ground.empty()) {
                const float *c = mist.camera;
                // (none before a black sky: it would only put out the stars)
                const float light = color[0] * 0.3f + color[1] * 0.59f + color[2] * 0.11f;
                const float set[4] = {mist.start, mist.density * std::clamp((light - 0.1f) / 0.1f, 0.0f, 1.0f), mist.height, mist.time};
                std::copy(set, set + 4, uniforms.mist);
                for (int axis = 0; axis < 3; axis++) {
                    uniforms.mistEye[axis] = -(c[axis] * c[3] + c[4 + axis] * c[7] + c[8 + axis] * c[11]);
                    uniforms.mistAcross[axis] = c[axis];
                    uniforms.mistDown[axis] = c[4 + axis];
                    uniforms.mistAhead[axis] = c[8 + axis];
                }
                // (the eight nearest that are not behind, the nearest first)
                std::vector<std::pair<float, const std::array<float, 7> *>> clouds;
                for (const auto &cloud : mist.clouds) {
                    const float ahead = c[8] * cloud[0] + c[9] * cloud[1] + c[10] * cloud[2] + c[11];
                    if (ahead > -300) {
                        clouds.push_back({ahead, &cloud});
                    }
                }
                std::sort(clouds.begin(), clouds.end());
                for (size_t i = 0; i < std::min<size_t>(clouds.size(), 8); i++) {
                    const auto &cloud = *clouds[i].second;
                    const float place[2][4] = {{cloud[0], cloud[1], cloud[2], cloud[5]}, {cloud[3], cloud[4], cloud[6], 0}};
                    memcpy(uniforms.cloud[i], place, sizeof(place));
                }
                uniforms.mistEye[3] = mist.focal;
                uniforms.mistAcross[3] = mist.center[0] + 0.5f;
                uniforms.mistDown[3] = mist.center[1] + 0.5f;
                // The ground's height at each distance: that of the places about there, the most those in view
                for (int i = 0; i < 32; i++) {
                    const float z = frame.fogEnd * static_cast<float>(i) / 31.0f, wide = 300 + z * 0.12f;
                    double sum = 0, weight = 0;
                    for (const auto &g : mist.ground) {
                        const float gx = c[0] * g[0] + c[1] * g[1] + c[2] * g[2] + c[3], gz = c[8] * g[0] + c[9] * g[1] + c[10] * g[2] + c[11];
                        const double aside = gx / (900 + 0.6 * std::fabs(gz)), off = (gz - z) / wide;
                        // (never quite nothing, so that where no place is near the nearest ones decide)
                        const double w = std::exp(-aside * aside) * (std::exp(-off * off) + 1e-4 / (1 + off * off)) + 1e-12;
                        sum += w * g[1];
                        weight += w;
                    }
                    uniforms.mistGround[i >> 2][i & 3] = static_cast<float>(sum / weight);
                }
            }
        }
        if (backdrop) {
            uniforms.backdrop[0] = backdrop->top;
            uniforms.backdrop[1] = backdrop->bottom;
            uniforms.backdrop[2] = backdrop->period;
            uniforms.backdrop[3] = backdrop->mirror;
            std::copy(gain, gain + 3, uniforms.backdropGain);
            uniforms.backdropGain[3] = 1;
        }
        SDL_GPUColorTargetInfo target{};
        target.texture = m_output;
        target.load_op = SDL_GPU_LOADOP_DONT_CARE;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(pass, m_composePipeline);
        const SDL_GPUTextureSamplerBinding samplers[16] = {
            {m_sprites[0], m_nearest}, {m_colors, m_nearest},    {m_layers[0], m_nearest},  {m_layers[1], m_nearest},
            {m_layers[2], m_nearest},  {m_layers[3], m_nearest}, {m_layers[4], m_nearest},  {m_window, m_nearest},
            {m_back, m_nearest},       {m_vram2, m_nearest},     {m_floorLines, m_nearest},
            {backdrop ? m_backdrop : m_effect, backdrop ? m_across : m_nearest}, {m_effectNear, m_nearest}, {m_spritesNear, m_nearest},
            {m_over[0], m_nearest},    {m_veil[0], m_nearest},
        };
        SDL_BindGPUFragmentSamplers(pass, 0, samplers, 16);
        SDL_PushGPUFragmentUniformData(cmd, 0, &uniforms, sizeof(uniforms));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
    }
    DrawSnow(frame, cmd);
    // (without a window nothing makes the program wait for the GPU: pictures would pile up in memory, gigabytes of them)
    if (++m_unshown >= 3) {
        m_unshown = 0;
        if (SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd)) {
            SDL_WaitForGPUFences(m_device, true, &fence, 1);
            SDL_ReleaseGPUFence(m_device, fence);
        }
    } else {
        SDL_SubmitGPUCommandBuffer(cmd);
    }
}

// Falling snow over the picture just made (snow.vert): two boxes of flakes, a small one near the eye and a large one
void Gpu::DrawSnow(const Frame &frame, SDL_GPUCommandBuffer *cmd) {
    const Frame::Mist &mist = frame.mist;
    if (!m_snowPipeline || mist.snow <= 0 || mist.focal <= 0 || frame.fogEnd <= 0) {
        m_snowed = false;
        return;
    }
    const auto eye = [](const float *c, int axis) { return -(c[axis] * c[3] + c[4 + axis] * c[7] + c[8 + axis] * c[11]); };
    const float *now = mist.camera, *before = m_snowBefore;
    float apart = 0, turned = 0;
    for (int axis = 0; axis < 3; axis++) {
        const float d = eye(now, axis) - eye(before, axis);
        apart += d * d;
        turned += now[8 + axis] * before[8 + axis];
    }
    const float passed = mist.time - m_snowTime;
    if (!m_snowed || apart > 60 * 60 || turned < 0.95f || passed < 0 || passed > 0.1f) { // (another shot)
        before = now;
    }
    SDL_GPUColorTargetInfo target{};
    target.texture = m_output;
    target.load_op = SDL_GPU_LOADOP_LOAD;
    target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, m_snowPipeline);
    const SDL_GPUTextureSamplerBinding samplers[2] = {{m_sprites[0], m_nearest}, {m_spritesNear, m_nearest}};
    SDL_BindGPUFragmentSamplers(pass, 0, samplers, 2);
    const float fragment[8] = {frame.colorOffset[1][0] / 255.0f, frame.colorOffset[1][1] / 255.0f, frame.colorOffset[1][2] / 255.0f, 0,
                               static_cast<float>(m_outputWidth), static_cast<float>(m_outputHeight), 0, 0};
    SDL_PushGPUFragmentUniformData(cmd, 0, fragment, sizeof(fragment));
    static constexpr struct { float side, flake, strong; uint32_t count; } kBoxes[2] = {{900, 1.5f, 0.95f, 16000}, {300, 0.8f, 0.95f, 5000}};
    for (const auto &box : kBoxes) {
        float vertex[11][4] = {};
        const float *cameras[2] = {now, before};
        for (int c = 0; c < 2; c++) {
            for (int axis = 0; axis < 3; axis++) {
                vertex[c * 4][axis] = eye(cameras[c], axis);
                for (int row = 0; row < 3; row++) {
                    vertex[c * 4 + 1 + row][axis] = cameras[c][row * 4 + axis];
                }
            }
        }
        vertex[0][3] = mist.focal;
        vertex[1][3] = mist.center[0] + 0.5f;
        vertex[2][3] = mist.center[1] + 0.5f;
        vertex[3][3] = box.side;
        vertex[4][3] = box.flake;
        static constexpr double kWind[3] = {26, 62, 15}; // (units a second; y grows downwards)
        for (int axis = 0; axis < 3; axis++) {
            vertex[8][axis] = static_cast<float>(std::fmod(kWind[axis] * mist.time, box.side * 3.0));
            vertex[9][axis] = before == now ? 0.0f : static_cast<float>(kWind[axis] * passed);
        }
        vertex[9][3] = std::fmod(mist.time, 6000.0f);
        vertex[10][0] = static_cast<float>(frame.width);
        vertex[10][1] = static_cast<float>(frame.height);
        vertex[10][2] = static_cast<float>(m_outputHeight) / static_cast<float>(frame.height);
        vertex[10][3] = box.strong;
        SDL_PushGPUVertexUniformData(cmd, 0, vertex, sizeof(vertex));
        SDL_DrawGPUPrimitives(pass, static_cast<Uint32>(static_cast<float>(box.count) * std::min(mist.snow, 1.0f)) * 6, 1, 0, 0);
    }
    SDL_EndGPURenderPass(pass);
    std::copy(now, now + 12, m_snowBefore);
    m_snowTime = mist.time;
    m_snowed = true;
}

// The picture of a backdrop, made ready to show
bool Gpu::ShowBackdrop(const Backdrop &backdrop) {
    if (m_backdropShown == &backdrop) {
        return m_backdrop != nullptr;
    }
    m_backdropShown = &backdrop;
    if (getenv("SATRECOMP_FONDS_DIT")) { // (debugging aid)
        fprintf(stderr, "backdrop: %s\n", backdrop.name.c_str());
    }
    if (m_backdrop) {
        SDL_WaitForGPUIdle(m_device);
        Release(m_backdrop);
        m_backdrop = nullptr;
    }
    std::vector<uint8_t> pixels;
    if (!backdrop.Pixels(pixels)) {
        return false;
    }
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = backdrop.width;
    info.height = backdrop.height;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    SDL_GPUTexture *texture = SDL_CreateGPUTexture(m_device, &info);
    SDL_GPUTransferBufferCreateInfo way{};
    way.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    way.size = static_cast<uint32_t>(pixels.size());
    SDL_GPUTransferBuffer *buffer = SDL_CreateGPUTransferBuffer(m_device, &way);
    void *bytes = buffer ? SDL_MapGPUTransferBuffer(m_device, buffer, false) : nullptr;
    if (texture && bytes) {
        memcpy(bytes, pixels.data(), pixels.size());
        SDL_UnmapGPUTransferBuffer(m_device, buffer);
        SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(m_device);
        SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureTransferInfo source{};
        source.transfer_buffer = buffer;
        source.pixels_per_row = backdrop.width;
        source.rows_per_layer = backdrop.height;
        SDL_GPUTextureRegion region{};
        region.texture = texture;
        region.w = backdrop.width;
        region.h = backdrop.height;
        region.d = 1;
        SDL_UploadToGPUTexture(pass, &source, &region, false);
        SDL_EndGPUCopyPass(pass);
        SDL_SubmitGPUCommandBuffer(cmd);
        m_backdrop = texture;
    } else {
        Release(texture);
    }
    if (buffer) {
        SDL_ReleaseGPUTransferBuffer(m_device, buffer);
    }
    return m_backdrop != nullptr;
}

bool Gpu::Download(SDL_GPUTexture *texture, uint32_t width, uint32_t height, uint32_t bytesPerPixel, void *out) {
    const uint32_t size = width * height * bytesPerPixel;
    if (size > m_downloadCapacity) {
        if (m_download) {
            SDL_ReleaseGPUTransferBuffer(m_device, m_download);
        }
        m_downloadCapacity = size;
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        info.size = size;
        m_download = SDL_CreateGPUTransferBuffer(m_device, &info);
    }
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(m_device);
    SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion region{};
    region.texture = texture;
    region.w = width;
    region.h = height;
    region.d = 1;
    SDL_GPUTextureTransferInfo destination{};
    destination.transfer_buffer = m_download;
    destination.pixels_per_row = width;
    destination.rows_per_layer = height;
    SDL_DownloadFromGPUTexture(pass, &region, &destination);
    SDL_EndGPUCopyPass(pass);
    SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (!fence) {
        return false;
    }
    SDL_WaitForGPUFences(m_device, true, &fence, 1);
    SDL_ReleaseGPUFence(m_device, fence);
    const void *data = SDL_MapGPUTransferBuffer(m_device, m_download, false);
    if (!data) {
        return false;
    }
    memcpy(out, data, size);
    SDL_UnmapGPUTransferBuffer(m_device, m_download);
    return true;
}

bool Gpu::Read(std::vector<uint32_t> &pixels) {
    if (!m_output) {
        return false;
    }
    pixels.resize(static_cast<size_t>(m_outputWidth) * m_outputHeight);
    return Download(m_output, m_outputWidth, m_outputHeight, 4, pixels.data());
}

bool Gpu::ReadSprites(std::vector<uint16_t> &words, uint32_t &width, uint32_t &height) {
    if (!m_sprites[0]) {
        return false;
    }
    width = m_spriteWidth * m_scale;
    height = m_spriteHeight * m_scale;
    words.resize(static_cast<size_t>(width) * height);
    return Download(m_sprites[0], width, height, 2, words.data());
}

void Gpu::SetOverlay(const uint32_t *pixels, uint32_t width, uint32_t height) {
    if (!m_device || !width || !height) {
        return;
    }
    if (!m_overlay || width != m_overlayWidth || height != m_overlayHeight) {
        Release(m_overlay);
        m_overlay = Texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, width, height, false);
        m_overlayWidth = width;
        m_overlayHeight = height;
        if (!m_overlay) {
            return;
        }
    }
    const uint32_t size = width * height * 4;
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    info.size = size;
    SDL_GPUTransferBuffer *transfer = SDL_CreateGPUTransferBuffer(m_device, &info);
    if (!transfer) {
        return;
    }
    if (void *bytes = SDL_MapGPUTransferBuffer(m_device, transfer, false)) {
        memcpy(bytes, pixels, size);
        SDL_UnmapGPUTransferBuffer(m_device, transfer);
        SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(m_device);
        SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureTransferInfo source{};
        source.transfer_buffer = transfer;
        source.pixels_per_row = width;
        source.rows_per_layer = height;
        SDL_GPUTextureRegion region{};
        region.texture = m_overlay;
        region.w = width;
        region.h = height;
        region.d = 1;
        SDL_UploadToGPUTexture(pass, &source, &region, false);
        SDL_EndGPUCopyPass(pass);
        SDL_SubmitGPUCommandBuffer(cmd);
        m_overlayShown = true;
    }
    SDL_ReleaseGPUTransferBuffer(m_device, transfer);
}

void Gpu::SetHudLayer(const uint32_t *pixels, uint32_t width, uint32_t height) {
    if (!m_device || !m_hudPipeline || !width || !height) {
        return;
    }
    if (!m_hud || width != m_hudWidth || height != m_hudHeight) {
        Release(m_hud);
        m_hud = Texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, width, height, false);
        m_hudWidth = width;
        m_hudHeight = height;
        if (!m_hud) {
            m_hudShown = false;
            return;
        }
    }
    const uint32_t size = width * height * 4;
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    info.size = size;
    SDL_GPUTransferBuffer *transfer = SDL_CreateGPUTransferBuffer(m_device, &info);
    if (!transfer) {
        return;
    }
    if (void *bytes = SDL_MapGPUTransferBuffer(m_device, transfer, false)) {
        memcpy(bytes, pixels, size);
        SDL_UnmapGPUTransferBuffer(m_device, transfer);
        SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(m_device);
        SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureTransferInfo source{};
        source.transfer_buffer = transfer;
        source.pixels_per_row = width;
        source.rows_per_layer = height;
        SDL_GPUTextureRegion region{};
        region.texture = m_hud;
        region.w = width;
        region.h = height;
        region.d = 1;
        SDL_UploadToGPUTexture(pass, &source, &region, false);
        SDL_EndGPUCopyPass(pass);
        SDL_SubmitGPUCommandBuffer(cmd);
        m_hudShown = true;
        m_hudChanged = true;
    }
    SDL_ReleaseGPUTransferBuffer(m_device, transfer);
}

// Blends the readout into the output: once for each picture drawn, and again when the readout changes
// while the picture stays (the game stopped, a note)
void Gpu::ApplyHud() {
    if (!m_output || !m_hudPipeline || (m_hudApplied && !m_hudChanged) || (!m_hudApplied && !m_hudShown)) {
        m_hudChanged = false;
        return;
    }
    const bool again = m_hudApplied; // (the readout that is on the picture is not the one to show any more)
    m_hudApplied = true;
    m_hudChanged = false;
    if (!m_plain || m_plainWidth != m_outputWidth || m_plainHeight != m_outputHeight) {
        if (again) {
            return; // (no picture without the readout was kept: the next one drawn will be right)
        }
        Release(m_plain);
        m_plain = Texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, m_outputWidth, m_outputHeight, true);
        m_plainWidth = m_outputWidth;
        m_plainHeight = m_outputHeight;
        if (!m_plain) {
            return;
        }
    }
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(m_device);
    {
        SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureLocation from{}, to{};
        from.texture = again ? m_plain : m_output;
        to.texture = again ? m_output : m_plain;
        SDL_CopyGPUTextureToTexture(copy, &from, &to, m_outputWidth, m_outputHeight, 1, false);
        SDL_EndGPUCopyPass(copy);
    }
    if (m_hudShown && m_hud) {
        SDL_GPUColorTargetInfo target{};
        target.texture = m_output;
        target.load_op = SDL_GPU_LOADOP_LOAD;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(pass, m_hudPipeline);
        const SDL_GPUTextureSamplerBinding sampler{m_hud, m_linear};
        SDL_BindGPUFragmentSamplers(pass, 0, &sampler, 1);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
    }
    SDL_SubmitGPUCommandBuffer(cmd);
}

bool Gpu::Upload(SDL_GPUTexture *&texture, uint32_t &textureWidth, uint32_t &textureHeight, const uint32_t *pixels, uint32_t width,
                 uint32_t height) {
    if (!texture || width != textureWidth || height != textureHeight) {
        Release(texture);
        texture = Texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, width, height, false);
        textureWidth = width;
        textureHeight = height;
        if (!texture) {
            return false;
        }
    }
    const uint32_t size = width * height * 4;
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    info.size = size;
    SDL_GPUTransferBuffer *transfer = SDL_CreateGPUTransferBuffer(m_device, &info);
    if (!transfer) {
        return false;
    }
    bool done = false;
    if (void *bytes = SDL_MapGPUTransferBuffer(m_device, transfer, false)) {
        memcpy(bytes, pixels, size);
        SDL_UnmapGPUTransferBuffer(m_device, transfer);
        SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(m_device);
        SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureTransferInfo source{};
        source.transfer_buffer = transfer;
        source.pixels_per_row = width;
        source.rows_per_layer = height;
        SDL_GPUTextureRegion region{};
        region.texture = texture;
        region.w = width;
        region.h = height;
        region.d = 1;
        SDL_UploadToGPUTexture(pass, &source, &region, false);
        SDL_EndGPUCopyPass(pass);
        SDL_SubmitGPUCommandBuffer(cmd);
        done = true;
    }
    SDL_ReleaseGPUTransferBuffer(m_device, transfer);
    return done;
}

void Gpu::SetWindowLayer(const uint32_t *pixels, uint32_t width, uint32_t height) {
    m_windowLayerShown = m_device && pixels && width && height &&
                         Upload(m_windowLayer, m_windowLayerWidth, m_windowLayerHeight, pixels, width, height);
}

void Gpu::DrawWindowLayer(SDL_GPUCommandBuffer *cmd, SDL_Window *window, SDL_GPUTexture *swapchain) {
    if (!m_windowLayerShown || !m_windowLayer || !m_linear) {
        return;
    }
    const SDL_GPUTextureFormat format = SDL_GetGPUSwapchainTextureFormat(m_device, window);
    if (!m_windowLayerPipeline || format != m_windowLayerFormat) {
        if (m_windowLayerPipeline) {
            SDL_ReleaseGPUGraphicsPipeline(m_device, m_windowLayerPipeline);
            m_windowLayerPipeline = nullptr;
        }
        m_windowLayerFormat = format;
        SDL_GPUShader *vertex = SATRECOMP_SHADER(SDL_GPU_SHADERSTAGE_VERTEX, screen_vert, 0, 0);
        SDL_GPUShader *fragment = SATRECOMP_SHADER(SDL_GPU_SHADERSTAGE_FRAGMENT, hud_frag, 1, 0);
        if (vertex && fragment) {
            // (premultiplied: the layer's colour as it is, over what is left of the window's)
            SDL_GPUColorTargetDescription target{};
            target.format = format;
            target.blend_state.enable_blend = true;
            target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
            target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
            SDL_GPUGraphicsPipelineCreateInfo info{};
            info.vertex_shader = vertex;
            info.fragment_shader = fragment;
            info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
            info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.rasterizer_state.enable_depth_clip = true; // (no depth clamping: CreateDevice)
            info.target_info.color_target_descriptions = &target;
            info.target_info.num_color_targets = 1;
            m_windowLayerPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info);
            if (!m_windowLayerPipeline) {
                fprintf(stderr, "video: window layer: %s\n", SDL_GetError());
            }
        }
        if (vertex) {
            SDL_ReleaseGPUShader(m_device, vertex);
        }
        if (fragment) {
            SDL_ReleaseGPUShader(m_device, fragment);
        }
    }
    if (!m_windowLayerPipeline) {
        return;
    }
    SDL_GPUColorTargetInfo target{};
    target.texture = swapchain;
    target.load_op = SDL_GPU_LOADOP_LOAD;
    target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, m_windowLayerPipeline);
    const SDL_GPUTextureSamplerBinding sampler{m_windowLayer, m_linear};
    SDL_BindGPUFragmentSamplers(pass, 0, &sampler, 1);
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
}

bool Gpu::ReadShown(std::vector<uint32_t> &pixels) {
    ApplyHud();
    return Read(pixels);
}

bool Gpu::StartRead(Reading &reading) {
    reading = {};
    if (!m_output) {
        return false;
    }
    ApplyHud();
    const int slot = m_nextReading;
    m_nextReading ^= 1;
    const uint32_t size = m_outputWidth * m_outputHeight * 4;
    if (size > m_readingCapacity[slot]) {
        if (m_readings[slot]) {
            SDL_ReleaseGPUTransferBuffer(m_device, m_readings[slot]);
        }
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        info.size = size;
        m_readings[slot] = SDL_CreateGPUTransferBuffer(m_device, &info);
        m_readingCapacity[slot] = m_readings[slot] ? size : 0;
        if (!m_readings[slot]) {
            return false;
        }
    }
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(m_device);
    SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion region{};
    region.texture = m_output;
    region.w = m_outputWidth;
    region.h = m_outputHeight;
    region.d = 1;
    SDL_GPUTextureTransferInfo destination{};
    destination.transfer_buffer = m_readings[slot];
    destination.pixels_per_row = m_outputWidth;
    destination.rows_per_layer = m_outputHeight;
    SDL_DownloadFromGPUTexture(pass, &region, &destination);
    SDL_EndGPUCopyPass(pass);
    reading.fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    reading.slot = slot;
    reading.width = m_outputWidth;
    reading.height = m_outputHeight;
    return reading.fence != nullptr;
}

bool Gpu::FinishRead(Reading &reading, std::vector<uint32_t> &pixels) {
    if (!reading.fence) {
        return false;
    }
    // (a fence may be waited for on any thread: SDL_gpu.h)
    SDL_WaitForGPUFences(m_device, true, &reading.fence, 1);
    SDL_ReleaseGPUFence(m_device, reading.fence);
    reading.fence = nullptr;
    const void *data = SDL_MapGPUTransferBuffer(m_device, m_readings[reading.slot], false);
    if (!data) {
        return false;
    }
    pixels.resize(static_cast<size_t>(reading.width) * reading.height);
    memcpy(pixels.data(), data, pixels.size() * 4);
    SDL_UnmapGPUTransferBuffer(m_device, m_readings[reading.slot]);
    return true;
}

SDL_GPUDevice *CreateDevice(bool debug) {
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, debug);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN, false);
    SDL_GPUDevice *device = SDL_CreateGPUDeviceWithProperties(props);
    SDL_DestroyProperties(props);
    return device;
}

SDL_FRect FitPicture(int width, int height, float columns, float lines, float aspect, int scaling, int shape) {
    // The picture's shape: its own; with square pixels, as many times wider than tall as it has columns for
    // lines (352 x 224 is 11:7; interlaced 704 x 448 the same); or the window's
    if (shape == kShapeCrt) {
        // (the mode's columns all the picture's, the monitor giving it its shape; its lines one for one, in the middle of
        // a mode of more: a picture of 224 lines in one of 240, as a Saturn's signal has it)
        const float rows = lines > 300.0f ? lines / 2.0f : lines;
        SDL_FRect where{0, 0, static_cast<float>(width), static_cast<float>(height)};
        if (static_cast<float>(height) > rows && static_cast<float>(height) < 2.0f * rows) {
            where.h = rows;
            where.y = std::floor((static_cast<float>(height) - rows) / 2.0f);
        }
        return where;
    }
    const float window = height > 0 ? static_cast<float>(width) / static_cast<float>(height) : aspect;
    const float ratio = shape == 1 ? columns / lines : shape == 2 ? window : aspect;
    SDL_FRect where{};
    if (scaling == 1) {
        // (as many of the window's rows to one of the picture's as fits with the picture's width too)
        const int rows = static_cast<int>(lines > 300.0f ? lines / 2.0f : lines);
        for (int by = height / std::max(rows, 1); by >= 1; by--) {
            where.h = static_cast<float>(by * rows);
            where.w = shape == 2 ? static_cast<float>(width) : std::round(where.h * ratio);
            if (where.w <= static_cast<float>(width)) {
                where.x = std::floor((static_cast<float>(width) - where.w) / 2.0f);
                where.y = std::floor((static_cast<float>(height) - where.h) / 2.0f);
                return where;
            }
        }
    }
    where.w = std::min(static_cast<float>(width), std::round(static_cast<float>(height) * ratio));
    where.h = shape == 2 ? static_cast<float>(height) : std::round(where.w / ratio);
    where.x = std::floor((static_cast<float>(width) - where.w) / 2.0f);
    where.y = std::floor((static_cast<float>(height) - where.h) / 2.0f);
    return where;
}

SDL_FRect Gpu::Fit(int width, int height) const {
    if (m_shape == kShapeCrt && m_overlayShown && m_overlay) {
        // (on a CRT, a picture in place of the drawn one by its own lines: the menu's, or the CRT picture's test grid of the
        // mode's whole height)
        return FitPicture(width, height, static_cast<float>(m_overlayWidth), static_cast<float>(m_overlayHeight), m_aspect, m_scaling, m_shape);
    }
    return FitPicture(width, height, m_layerWidth ? static_cast<float>(m_layerWidth) : 352.0f,
                      m_layerHeight ? static_cast<float>(m_layerHeight) : 224.0f, m_aspect, m_scaling, m_shape);
}

void Gpu::SizeFor(int width, int height) {
    if (m_native || (m_scaling == 2 && m_fixedScale)) {
        // (the Saturn's own size, times the fixed resolution's when smoothed up: a shader takes it as it is)
        const uint32_t times = m_native ? 1 : m_fixedScale;
        const uint32_t lines = m_layerHeight ? m_layerHeight : 224;
        SetOutputSize(static_cast<uint32_t>(static_cast<float>(lines) * m_aspect + 0.5f) * times, lines * times);
        return;
    }
    SDL_FRect where = Fit(width, height);
    if (m_mostLines && where.h > static_cast<float>(m_mostLines) && m_shape != kShapeCrt) {
        where.w = std::round(where.w * static_cast<float>(m_mostLines) / where.h);
        where.h = static_cast<float>(m_mostLines);
    }
    SetOutputSize(static_cast<uint32_t>(where.w), static_cast<uint32_t>(where.h));
}

void Gpu::Present(SDL_Window *window) {
    m_unshown = 0;
    if (!(m_overlayShown && m_overlay)) {
        ApplyHud();
    }
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(m_device);
    SDL_GPUTexture *swapchain = nullptr;
    Uint32 width = 0, height = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window, &swapchain, &width, &height) || !swapchain) {
        SDL_SubmitGPUCommandBuffer(cmd);
        return;
    }
    // As SetFit says (as large as fits at the picture's shape, by default), black around it
    const SDL_FRect where = Fit(static_cast<int>(width), static_cast<int>(height));
    SizeFor(static_cast<int>(width), static_cast<int>(height));
    {
        SDL_GPUColorTargetInfo target{};
        target.texture = swapchain;
        target.clear_color = {0, 0, 0, 1};
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_EndGPURenderPass(SDL_BeginGPURenderPass(cmd, &target, 1, nullptr));
    }
    if (m_output) {
        const bool overlay = m_overlayShown && m_overlay;
        SDL_GPUBlitInfo blit{};
        blit.source.texture = overlay ? m_overlay : m_output;
        blit.source.w = overlay ? m_overlayWidth : m_outputWidth;
        blit.source.h = overlay ? m_overlayHeight : m_outputHeight;
        blit.destination.texture = swapchain;
        blit.destination.x = static_cast<Uint32>(where.x);
        blit.destination.y = static_cast<Uint32>(where.y);
        blit.destination.w = static_cast<Uint32>(where.w);
        blit.destination.h = static_cast<Uint32>(where.h);
        blit.load_op = SDL_GPU_LOADOP_LOAD;
        blit.filter = SDL_GPU_FILTER_LINEAR;
        SDL_BlitGPUTexture(cmd, &blit);
    }
    DrawWindowLayer(cmd, window, swapchain);
    SDL_SubmitGPUCommandBuffer(cmd);
}

} // namespace satrecomp::video
