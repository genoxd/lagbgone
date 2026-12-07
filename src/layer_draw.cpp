// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the effects layer (layer.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "layer.h"
#include "probe.h"
#include "skin.h"
#include "share.h"
namespace {
// The layer's shader constants: the pixel shader's c0 zero, c1 the texture factor, c2 ones and c3 halves; the vertex
// shader's c0 to c4 the transform and screen mapping, c5 to c9 the depth, fog and texture rows, c10 on the lighting
// and c53, c54 the depth texel offsets (layer_vertex_shader_build's comment has them all)
constexpr DWORD kLayerPixelZeroRegister = 0;
constexpr DWORD kLayerPixelFactorRegister = 1;
constexpr DWORD kLayerPixelOnesRegister = 2;
constexpr DWORD kLayerPixelHalvesRegister = 3;
constexpr DWORD kLayerTransformRegister = 0;
constexpr DWORD kLayerDepthFogRegister = 5;
constexpr DWORD kLayerLightingRegister = 10;
// the lighting block's rows from c10: the normal matrix (c10-c12), the global ambient (c13), the material's diffuse,
// ambient and emissive (c14-c16), whether each comes from the vertex colour (c17), world-view's columns (c18-c20)
constexpr int kLayerNormalMatrixRow = 0;
constexpr int kLayerGlobalAmbientRow = 3;
constexpr int kLayerMaterialDiffuseRow = 4;
constexpr int kLayerMaterialAmbientRow = 5;
constexpr int kLayerMaterialEmissiveRow = 6;
constexpr int kLayerColourSourceRow = 7;
constexpr int kLayerWorldViewRow = 8;
// c4, the transform block's last row: clip space to the layer's texture, (0.5, -0.5, 0, 1)
constexpr int kLayerScreenMappingRow = 4;
constexpr float kLayerScreenMapping[kFloatsPerConstant] = { 0.5f, -0.5f, 0.0f, 1.0f };
constexpr DWORD kLayerDepthTexelRegister = 53;
constexpr DWORD kLayerDepthTexelRows = 2;
constexpr float kLayerHalfTexel = 0.5f;
// the vertex format the layer reproduces: FVF 0x152, position, normal, diffuse, one coordinate set
constexpr DWORD kLayerVertexFormat = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1;
// a shader the client created has bit 0 of its handle set (a fixed-function format is even)
constexpr DWORD kClientVertexShaderBit = 1;
// D3DTSS_TEXCOORDINDEX: a texture coordinate generation mode (D3DTSS_TCI_*) in the high word (the count of
// D3DTSS_TEXTURETRANSFORMFLAGS is core.h's kTransformCountMask)
constexpr DWORD kLayerTexcoordGenerationBits = 0xFFFF0000;
// a D3DCOLOR's channels
constexpr unsigned kLayerColourRedShift = 16;
constexpr unsigned kLayerColourGreenShift = 8;
constexpr unsigned kLayerColourAlphaShift = 24;
constexpr DWORD kLayerColourChannelMask = 255;
constexpr float kLayerColourChannelMax = 255.0f;
// lagb_material is a D3DMATERIAL8 as floats
constexpr std::size_t kLayerMaterialDiffuse = offsetof(D3DMATERIAL8, Diffuse) / sizeof(float);
constexpr std::size_t kLayerMaterialAmbient = offsetof(D3DMATERIAL8, Ambient) / sizeof(float);
constexpr std::size_t kLayerMaterialEmissive = offsetof(D3DMATERIAL8, Emissive) / sizeof(float);
constexpr std::size_t kLayerColourRgbBytes = 3 * sizeof(float);
constexpr int kAxes = 3;  // x, y and z
// the state shared by a run of layer draws, the target bound; the client's values saved first
void layer_draw_setup(IDirect3DDevice8* device) {
    LayerSavedState& saved = layer_saved_state_;
    std::memset(&saved, 0, sizeof(saved));
    for (int state = 0; state < kLayerSavedRenderStateCount; ++state) {
        LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(
            device, kLayerSavedRenderStates[state], &saved.render_states[state]);
    }
    for (int depth_stage = 0; depth_stage < kLayerDepthStageCount; ++depth_stage) {
        for (int state = 0; state < kLayerDepthSampleStateCount; ++state) {
            LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(
                device,
                kLayerDepthStages[depth_stage],
                kLayerDepthSampleStates[state],
                &saved.depth_stage_states[depth_stage][state]);
        }
    }
    for (int stage = 0; stage < kLayerClientStages; ++stage) {
        for (int state = 0; state < kLayerSampleStateCount; ++state) {
            LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(
                device, stage, kLayerSampleStates[state], &saved.sample_states[stage][state]);
        }
    }
    // the stages whose textures the run changes: the client's two, then the depth stages (kLayerDepthStages)
    const DWORD stages[kLayerBoundTextures] = { 0, 1, 5, 2, 3 };
    for (int bound = 0; bound < kLayerBoundTextures; ++bound) {
        LAGB_ORIGINAL(GetTextureFn, kDeviceSlotGetTexture)(device, stages[bound], &saved.textures[bound]);
    }
    LAGB_ORIGINAL(TokenOutFn, kDeviceSlotGetVertexShader)(device, &saved.vertex_shader);
    LAGB_ORIGINAL(TokenOutFn, kDeviceSlotGetPixelShader)(device, &saved.pixel_shader);
    LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetPixelShaderConstant)(device, kLayerPixelZeroRegister, kLayerZeroRow, 1);
    for (int depth_stage = 0; depth_stage < kLayerDepthStageCount; ++depth_stage) {
        LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(
            device, kLayerDepthStages[depth_stage], layer_depth_texture_);
    }
    // a replay runs where the client may have these otherwise
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_ALPHABLENDENABLE, TRUE);
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_STENCILENABLE, FALSE);
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_ZWRITEENABLE, FALSE);
    {
        static const float ones[kFloatsPerConstant] = { 1, 1, 1, 1 };
        static const float halves[kFloatsPerConstant] = { 0.5f, 0.5f, 0.5f, 0.5f };
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetPixelShaderConstant)(device, kLayerPixelOnesRegister, ones, 1);
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetPixelShaderConstant)(device, kLayerPixelHalvesRegister, halves, 1);
        // c53, c54: half a depth texel (none at full size, where a layer pixel is one depth texel), the rounding margin
        float half_texel_u = (layer_depth_width_ && layer_width_ < layer_depth_width_)
            ? kLayerHalfTexel / static_cast<float>(layer_depth_width_)
            : 0.0f;
        float half_texel_v = (layer_depth_height_ && layer_height_ < layer_depth_height_)
            ? kLayerHalfTexel / static_cast<float>(layer_depth_height_)
            : 0.0f;
        float depth_texel_rows[kLayerDepthTexelRows * kFloatsPerConstant] = {
            half_texel_u, half_texel_v, 0, 0, -half_texel_u, -half_texel_v, kLayerDepthMargin, 0
        };
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(
            device, kLayerDepthTexelRegister, depth_texel_rows, kLayerDepthTexelRows);
    }
    // the depth texture is read texel for texel
    for (int depth_stage = 0; depth_stage < kLayerDepthStageCount; ++depth_stage) {
        const DWORD stage = kLayerDepthStages[depth_stage];
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
            device, stage, D3DTSS_MINFILTER, D3DTEXF_POINT);
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
            device, stage, D3DTSS_MAGFILTER, D3DTEXF_POINT);
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
            device, stage, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
            device, stage, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    }
}
// the client's state back, as the device held it at the setup
void layer_draw_teardown(IDirect3DDevice8* device) {
    LayerSavedState& saved = layer_saved_state_;
    for (int state = 0; state < kLayerSavedRenderStateCount; ++state) {
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
            device, kLayerSavedRenderStates[state], saved.render_states[state]);
    }
    for (int depth_stage = 0; depth_stage < kLayerDepthStageCount; ++depth_stage) {
        for (int state = 0; state < kLayerDepthSampleStateCount; ++state) {
            LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
                device,
                kLayerDepthStages[depth_stage],
                kLayerDepthSampleStates[state],
                saved.depth_stage_states[depth_stage][state]);
        }
    }
    for (int stage = 0; stage < kLayerClientStages; ++stage) {
        for (int state = 0; state < kLayerSampleStateCount; ++state) {
            LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
                device, stage, kLayerSampleStates[state], saved.sample_states[stage][state]);
        }
    }
    // the same stages as the setup's
    const DWORD stages[kLayerBoundTextures] = { 0, 1, 5, 2, 3 };
    for (int bound = 0; bound < kLayerBoundTextures; ++bound) {
        LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, stages[bound], saved.textures[bound]);
        if (saved.textures[bound]) {
            saved.textures[bound]->Release();
            saved.textures[bound] = nullptr;
        }
    }
    LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(device, saved.vertex_shader);
    LAGB_ORIGINAL(TokenFn, kDeviceSlotSetPixelShader)(device, saved.pixel_shader);
}
// one layer draw, the shared state set, from the client's stream as bound (record.off = the start vertex)
void layer_draw_issue(IDirect3DDevice8* device, const LayerDrawRecord& record) {
    LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(device, record.vertex_shader);
    LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(
        device, kLayerTransformRegister, record.transform_constants, kLayerTransformRows);
    LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(
        device, kLayerDepthFogRegister, record.depth_fog_constants, kLayerDepthFogRows);
    if (record.lit) {
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(
            device, kLayerLightingRegister, record.lighting_constants, kLayerLightingConstantRows);
    }
    LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetPixelShaderConstant)(
        device, kLayerPixelFactorRegister, record.factor, 1);
    LAGB_ORIGINAL(TokenFn, kDeviceSlotSetPixelShader)(device, record.pixel_shader);
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
        device, D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
    LAGB_ORIGINAL(DrawPrimitiveFn, kDeviceSlotDrawPrimitive)(
        device, record.primitive_type, record.start_vertex, record.primitive_count);
    // coverage: alpha = src.a + dst.a (1 - src.a)
    if (!record.additive) {
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
            device, D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_ALPHA);
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_SRCBLEND, D3DBLEND_ONE);
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        LAGB_ORIGINAL(DrawPrimitiveFn, kDeviceSlotDrawPrimitive)(
            device, record.primitive_type, record.start_vertex, record.primitive_count);
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_SRCBLEND, record.render_states[0]);
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_DESTBLEND, record.render_states[1]);
    }
    // a debug build's call census counts the layer's draws
    LAGB_DEBUG_ONLY(++lagb_fx3[kLayerCountDraws]);
    // a debug build's `fx dump` reads the buffer back only after a draw into it
    LAGB_DEBUG_ONLY(debug_effect_dump_count_draw());
    LAGB_DEBUG_ONLY(debug_census_layer_draw());
}
// The client's vertex shader: the layer's shader and declaration stand in for the fixed-function pipeline on FVF 0x152
// only. False: the layer leaves the draw to the client.
bool layer_vertex_format_taken(IDirect3DDevice8* device) {
    DWORD vertex_shader = cache_.vertex_shader_known ? cache_.vertex_shader : 0;
    if (!cache_.vertex_shader_known) {
        LAGB_ORIGINAL(TokenOutFn, kDeviceSlotGetVertexShader)(device, &vertex_shader);
    }
    if (vertex_shader & kClientVertexShaderBit) {
        return false;
    }
    if (vertex_shader != kLayerVertexFormat) {
        return false;
    }
    return true;
}
// a stage state as the device holds it: the cache when it knows, the device otherwise (and the cache told)
inline DWORD layer_stage_state(IDirect3DDevice8* device, DWORD stage, D3DTEXTURESTAGESTATETYPE type) {
    if (cache_.stage_state_known[stage][type]) {
        return cache_.stage_states[stage][type];
    }
    DWORD value = 0;
    if (SUCCEEDED(device->GetTextureStageState(stage, type, &value))) {
        cache_set_stage_state(stage, type, value);
    }
    return value;
}
// the two stages' textures, from the device into the cache where the cache does not know them
void layer_cache_stage_textures(IDirect3DDevice8* device) {
    for (int stage = 0; stage < kLayerClientStages; ++stage) {
        if (!cache_.texture_known[stage]) {
            IDirect3DBaseTexture8* texture = nullptr;
            if (SUCCEEDED(device->GetTexture(stage, &texture))) {
                cache_set_texture(stage, texture);
                if (texture) {
                    texture->Release();
                }
            }
        }
    }
}
// the cache corrected from the device on what the layer reads (state blocks the hooks cannot see)
void layer_cache_correct(IDirect3DDevice8* device) {
    static const D3DRENDERSTATETYPE kRenderStates[] = {
        D3DRS_SRCBLEND,
        D3DRS_DESTBLEND,
        D3DRS_BLENDOP,
        D3DRS_ALPHATESTENABLE,
        D3DRS_FOGENABLE,
        D3DRS_FOGTABLEMODE,
        D3DRS_FOGVERTEXMODE,
        D3DRS_TEXTUREFACTOR
    };
    for (const D3DRENDERSTATETYPE state : kRenderStates) {
        DWORD value = 0;
        LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(device, state, &value);
        if (cache_.render_state_known[state] && cache_.render_states[state] != value) {
            cache_set_render_state(state, value);
        }
    }
    static const D3DTEXTURESTAGESTATETYPE kStageStates[] = {
        D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2
    };
    for (int stage = 0; stage < kLayerClientStages; ++stage) {
        for (const D3DTEXTURESTAGESTATETYPE state : kStageStates) {
            DWORD value = 0;
            LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(device, stage, state, &value);
            if (cache_.stage_state_known[stage][state] && cache_.stage_states[stage][state] != value) {
                cache_set_stage_state(stage, state, value);
            }
        }
    }
    for (int stage = 0; stage < kLayerClientStages; ++stage) {
        IDirect3DBaseTexture8* texture = nullptr;
        if (SUCCEEDED(LAGB_ORIGINAL(GetTextureFn, kDeviceSlotGetTexture)(device, stage, &texture))) {
            if (cache_.texture_known[stage] && cache_.textures[stage] != texture) {
                cache_set_texture(stage, texture);
            }
            if (texture) {
                texture->Release();
            }
        }
    }
}
// one channel of one stage from its op and arguments
inline bool layer_stage_channel(LayerStageChannel& channel, DWORD operation, DWORD argument1, DWORD argument2) {
    channel = {};
    if (operation == D3DTOP_DISABLE) {
        return true;
    }
    // specular, temp: not reproduced
    if ((argument1 & D3DTA_SELECTMASK) > D3DTA_TFACTOR || (argument2 & D3DTA_SELECTMASK) > D3DTA_TFACTOR) {
        return false;
    }
    if (operation >= D3DTOP_MODULATE && operation <= D3DTOP_MODULATE4X) {
        channel.operation = kLayerChannelModulate;
        channel.first = argument1 & D3DTA_SELECTMASK;
        channel.second = argument2 & D3DTA_SELECTMASK;
        channel.first_modifiers = layer_argument_modifiers(argument1);
        channel.second_modifiers = layer_argument_modifiers(argument2);
        channel.shift = operation - D3DTOP_MODULATE;
        return true;
    }
    if (operation == D3DTOP_SELECTARG1) {
        channel.operation = kLayerChannelSelect;
        channel.first = argument1 & D3DTA_SELECTMASK;
        channel.first_modifiers = layer_argument_modifiers(argument1);
        return true;
    }
    if (operation == D3DTOP_SELECTARG2) {
        channel.operation = kLayerChannelSelect;
        channel.first = argument2 & D3DTA_SELECTMASK;
        channel.first_modifiers = layer_argument_modifiers(argument2);
        return true;
    }
    return false;
}
// The two stages as the device holds them (the cache when it knows, the device otherwise). Stage 0 is a modulate or a
// select over diffuse (CURRENT at stage 0), texture and factor; stage 1 a modulate of CURRENT by one of those, or
// disabled; the alpha side must name the same arguments. A stage that names a texture with none bound yields nothing,
// as the pipeline does: the draw is skipped. Anything else is left to the usual path. stage0_colour_operation: stage
// 0's colour op, not disabled. True: the two stages' channels are in the description and the layer reproduces them (a
// third stage is layer_third_stage_enabled's test).
bool layer_describe_stages(
    IDirect3DDevice8* device, DWORD stage0_colour_operation, LayerStageDescription& description) {
    bool reproduced = layer_stage_channel(
        description.channels[0][kLayerColourChannel],
        stage0_colour_operation,
        layer_stage_state(device, 0, D3DTSS_COLORARG1),
        layer_stage_state(device, 0, D3DTSS_COLORARG2))
        && layer_stage_channel(
            description.channels[0][kLayerAlphaChannel],
            layer_stage_state(device, 0, D3DTSS_ALPHAOP),
            layer_stage_state(device, 0, D3DTSS_ALPHAARG1),
            layer_stage_state(device, 0, D3DTSS_ALPHAARG2));
    DWORD stage1_colour_operation = layer_stage_state(device, 1, D3DTSS_COLOROP);
    if (reproduced && stage1_colour_operation != D3DTOP_DISABLE) {
        reproduced = layer_stage_channel(
            description.channels[1][kLayerColourChannel],
            stage1_colour_operation,
            layer_stage_state(device, 1, D3DTSS_COLORARG1),
            layer_stage_state(device, 1, D3DTSS_COLORARG2))
            && layer_stage_channel(
                description.channels[1][kLayerAlphaChannel],
                layer_stage_state(device, 1, D3DTSS_ALPHAOP),
                layer_stage_state(device, 1, D3DTSS_ALPHAARG1),
                layer_stage_state(device, 1, D3DTSS_ALPHAARG2));
    }
    return reproduced;
}
// a third stage is on: the layer reproduces two
inline bool layer_third_stage_enabled(IDirect3DDevice8* device) {
    return layer_stage_state(device, 2, D3DTSS_COLOROP) != D3DTOP_DISABLE;
}
// the lighting and stage 1's transform flags and coordinate index, from the device into the cache where the cache does
// not know them, at every draw that reaches the stage tests (the test below reads stage 1 only for a draw that passed
// its other tests; skin_cache_complete reads all three from the cache)
void layer_cache_lighting_and_stage1(IDirect3DDevice8* device) {
    render_state_now(device, D3DRS_LIGHTING);
    layer_stage_state(device, 1, D3DTSS_TEXTURETRANSFORMFLAGS);
    layer_stage_state(device, 1, D3DTSS_TEXCOORDINDEX);
}
// stage 0's texture matrix (the cache when it knows, the device otherwise): the rows c8 and c9 that take (u, v, 1) to
// the stage's coordinates; left as they are when the matrix cannot be had
void layer_texture_matrix_rows(IDirect3DDevice8* device, float* row_u, float* row_v) {
    D3DMATRIX matrix;
    const float* values = cache_.transform_known[D3DTS_TEXTURE0] ? cache_.transforms[D3DTS_TEXTURE0] : nullptr;
    if (!values && SUCCEEDED(device->GetTransform(D3DTS_TEXTURE0, &matrix))) {
        values = &matrix._11;
    }
    // the matrix's first column makes u and its second v, from its first three rows
    if (values) {
        row_u[0] = values[0 * kMatrixSide + 0];
        row_u[1] = values[1 * kMatrixSide + 0];
        row_u[2] = values[2 * kMatrixSide + 0];
        row_v[0] = values[0 * kMatrixSide + 1];
        row_v[1] = values[1 * kMatrixSide + 1];
        row_v[2] = values[2 * kMatrixSide + 1];
    }
}
// world-view-projection, columns into c0..c3; c4 the screen mapping; and world-view, rows, into world_view
void layer_world_view_projection(
    const float* world, const float* view, const float* projection, float* world_view, float* constants) {
    float world_view_projection[kMatrixFloats];
    for (int row = 0; row < kMatrixSide; ++row) {
        for (int column = 0; column < kMatrixSide; ++column) {
            float sum = 0;
            for (int term = 0; term < kMatrixSide; ++term) {
                sum += world[row * kMatrixSide + term] * view[term * kMatrixSide + column];
            }
            world_view[row * kMatrixSide + column] = sum;
        }
    }
    for (int row = 0; row < kMatrixSide; ++row) {
        for (int column = 0; column < kMatrixSide; ++column) {
            float sum = 0;
            for (int term = 0; term < kMatrixSide; ++term) {
                sum += world_view[row * kMatrixSide + term] * projection[term * kMatrixSide + column];
            }
            world_view_projection[row * kMatrixSide + column] = sum;
        }
    }
    for (int column = 0; column < kMatrixSide; ++column) {
        for (int row = 0; row < kMatrixSide; ++row) {
            constants[column * kFloatsPerConstant + row] = world_view_projection[row * kMatrixSide + column];
        }
    }
    std::memcpy(
        constants + kLayerScreenMappingRow * kFloatsPerConstant, kLayerScreenMapping, sizeof(kLayerScreenMapping));
}
// linear vertex fog, computed by the shader as the pipeline would for a vertex shader; table fog is the pipeline's own,
// per pixel. The three stay 0 without it; exponential and range fog are not reproduced.
void layer_vertex_fog(IDirect3DDevice8* device, float* fog_scale, float* fog_end, float* fog_flag) {
    if (render_state_now(device, D3DRS_FOGENABLE) && render_state_now(device, D3DRS_FOGTABLEMODE) == D3DFOG_NONE) {
        DWORD vertex_mode = render_state_now(device, D3DRS_FOGVERTEXMODE);
        if (vertex_mode == D3DFOG_LINEAR) {
            DWORD start_bits = render_state_now(device, D3DRS_FOGSTART);
            DWORD end_bits = render_state_now(device, D3DRS_FOGEND);
            float start;
            float end;
            std::memcpy(&start, &start_bits, sizeof(start));
            std::memcpy(&end, &end_bits, sizeof(end));
            if (end != start) {
                *fog_scale = 1.0f / (end - start);
                *fog_end = end;
                *fog_flag = 1;
            }
        }
        // the range fog state into the cache when it does not know it
        render_state_now(device, D3DRS_RANGEFOGENABLE);
    }
}
// the normal matrix: the 3x3 of world-view inverted, rows (the identity when it has no inverse)
void layer_normal_matrix(const float* world_view, float* normal) {
    const float* matrix = world_view;
    // the 3x3's elements by the letters of the textbook inverse: a b c / d e f / g h i
    float a = matrix[0 * kMatrixSide + 0];
    float b = matrix[0 * kMatrixSide + 1];
    float c = matrix[0 * kMatrixSide + 2];
    float d = matrix[1 * kMatrixSide + 0];
    float e = matrix[1 * kMatrixSide + 1];
    float f = matrix[1 * kMatrixSide + 2];
    float g = matrix[2 * kMatrixSide + 0];
    float h = matrix[2 * kMatrixSide + 1];
    float i = matrix[2 * kMatrixSide + 2];
    float determinant = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    float inverse_determinant = determinant != 0 ? 1.0f / determinant : 0.0f;
    normal[0] = (e * i - f * h) * inverse_determinant;
    normal[1] = (c * h - b * i) * inverse_determinant;
    normal[2] = (b * f - c * e) * inverse_determinant;
    normal[3] = (f * g - d * i) * inverse_determinant;
    normal[4] = (a * i - c * g) * inverse_determinant;
    normal[5] = (c * d - a * f) * inverse_determinant;
    normal[6] = (d * h - e * g) * inverse_determinant;
    normal[7] = (b * g - a * h) * inverse_determinant;
    normal[8] = (a * e - b * d) * inverse_determinant;
    if (determinant == 0) {
        normal[0] = normal[4] = normal[8] = 1;
        normal[1] = normal[2] = normal[3] = normal[5] = normal[6] = normal[7] = 0;
    }
}
// Light index, when it is on, into its four rows of the lighting constants (c21 + 4 index: direction towards the light
// or position in view space, diffuse, attenuation and range, ambient) and its type into types[index] (1 directional, 2
// point); a light that is off or cannot be read, and a directional light without a direction, leave them as they are.
void layer_light_constants(
    IDirect3DDevice8* device, int index, const float* view, float* constants, unsigned char* types) {
    BOOL enabled = 0;
    if (cache_.light_enabled_known[index]) {
        enabled = cache_.light_enabled[index];
    } else {
        LAGB_ORIGINAL(GetLightEnableFn, kDeviceSlotGetLightEnable)(device, index, &enabled);
    }
    if (!enabled) {
        return;
    }
    D3DLIGHT8 light;
    if (cache_.light_known[index]) {
        light = cache_.light[index];
    } else {
        std::memset(&light, 0, sizeof(light));
        if (FAILED(LAGB_ORIGINAL(GetLightFn, kDeviceSlotGetLight)(device, index, &light))) {
            return;
        }
    }
    // the light's rows: [0] its direction or position (rows itself), then these three
    enum { kLightDiffuseRow = 1, kLightAttenuationRow = 2, kLightAmbientRow = 3 };
    float* rows = constants + (
        kLayerFirstLightRegister - kLayerLightingRegister + kLayerLightRegisters * index) * kFloatsPerConstant;
    float* diffuse = rows + kLightDiffuseRow * kFloatsPerConstant;
    float* attenuation = rows + kLightAttenuationRow * kFloatsPerConstant;
    float* ambient = rows + kLightAmbientRow * kFloatsPerConstant;
    diffuse[0] = light.Diffuse.r;
    diffuse[1] = light.Diffuse.g;
    diffuse[2] = light.Diffuse.b;
    ambient[0] = light.Ambient.r;
    ambient[1] = light.Ambient.g;
    ambient[2] = light.Ambient.b;
    if (light.Type == D3DLIGHT_DIRECTIONAL) {
        // the direction into view space: the view matrix's 3x3
        float direction[kAxes];
        for (int axis = 0; axis < kAxes; ++axis) {
            direction[axis] = light.Direction.x * view[0 * kMatrixSide + axis]
                + light.Direction.y * view[1 * kMatrixSide + axis]
                + light.Direction.z * view[2 * kMatrixSide + axis];
        }
        float length_squared = direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2];
        if (length_squared <= 0) {
            return;
        }
        float inverse_length = 1.0f / std::sqrt(length_squared);
        rows[0] = -direction[0] * inverse_length;
        rows[1] = -direction[1] * inverse_length;
        rows[2] = -direction[2] * inverse_length;
        types[index] = kLayerLightDirectional;
    } else if (light.Type == D3DLIGHT_POINT) {
        // the position into view space: the view matrix's 3x3 and its translation row
        for (int axis = 0; axis < kAxes; ++axis) {
            rows[axis] = light.Position.x * view[0 * kMatrixSide + axis]
                + light.Position.y * view[1 * kMatrixSide + axis]
                + light.Position.z * view[2 * kMatrixSide + axis]
                + view[3 * kMatrixSide + axis];
        }
        attenuation[0] = light.Attenuation0;
        attenuation[1] = light.Attenuation1;
        attenuation[2] = light.Attenuation2;
        attenuation[3] = light.Range;
        types[index] = kLayerLightPoint;
    }
}
// the fixed-function lighting inputs, as the pipeline would use them for this draw: the constants c10 to c52 into
// constants, each light's type into types
void layer_lighting_constants(
    IDirect3DDevice8* device, const float* world_view, const float* view, float* constants, unsigned char* types) {
    float normal[kAxes * kAxes];
    layer_normal_matrix(world_view, normal);
    // n' = n . inv(WV)^T: component j is n dotted with row j of inv(WV)
    for (int component = 0; component < kAxes; ++component) {
        float* row = constants + (kLayerNormalMatrixRow + component) * kFloatsPerConstant;
        row[0] = normal[component * kAxes + 0];
        row[1] = normal[component * kAxes + 1];
        row[2] = normal[component * kAxes + 2];
    }
    DWORD global_ambient = render_state_now(device, D3DRS_AMBIENT);
    DWORD colour_vertex = render_state_now(device, D3DRS_COLORVERTEX);
    DWORD diffuse_source = render_state_now(device, D3DRS_DIFFUSEMATERIALSOURCE);
    DWORD ambient_source = render_state_now(device, D3DRS_AMBIENTMATERIALSOURCE);
    DWORD emissive_source = render_state_now(device, D3DRS_EMISSIVEMATERIALSOURCE);
    float* ambient_row = constants + kLayerGlobalAmbientRow * kFloatsPerConstant;
    ambient_row[0] = ((global_ambient >> kLayerColourRedShift) & kLayerColourChannelMask) / kLayerColourChannelMax;
    ambient_row[1] = ((global_ambient >> kLayerColourGreenShift) & kLayerColourChannelMask) / kLayerColourChannelMax;
    ambient_row[2] = (global_ambient & kLayerColourChannelMask) / kLayerColourChannelMax;
    // diffuse, ambient, emissive
    std::memcpy(
        constants + kLayerMaterialDiffuseRow * kFloatsPerConstant,
        lagb_material + kLayerMaterialDiffuse,
        sizeof(D3DCOLORVALUE));
    std::memcpy(
        constants + kLayerMaterialAmbientRow * kFloatsPerConstant,
        lagb_material + kLayerMaterialAmbient,
        kLayerColourRgbBytes);
    std::memcpy(
        constants + kLayerMaterialEmissiveRow * kFloatsPerConstant,
        lagb_material + kLayerMaterialEmissive,
        kLayerColourRgbBytes);
    float* source_row = constants + kLayerColourSourceRow * kFloatsPerConstant;
    source_row[0] = (colour_vertex && diffuse_source == D3DMCS_COLOR1) ? 1.0f : 0.0f;
    source_row[1] = (colour_vertex && ambient_source == D3DMCS_COLOR1) ? 1.0f : 0.0f;
    source_row[2] = (colour_vertex && emissive_source == D3DMCS_COLOR1) ? 1.0f : 0.0f;
    // world-view columns
    for (int column = 0; column < kAxes; ++column) {
        float* row = constants + (kLayerWorldViewRow + column) * kFloatsPerConstant;
        row[0] = world_view[0 * kMatrixSide + column];
        row[1] = world_view[1 * kMatrixSide + column];
        row[2] = world_view[2 * kMatrixSide + column];
        row[3] = world_view[3 * kMatrixSide + column];
    }
    for (int light = 0; light < kLayerLights; ++light) {
        layer_light_constants(device, light, view, constants, types);
    }
}
// An effect path's DrawPrimitive: taken into the layer when the layer can reproduce it (FVF 0x152, one or two texture
// stages of the kinds it has shaders for, no generated texture coordinates, no texture transform but stage 0's
// two-coordinate one), drawn at once into the layer's buffer with its own shaders and constants, and its rectangle
// noted for the paint. False: the client draws it.
bool layer_draw(IDirect3DDevice8* device, D3DPRIMITIVETYPE primitive, UINT start, UINT count) {
    // a layer the size of the frame saves the card no pixels and adds its own paints onto the frame: the client draws
    // its particles itself
    if (lagb_layer_divisor <= 1.0f) {
        return false;
    }
    LAGB_DEBUG_ONLY(if (debug_layer_none()) return false);
    // a debug build's `fx range` leaves the draws outside its range to the client
    LAGB_DEBUG_ONLY(if (debug_effect_range_leaves_out()) { return false; });
    // a debug build's `fx census`, while it records a frame, records each draw looked at here on its own, with its
    // number
    LAGB_DEBUG_ONLY(debug_effect_census_layer_draw(device, start, count));
    if (
        !cache_.transform_known[D3DTS_WORLD]
            || !cache_.transform_known[D3DTS_VIEW]
            || !cache_.transform_known[D3DTS_PROJECTION]) {
        return false;
    }
    if (!layer_vertex_format_taken(device)) {
        return false;
    }
    if (!layer_depth_texture_make(device)) {
        return false;
    }
    // the target is bound only once the draw is accepted: bound first, it would cost a target round trip for every
    // draw the stage checks below then refuse
    layer_cache_stage_textures(device);
    DWORD device_destination_blend = 0;
    LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(device, D3DRS_DESTBLEND, &device_destination_blend);
    // from the device: the colour pass blends with the device's factors, so the coverage decision must follow them (a
    // stale cache value would have the coverage pass write alpha over the whole quad and the composite darken the
    // frame)
    bool additive = device_destination_blend == D3DBLEND_ONE;
    layer_cache_correct(device);
    LayerStageDescription description = {};
    description.stage0_textured = cache_.texture_known[0] && cache_.textures[0];
    description.stage1_textured = cache_.texture_known[1] && cache_.textures[1];
    DWORD stage0_colour_operation = layer_stage_state(device, 0, D3DTSS_COLOROP);
    if (stage0_colour_operation == D3DTOP_DISABLE) {
        return false;
    }
    bool reproduced = layer_describe_stages(device, stage0_colour_operation, description);
    bool third_stage = reproduced && layer_third_stage_enabled(device);
    DWORD stage0_transform_flags = layer_stage_state(device, 0, D3DTSS_TEXTURETRANSFORMFLAGS) & kTransformCountMask;
    DWORD stage0_coordinate_index = layer_stage_state(device, 0, D3DTSS_TEXCOORDINDEX);
    layer_cache_lighting_and_stage1(device);
    if (
        !reproduced
            || third_stage
            || (stage0_transform_flags != 0 && stage0_transform_flags != D3DTTFF_COUNT2)
            || (stage0_coordinate_index & kLayerTexcoordGenerationBits) != 0
            || (layer_stage_state(device, 1, D3DTSS_TEXTURETRANSFORMFLAGS) & kTransformCountMask) != 0
            || (layer_stage_state(device, 1, D3DTSS_TEXCOORDINDEX) & kLayerTexcoordGenerationBits) != 0) {
        return false;
    }
    // a debug build's `fx census` marks the draw it recorded last as taken by the layer
    LAGB_DEBUG_ONLY(debug_effect_census_layer_took());
    // c8.w carries the distance-relative depth tolerance
    float row_u[kFloatsPerConstant] = { 1, 0, 0, kLayerDepthToleranceGrowth };
    float row_v[kFloatsPerConstant] = { 0, 1, 0, 0 };
    if (stage0_transform_flags == D3DTTFF_COUNT2) {
        layer_texture_matrix_rows(device, row_u, row_v);
    }
    DWORD factor_colour = render_state_now(device, D3DRS_TEXTUREFACTOR);
    const float factor[kFloatsPerConstant] = {
        ((factor_colour >> kLayerColourRedShift) & kLayerColourChannelMask) / kLayerColourChannelMax,
        ((factor_colour >> kLayerColourGreenShift) & kLayerColourChannelMask) / kLayerColourChannelMax,
        (factor_colour & kLayerColourChannelMask) / kLayerColourChannelMax,
        ((factor_colour >> kLayerColourAlphaShift) & kLayerColourChannelMask) / kLayerColourChannelMax
    };
    const float* world = cache_.transforms[D3DTS_WORLD];
    const float* view = cache_.transforms[D3DTS_VIEW];
    const float* projection = cache_.transforms[D3DTS_PROJECTION];
    float world_view[kMatrixFloats];
    float transform_constants[kLayerTransformRows * kFloatsPerConstant];
    layer_world_view_projection(world, view, projection, world_view, transform_constants);
    UINT vertex_count = 0;
    UINT vertex_stride = 0;
    int vertices_missing = 0;
    const std::uint8_t* vertices = layer_draw_vertices(
        device, primitive, count, start, &vertex_count, &vertex_stride, &vertices_missing);
    float fog_scale = 0;
    float fog_end = 0;
    float fog_flag = 0;
    layer_vertex_fog(device, &fog_scale, &fog_end, &fog_flag);
    float depth_fog_constants[kLayerDepthFogRows * kFloatsPerConstant] = {
        // c5 and c6, the two depth rows: world-view's third column
        world_view[2],
        world_view[6],
        world_view[10],
        world_view[14],
        // and the projection's _33, _43, _34 and _44
        projection[10],
        projection[14],
        projection[11],
        projection[15],
        // c7: the depth tolerance and the fog; c8, c9: the texture rows
        kLayerDepthTolerance,
        fog_scale,
        fog_end,
        fog_flag,
        row_u[0],
        row_u[1],
        row_u[2],
        row_u[3],
        row_v[0],
        row_v[1],
        row_v[2],
        row_v[3]
    };
    // a debug build's `fx bias` and `fx rbias` put their own tolerances in
    LAGB_DEBUG_ONLY(debug_effect_depth_tolerances(depth_fog_constants));
    DWORD pixel_shader = layer_pixel_shader_for(device, description);
    if (!pixel_shader) {
        return false;
    }
    unsigned char light_types[kLayerLights] = {};
    bool lit = render_state_now(device, D3DRS_LIGHTING) != 0;
    bool normalize = render_state_now(device, D3DRS_NORMALIZENORMALS) != 0;
    float lighting_constants[kLayerLightingConstantRows * kFloatsPerConstant];
    std::memset(lighting_constants, 0, sizeof(lighting_constants));
    if (lit) {
        layer_lighting_constants(device, world_view, view, lighting_constants, light_types);
    }
    DWORD vertex_shader = layer_vertex_shader_for(device, light_types, lit, normalize);
    if (!vertex_shader) {
        return false;
    }
    LayerDrawRecord record = {};
    record.primitive_type = primitive;
    record.primitive_count = count;
    record.pixel_shader = pixel_shader;
    record.vertex_shader = vertex_shader;
    record.lit = lit;
    if (lit) {
        std::memcpy(record.lighting_constants, lighting_constants, sizeof(lighting_constants));
    }
    std::memcpy(record.transform_constants, transform_constants, sizeof(record.transform_constants));
    std::memcpy(record.depth_fog_constants, depth_fog_constants, sizeof(record.depth_fog_constants));
    std::memcpy(record.factor, factor, sizeof(record.factor));
    record.texture0 = description.stage0_textured ? cache_.textures[0] : nullptr;
    record.additive = additive;
    // the coverage pass puts the blend factors back
    record.render_states[0] = render_state_now(device, D3DRS_SRCBLEND);
    record.render_states[1] = render_state_now(device, D3DRS_DESTBLEND);
    // a debug build's per-draw comparison (`fx ab`) may take the draw: it draws it both ways and compares the two, and
    // the client then draws it itself
    LAGB_DEBUG_ONLY(if (debug_layer_comparison_takes_draw(device, &record, start)) { return false; });
    // drawn now, the target bound around this draw
    if (!layer_bind(device)) {
        return false;
    }
    layer_internal_ = true;
    layer_rectangle_add(record, vertices, vertex_count, vertex_stride, vertices_missing);
    layer_draw_setup(device);
    record.start_vertex = start;
    layer_draw_issue(device, record);
    layer_draw_teardown(device);
    layer_dirty_ = true;
    layer_internal_ = false;
    return true;
}
// the paint rectangle's padding: three layer texels (the one the edge lands in, the bilinear neighbour, one spare), a
// texel being 2 / size in NDC
constexpr float kLayerPaintPadTexels = 3.0f;
constexpr float kLayerDeviceUnitsPerTexel = 2.0f;
// Direct3D 8 samples a pixel at its centre: a screen-space quad starts half a pixel up and left
constexpr float kLayerHalfPixel = 0.5f;
constexpr UINT kLayerQuadTriangles = 2;  // a quad drawn as a triangle strip
// The rectangle the layer's draws cover since its last paint, as the paint quad's pixel span within the viewport (left,
// right, top, bottom) and its texture span (u0, u1, v0, v1); both stay the whole viewport when a draw could not be
// bounded or the rectangle comes out empty. False: there is nothing to paint (the rectangle is reset). The device is
// for a debug build's check only.
bool layer_paint_span(
    [[maybe_unused]] IDirect3DDevice8* device, float width, float height, float* quad, float* texture) {
    bool bounded = !layer_rectangle_full_
        && layer_rectangle_[kRectangleMinX] <= layer_rectangle_[kRectangleMaxX]
        && layer_rectangle_[kRectangleMinY] <= layer_rectangle_[kRectangleMaxY];
    auto clamp_to_unit = [](float value) {
        return value < 0.0f ? 0.0f : value > 1.0f ? 1.0f : value;
    };
    // every draw since the last paint was clipped whole behind the camera: the buffer holds nothing, the paint would
    // change nothing (the clear at the next bind stands)
    if (!bounded && !layer_rectangle_full_) {
        ++lagb_layer_rectangle_counts[kRectanglePaintsSkipped];
        layer_rectangle_reset();
        return false;
    }
    if (bounded && layer_width_ && layer_height_ && width > 0 && height > 0) {
        // three layer texels of padding, in NDC (a texel is 2 / size)
        float pad_x = kLayerDeviceUnitsPerTexel * kLayerPaintPadTexels / static_cast<float>(layer_width_);
        float pad_y = kLayerDeviceUnitsPerTexel * kLayerPaintPadTexels / static_cast<float>(layer_height_);
        // NDC's -1 to 1 onto the viewport's 0 to 1 (x * 0.5 + 0.5), out to whole pixels
        float left = std::floor(clamp_to_unit((layer_rectangle_[kRectangleMinX] - pad_x) * 0.5f + 0.5f) * width);
        float right = std::ceil(clamp_to_unit((layer_rectangle_[kRectangleMaxX] + pad_x) * 0.5f + 0.5f) * width);
        // NDC y up, texture v down
        float top = std::floor(clamp_to_unit(0.5f - (layer_rectangle_[kRectangleMaxY] + pad_y) * 0.5f) * height);
        float bottom = std::ceil(clamp_to_unit(0.5f - (layer_rectangle_[kRectangleMinY] - pad_y) * 0.5f) * height);
        if (right > left && bottom > top) {
            quad[0] = left;
            quad[1] = right;
            quad[2] = top;
            quad[3] = bottom;
            texture[0] = left / width;
            texture[1] = right / width;
            texture[2] = top / height;
            texture[3] = bottom / height;
            ++lagb_layer_rectangle_counts[kRectanglePaints];
            lagb_layer_rectangle_area += (right - left) * (bottom - top) / (width * height);
            // a debug build's `fx rect check` reads the buffer back and counts what lies outside the rectangle
            LAGB_DEBUG_ONLY(debug_effect_rectangle_check(device, texture[0], texture[1], texture[2], texture[3]));
        } else {
            ++lagb_layer_rectangle_counts[kRectangleWholePaints];
            ++lagb_layer_rectangle_counts[kRectangleWholePaintsUnbounded];
        }
    } else {
        ++lagb_layer_rectangle_counts[kRectangleWholePaints];
        if (layer_rectangle_full_) {
            ++lagb_layer_rectangle_counts[kRectangleWholePaintsForced];
        } else {
            ++lagb_layer_rectangle_counts[kRectangleWholePaintsUnbounded];
        }
    }
    return true;
}
// The paint's states: the layer's buffer sampled as it is, blended ONE / INVSRCALPHA with the add operation, no depth,
// no fog, no texture transform, no shaders
void layer_paint_states(IDirect3DDevice8* device) {
    // the operation too: a composite before a subtracting draw would run under its reverse-subtract and take what it
    // paints off the frame
    const DWORD render_states[][2] = {
        { D3DRS_STENCILENABLE, FALSE },
        { D3DRS_ALPHATESTENABLE, FALSE },
        { D3DRS_ALPHABLENDENABLE, TRUE },
        { D3DRS_ZENABLE, FALSE },
        { D3DRS_ZWRITEENABLE, FALSE },
        { D3DRS_LIGHTING, FALSE },
        { D3DRS_CULLMODE, D3DCULL_NONE },
        { D3DRS_FOGENABLE, FALSE },
        {
            D3DRS_COLORWRITEENABLE,
            D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA
        },
        { D3DRS_SRCBLEND, D3DBLEND_ONE },
        { D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA },
        { D3DRS_BLENDOP, D3DBLENDOP_ADD }
    };
    for (const auto& state : render_states) {
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
            device, static_cast<D3DRENDERSTATETYPE>(state[0]), state[1]);
    }
    device_->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device_->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device_->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device_->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    device_->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    device_->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    device_->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    device_->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
    device_->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
    device_->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device_->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    // the client sets a texture matrix and transform flags per effect draw; the quad's coordinates must not go through
    // them
    device_->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_WRAP0, 0);
    device_->SetTexture(0, layer_texture_);
    device_->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);
    device_->SetPixelShader(0);
}
// The frame's layer onto the frame: ONE / INVSRCALPHA with the buffer's coverage, no depth, over the whole viewport.
void layer_paint(IDirect3DDevice8* device) {
    if (!layer_dirty_) {
        return;
    }
    // the batched fans are paint under what the layer is about to put on the frame
    capture_flush_held_fans(device);
    layer_unbind(device);
    layer_dirty_ = false;
    layer_target_clean_ = true;
    if (!layer_texture_ || !device_) {
        layer_rectangle_reset();
        return;
    }
    // a debug build's `fx dump` reads the buffer back before it is painted
    LAGB_DEBUG_ONLY(debug_effect_dump(device));
    D3DVIEWPORT8 viewport = {};
    device_->GetViewport(&viewport);
    float width = static_cast<float>(viewport.Width);
    float height = static_cast<float>(viewport.Height);
    float origin_x = static_cast<float>(viewport.X) - kLayerHalfPixel;
    float origin_y = static_cast<float>(viewport.Y) - kLayerHalfPixel;
    // the quad's pixel span within the viewport and its texture span (left, right, top, bottom): the whole viewport, or
    // the rectangle the layer's draws cover
    float quad[4] = { 0, width, 0, height };
    float texture[4] = { 0, 1, 0, 1 };
    if (lagb_layer_rectangle && !layer_paint_span(device, width, height, quad, texture)) {
        return;
    }
    // the recorder: the layer's paint is about to land on the client's target
    LAGB_DEBUG_ONLY(debug_composite(device));
    SkinPassKeep kept;
    skin_pass_keep(kept);
    DeviceState saved;
    device_state_save(saved);
    DWORD source_blend = render_state_now(device, D3DRS_SRCBLEND);
    DWORD destination_blend = render_state_now(device, D3DRS_DESTBLEND);
    layer_internal_ = true;
    layer_paint_states(device);
    TexturedVertex vertices[4] = {
        { origin_x + quad[0], origin_y + quad[2], 0.0f, 1.0f, texture[0], texture[2] },
        { origin_x + quad[1], origin_y + quad[2], 0.0f, 1.0f, texture[1], texture[2] },
        { origin_x + quad[0], origin_y + quad[3], 0.0f, 1.0f, texture[0], texture[3] },
        { origin_x + quad[1], origin_y + quad[3], 0.0f, 1.0f, texture[1], texture[3] }
    };
    device_->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, kLayerQuadTriangles, vertices, sizeof(TexturedVertex));
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_SRCBLEND, source_blend);
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_DESTBLEND, destination_blend);
    device_state_restore(saved);
    skin_pass_put_back(kept);
    layer_internal_ = false;
    // a debug build's call census and hazepair count the composites
    LAGB_DEBUG_ONLY(++lagb_fx3[kLayerCountPaints]);
    layer_rectangle_reset();
}
// A copy of the frame (CopyRects) while the layer holds draws: the layer goes onto the frame first, as before a
// render-target switch (the copy would otherwise sample a frame without the layer's content).
void layer_paint_before_copy(IDirect3DDevice8* device) {
    if (lagb_layer_mode == kLayerModeDepthTested && layer_dirty_ && !layer_internal_) {
        // a debug build's call census counts these composites
        LAGB_DEBUG_ONLY(++lagb_fx3b[kLayerCopyRectsPaints]);
        layer_paint(device);
    }
}
}  // namespace
