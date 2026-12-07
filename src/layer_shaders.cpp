// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the effects layer (layer.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "layer.h"
#include "shader_asm.h"
#include "probe.h"
namespace {
// ---- the depth-tested effects layer (`fx lowres`) ---------------------------------------------------------------
// The frame's depth buffer becomes a depth-stencil texture (INTZ, which the Direct3D 9 translation accepts) that the
// device renders the whole frame's depth into, and every particle draw the layer takes is drawn into its buffer (the
// frame's size over `fx lowres div`) through vs_1_1 + ps_1_4: the pixel shader samples that depth at the four texels
// around the pixel (its centre sits on a texel corner) and keeps the fragment where the farthest of them is not in
// front of it, which is the depth test the client asked for, at the layer's resolution: a decal on a floor passes,
// since the floor's depth at the centre lies between the four, and a surface in front hides the fragment with no
// tolerance to pass it (one texel and a tolerance let a glow show across the rocks in front of it). Additive draws
// add colour only; normal-alpha draws blend colour and accumulate coverage in alpha in a second pass; the buffer goes
// onto the frame with ONE / INVSRCALPHA (layer_paint: at the frame's end, and before a client draw, a copy or a target
// switch that could cover or read it), which reproduces the client's own order of blending exactly. At the default
// divisor 1 the layer takes no draws (layer_draw) and its depth texture serves the haze pass.
IDirect3DTexture8* layer_depth_texture_ = nullptr;
IDirect3DSurface8* layer_depth_surface_ = nullptr;
IDirect3DSurface8* layer_client_depth_surface_ = nullptr;
bool layer_depth_texture_failed_ = false;
unsigned layer_depth_width_ = 0;
unsigned layer_depth_height_ = 0;
// the haze pass asked for the depth texture (haze_commit): made at the frame's end
bool layer_depth_texture_wanted_ = false;
// The haze pass needs the depth texture (haze_commit): at layer size 1 no particle draw makes it (layer_draw takes
// none), so it is made at the frame's end (layer_depth_texture_frame_end) and the next frame's depth lands in it from
// the frame's first scene.
void layer_depth_texture_request() {
    if (lagb_layer_mode == kLayerModeDepthTested && !layer_depth_texture_) {
        layer_depth_texture_wanted_ = true;
    }
}
void layer_tables_grow_ahead();  // layer_rect.cpp, after the last of the tables
// the frame's end (h_Present): a depth texture asked for is made, and the layer's tables grow ahead of the next frame
void layer_depth_texture_frame_end(IDirect3DDevice8* device) {
    layer_tables_grow_ahead();
    if (layer_depth_texture_wanted_) {
        layer_depth_texture_wanted_ = false;
        if (lagb_layer_mode == kLayerModeDepthTested) {
            layer_depth_texture_make(device);
        }
    }
}
// the depth texture; null until it is made
inline IDirect3DTexture8* layer_depth_texture() {
    return layer_depth_texture_;
}
// ---- the effects layer's vertex shader, assembled per lighting configuration (vs_1_1) ----
// The layer's lights: Direct3D 8's eight, each one of the layer's light types (not D3DLIGHTTYPE: 0 none), each with its
// four constant rows from c21 on
constexpr int kLayerLights = 8;
constexpr unsigned char kLayerLightDirectional = 1;
constexpr unsigned char kLayerLightPoint = 2;
constexpr int kLayerFirstLightRegister = 21;
constexpr int kLayerLightRegisters = 4;
// Inputs (FVF 0x152): v0 position, v1 normal, v2 diffuse, v3 uv. Constants: c0-c3 world-view-projection columns; c4 =
// (0.5, -0.5, 0, 1); c5 = world-view column 2 (view depth); c6 = (P10, P14, P11, P15); c7 = (depth tolerance, 1 / (fog
// end - start), fog end, vertex-fog flag); c8, c9 = stage-0 texture matrix rows for (u, v, 1), c8.w the tolerance that
// grows with depth; c10-c12 = the normal matrix (inverse transpose of world-view) columns; c13 = global ambient; c14 =
// material diffuse; c15 = material ambient; c16 = material emissive; c17 = (diffuse, ambient, emissive from the vertex
// colour: 1/0); c18-c20 = world-view columns with translation (view-space position); c21 + 4 i = light i: direction
// towards the light or position in view space, diffuse, (atten0, atten1, atten2, range), ambient. Outputs: oPos, oD0
// (the vertex colour, or the fixed-function lit colour: sum over lights of N.L Ld Md attenuated plus La Ma attenuated,
// plus Ga Ma + Me, saturated, alpha = Md.a, with the normal normalised only when NORMALIZENORMALS is on, as the effects
// path draws without), oFog, oT0 (stage-0 coordinates through the texture matrix), oT1 (the uv), oT5 (screen position,
// projective, half a depth texel right and down), oT2-oT4 (the other three texels around the pixel), oT6 (depth less
// the rounding margin, projective). c53 = (half a texel in u, in v, 0, 0); c54 = (-u, -v, the margin, 0).
int layer_vertex_shader_build(
    const unsigned char* light_types, bool lit, bool normalize, shader_assembly::ShaderProgram& program) {
    using namespace shader_assembly;
    program.token_count = 0;
    program.instruction_count = 0;
    program.tokens[program.token_count++] = D3DVS_VERSION(1, 1);
    const DWORD zero = source_register(C, 4, "z");
    const DWORD one = source_register(C, 4, "w");
    program.dp4(destination_register(R, 0, X), source_register(V, 0), source_register(C, 0));
    program.dp4(destination_register(R, 0, Y), source_register(V, 0), source_register(C, 1));
    program.dp4(destination_register(R, 0, Z), source_register(V, 0), source_register(C, 2));
    program.dp4(destination_register(R, 0, W), source_register(V, 0), source_register(C, 3));
    program.mov(destination_register(O, 0), source_register(R, 0));
    if (!lit) {
        program.mov(destination_register(OD, 0), source_register(V, 2));
    } else {
        // the normal in view space
        program.dp3(destination_register(R, 5, X), source_register(V, 1), source_register(C, 10));
        program.dp3(destination_register(R, 5, Y), source_register(V, 1), source_register(C, 11));
        program.dp3(destination_register(R, 5, Z), source_register(V, 1), source_register(C, 12));
        if (normalize) {
            program.dp3(destination_register(R, 5, W), source_register(R, 5), source_register(R, 5));
            program.rsq(destination_register(R, 5, W), source_register(R, 5, "w"));
            program.mul(destination_register(R, 5, XYZ), source_register(R, 5), source_register(R, 5, "w"));
        }
        // Md, Ma, Me: the material or the vertex colour. mul then add, not one mad: a vs_1_1 instruction reads one
        // constant register
        program.sub(destination_register(R, 6), source_register(V, 2), source_register(C, 14));
        program.mul(destination_register(R, 6), source_register(R, 6), source_register(C, 17, "x"));
        program.add(destination_register(R, 6), source_register(R, 6), source_register(C, 14));
        program.sub(destination_register(R, 7, XYZ), source_register(V, 2), source_register(C, 15));
        program.mul(destination_register(R, 7, XYZ), source_register(R, 7), source_register(C, 17, "y"));
        program.add(destination_register(R, 7, XYZ), source_register(R, 7), source_register(C, 15));
        program.sub(destination_register(R, 8, XYZ), source_register(V, 2), source_register(C, 16));
        program.mul(destination_register(R, 8, XYZ), source_register(R, 8), source_register(C, 17, "z"));
        program.add(destination_register(R, 8, XYZ), source_register(R, 8), source_register(C, 16));
        // Ga Ma + Me
        program.mad(
            destination_register(R, 9, XYZ), source_register(C, 13), source_register(R, 7), source_register(R, 8));
        bool any_point_light = false;
        for (int light = 0; light < kLayerLights; ++light) {
            if (light_types[light] == kLayerLightPoint) {
                any_point_light = true;
            }
        }
        if (any_point_light) {
            program.dp4(destination_register(R, 10, X), source_register(V, 0), source_register(C, 18));
            program.dp4(destination_register(R, 10, Y), source_register(V, 0), source_register(C, 19));
            program.dp4(destination_register(R, 10, Z), source_register(V, 0), source_register(C, 20));
        }
        for (int light = 0; light < kLayerLights; ++light) {
            if (!light_types[light]) {
                continue;
            }
            int base = kLayerFirstLightRegister + kLayerLightRegisters * light;
            if (light_types[light] == kLayerLightDirectional) {
                program.dp3(destination_register(R, 2, X), source_register(R, 5), source_register(C, base));
                program.max_(destination_register(R, 2, X), source_register(R, 2, "x"), zero);
                program.min_(destination_register(R, 2, X), source_register(R, 2, "x"), one);
                program.mul(destination_register(R, 3, XYZ), source_register(C, base + 1), source_register(R, 6));
                program.mad(
                    destination_register(R, 9, XYZ),
                    source_register(R, 3),
                    source_register(R, 2, "x"),
                    source_register(R, 9));
                program.mad(
                    destination_register(R, 9, XYZ),
                    source_register(C, base + 3),
                    source_register(R, 7),
                    source_register(R, 9));
            } else {
                program.sub(destination_register(R, 3, XYZ), source_register(C, base), source_register(R, 10));
                program.dp3(destination_register(R, 3, W), source_register(R, 3), source_register(R, 3));
                program.rsq(destination_register(R, 2, W), source_register(R, 3, "w"));
                program.mul(destination_register(R, 3, XYZ), source_register(R, 3), source_register(R, 2, "w"));
                program.mul(destination_register(R, 2, Z), source_register(R, 3, "w"), source_register(R, 2, "w"));
                program.mad(
                    destination_register(R, 2, Y),
                    source_register(C, base + 2, "z"),
                    source_register(R, 3, "w"),
                    source_register(C, base + 2, "x"));
                program.mad(
                    destination_register(R, 2, Y),
                    source_register(C, base + 2, "y"),
                    source_register(R, 2, "z"),
                    source_register(R, 2, "y"));
                program.rcp(destination_register(R, 2, Y), source_register(R, 2, "y"));
                program.sge(
                    destination_register(R, 2, Z), source_register(C, base + 2, "w"), source_register(R, 2, "z"));
                program.mul(destination_register(R, 2, Y), source_register(R, 2, "y"), source_register(R, 2, "z"));
                program.dp3(destination_register(R, 2, X), source_register(R, 5), source_register(R, 3));
                program.max_(destination_register(R, 2, X), source_register(R, 2, "x"), zero);
                program.min_(destination_register(R, 2, X), source_register(R, 2, "x"), one);
                program.mul(destination_register(R, 2, X), source_register(R, 2, "x"), source_register(R, 2, "y"));
                program.mul(destination_register(R, 3, XYZ), source_register(C, base + 1), source_register(R, 6));
                program.mad(
                    destination_register(R, 9, XYZ),
                    source_register(R, 3),
                    source_register(R, 2, "x"),
                    source_register(R, 9));
                program.mul(destination_register(R, 3, XYZ), source_register(C, base + 3), source_register(R, 7));
                program.mad(
                    destination_register(R, 9, XYZ),
                    source_register(R, 3),
                    source_register(R, 2, "y"),
                    source_register(R, 9));
            }
        }
        program.max_(destination_register(R, 9, XYZ), source_register(R, 9), zero);
        program.min_(destination_register(R, 9, XYZ), source_register(R, 9), one);
        program.mov(destination_register(OD, 0, XYZ), source_register(R, 9));
        program.mov(destination_register(OD, 0, W), source_register(R, 6, "w"));
    }
    // stage 0 through its transform
    program.mov(destination_register(R, 4), source_register(V, 3));
    program.mov(destination_register(R, 4, Z), one);
    program.dp3(destination_register(OT, 0, X), source_register(R, 4), source_register(C, 8));
    program.dp3(destination_register(OT, 0, Y), source_register(R, 4), source_register(C, 9));
    program.mov(destination_register(OT, 1, X | Y), source_register(V, 3));
    // half a depth texel each way, projective
    program.mul(destination_register(R, 1, X | Y), source_register(R, 0, "xy"), source_register(C, 4, "xy"));
    program.mad(
        destination_register(R, 1, X | Y),
        source_register(R, 0, "w"),
        source_register(C, 4, "x"),
        source_register(R, 1, "xy"));
    program.mov(destination_register(R, 1, Z | W), source_register(R, 0, "zw"));
    program.mul(destination_register(R, 6), source_register(C, 53), source_register(R, 0, "w"));
    program.mul(destination_register(R, 7), source_register(C, 54), source_register(R, 0, "w"));
    // the four depth texels around the pixel: screen coordinates, projective
    program.add(destination_register(OT, 5), source_register(R, 1), source_register(R, 6, "xyww"));
    program.add(destination_register(OT, 2), source_register(R, 1), source_register(R, 7, "xyww"));
    program.add(destination_register(R, 8), source_register(R, 1), source_register(R, 6, "xwww"));
    program.add(destination_register(OT, 3), source_register(R, 8), source_register(R, 7, "wyww"));
    program.add(destination_register(R, 8), source_register(R, 1), source_register(R, 7, "xwww"));
    program.add(destination_register(OT, 4), source_register(R, 8), source_register(R, 6, "wyww"));
    program.dp4(destination_register(R, 2, X), source_register(V, 0), source_register(C, 5));  // view depth
    program.sub(destination_register(R, 2, Y), source_register(C, 7, "z"), source_register(R, 2, "x"));
    program.mul(destination_register(R, 2, Y), source_register(R, 2, "y"), source_register(C, 7, "y"));
    program.max_(destination_register(R, 2, Y), source_register(R, 2, "y"), zero);
    program.min_(destination_register(R, 2, Y), source_register(R, 2, "y"), one);
    // the fog factor, 1 without vertex fog; two instructions, one constant register each (a vs_1_1 instruction may read
    // one constant register, as in skin_vertex_shader_build)
    program.sub(destination_register(R, 2, Y), source_register(R, 2, "y"), one);
    program.mul(destination_register(R, 2, Y), source_register(R, 2, "y"), source_register(C, 7, "w"));
    program.add(destination_register(O, 1, X), source_register(R, 2, "y"), one);
    // the depth tolerance, toward the camera
    program.max_(destination_register(R, 2, Z), source_register(R, 2, "x"), source_register(R, 2, "x", true));
    program.mad(
        destination_register(R, 2, X),
        source_register(R, 2, "z"),
        source_register(C, 8, "w"),
        source_register(R, 2, "x"));
    program.add(destination_register(R, 2, X), source_register(R, 2, "x"), source_register(C, 7, "x"));
    // less the rounding margin, in depth-buffer units
    program.mad(
        destination_register(R, 3, X),
        source_register(R, 2, "x"),
        source_register(C, 6, "x"),
        source_register(C, 6, "y"));
    program.mad(
        destination_register(R, 3, Y),
        source_register(R, 2, "x"),
        source_register(C, 6, "z"),
        source_register(C, 6, "w"));
    program.mad(
        destination_register(R, 3, X),
        source_register(R, 3, "y"),
        source_register(C, 54, "z", true),
        source_register(R, 3, "x"));
    program.mov(destination_register(OT, 6), source_register(R, 3, "xxxy"));
    program.tokens[program.token_count++] = D3DVS_END();
    return program.instruction_count;
}
// the layer's vertex shaders by lighting configuration: the shader's handle, 0 when the device refused it (it is not
// asked again); given back at a device reset and at the unload (layer_shaders_release)
GrowingTable<DWORD> layer_vertex_shaders_;
// a lighting configuration's key: each light's type a digit in base kLayerLightTypes, then a bit for lit and one for
// normalised normals; the table's key has one bit more, always set, since an unlit configuration's key is 0
constexpr unsigned kLayerLightTypes = 3;
constexpr unsigned kLayerVertexKeyLit = 1u << 14;
constexpr unsigned kLayerVertexKeyNormalize = 1u << 15;
constexpr unsigned kLayerVertexKeyStored = 1u << 16;
// the shader for a lighting configuration, assembled once
DWORD layer_vertex_shader_for(IDirect3DDevice8* device, const unsigned char* light_types, bool lit, bool normalize) {
    unsigned key = 0;
    if (lit) {
        unsigned power = 1;
        for (int light = 0; light < kLayerLights; ++light) {
            key += light_types[light] * power;
            power *= kLayerLightTypes;
        }
        key |= kLayerVertexKeyLit;
        if (normalize) {
            key |= kLayerVertexKeyNormalize;
        }
    }
    key |= kLayerVertexKeyStored;
    if (const DWORD* known = layer_vertex_shaders_.find(key)) {
        return *known;
    }
    static shader_assembly::ShaderProgram program;
    unsigned char effective_types[kLayerLights];
    std::memcpy(effective_types, light_types, sizeof(effective_types));
    int instruction_count = layer_vertex_shader_build(effective_types, lit, normalize, program);
    while (instruction_count > shader_assembly::kMaxInstructions) {
        int highest = kLayerLights - 1;
        while (highest >= 0 && !effective_types[highest]) {
            --highest;
        }
        if (highest < 0) {
            break;
        }
        effective_types[highest] = 0;
        instruction_count = layer_vertex_shader_build(effective_types, lit, normalize, program);
    }
    DWORD handle = 0;
    if (FAILED(device->CreateVertexShader(kFxDecl, program.tokens, &handle, 0)) || !handle) {
        handle = 0;
        engine_failure(kFailureGraphics, "effects layer vertex shader");
    }
    DWORD* made = layer_vertex_shaders_.insert(key);
    // no memory for the entry: the shader goes back and the client draws this one, as when the device refuses it
    if (!made) {
        if (handle) {
            device->DeleteVertexShader(handle);
        }
        return 0;
    }
    *made = handle;
    return handle;
}
// pixel shaders assembled at run time, by stage description: its whole key, and the shader's handle (0 when the device
// refused it: it is not asked again); given back at a device reset and at the unload (layer_shaders_release)
struct LayerPixelShader {
    unsigned long long key;
    DWORD handle;
};
GrowingTable<LayerPixelShader> layer_pixel_shaders_;
// The two depth tolerances the layer's vertex shader adds to a fragment's view depth before its depth test: c7.x, in
// view units, and c8.w, times the fragment's distance (its view depth made positive). Both 0: nothing is added, the
// fragment is tested at its own depth. A debug build's `fx bias` and `fx rbias` set them by hand.
constexpr float kLayerDepthTolerance = 0.0f;
constexpr float kLayerDepthToleranceGrowth = 0.0f;
// the depth texture given up (a device reset, the unload)
void layer_depth_texture_release() {
    if (layer_depth_surface_) {
        layer_depth_surface_->Release();
    }
    if (layer_depth_texture_) {
        layer_depth_texture_->Release();
    }
    layer_depth_surface_ = nullptr;
    layer_depth_texture_ = nullptr;
    layer_client_depth_surface_ = nullptr;
    layer_depth_texture_failed_ = false;
}
// every shader the layer made given back, and the two tables (a device reset, the unload)
void layer_shaders_release(IDirect3DDevice8* device) {
    // a debug build's per-draw comparison (`fx ab`) lets its three copies of the frame go
    LAGB_DEBUG_ONLY(debug_layer_comparison_release());
    if (device) {
        layer_vertex_shaders_.walk(
            [device](std::uintptr_t, DWORD& handle) { if (handle) { device->DeleteVertexShader(handle); } });
        layer_pixel_shaders_.walk(
            [device](std::uintptr_t, LayerPixelShader& shader) {
                if (shader.handle) { device->DeletePixelShader(shader.handle); }
            });
    }
    layer_vertex_shaders_.release();
    layer_pixel_shaders_.release();
}
// The depth texture's format, INTZ: a depth-stencil texture that a shader can read.
constexpr D3DFORMAT kLayerDepthTextureFormat = static_cast<D3DFORMAT>(MAKEFOURCC('I', 'N', 'T', 'Z'));
constexpr UINT kLayerDepthFormatCheckTexels = 16;  // the width and height of the texture depth_format_accepted asks for
// a depth-stencil texture of that format, one level
HRESULT layer_depth_texture_create(IDirect3DDevice8* device, UINT width, UINT height, IDirect3DTexture8** texture) {
    return device->CreateTexture(
        width, height, 1, D3DUSAGE_DEPTHSTENCIL, kLayerDepthTextureFormat, D3DPOOL_DEFAULT, texture);
}
// Whether the device makes a depth texture of that format at all (haze_layer_check): a small one, given back at once.
bool depth_format_accepted(IDirect3DDevice8* device) {
    IDirect3DTexture8* texture = nullptr;
    const bool made = SUCCEEDED(
        layer_depth_texture_create(device, kLayerDepthFormatCheckTexels, kLayerDepthFormatCheckTexels, &texture))
        && texture;
    if (texture) {
        texture->Release();
    }
    return made;
}
constexpr std::size_t kLayerGameFrameDepthOffset = 0x1a4;  // the game object's frame depth surface
// The client's frame depth surface, learned from the game object the probe pass reads it from; the texture made to
// match it.
bool layer_depth_texture_make(IDirect3DDevice8* device) {
    if (layer_depth_texture_) {
        return true;
    }
    if (layer_depth_texture_failed_) {
        return false;
    }
    // the same object and field the probe pass reads the frame depth from
    std::uint8_t* game = probe_game_global_ ? *probe_game_global_ : nullptr;
    IDirect3DSurface8* client_depth = game ? *reinterpret_cast<IDirect3DSurface8**>(
        game + kLayerGameFrameDepthOffset) : nullptr;
    D3DSURFACE_DESC description = {};
    if (!client_depth || FAILED(client_depth->GetDesc(&description)) || !description.Width) {
        layer_depth_texture_failed_ = true;
        return false;
    }
    layer_internal_ = true;
    if (
        FAILED(layer_depth_texture_create(device, description.Width, description.Height, &layer_depth_texture_))
            || !layer_depth_texture_
            || FAILED(layer_depth_texture_->GetSurfaceLevel(0, &layer_depth_surface_))
            || !layer_depth_surface_) {
        if (layer_depth_texture_) {
            layer_depth_texture_->Release();
        }
        layer_depth_texture_ = nullptr;
        layer_depth_surface_ = nullptr;
        layer_depth_texture_failed_ = true;
        layer_internal_ = false;
        engine_failure(kFailureGraphics, "effects layer depth texture");
        return false;
    }
    layer_depth_width_ = description.Width;
    layer_depth_height_ = description.Height;
    layer_client_depth_surface_ = client_depth;
    layer_internal_ = false;
    return true;
}
// Every SetRenderTarget that names the client's frame depth gets the texture's surface instead (called from the hook).
inline IDirect3DSurface8* layer_depth_surface_map(IDirect3DSurface8* depth) {
    if (lagb_layer_mode == kLayerModeDepthTested && layer_depth_surface_ && depth == layer_client_depth_surface_) {
        return layer_depth_surface_;
    }
    return depth;
}
// At BeginScene: if the device still holds the client's own depth, swap ours in so the frame's depth lands in the
// texture.
void layer_depth_texture_begin_scene(IDirect3DDevice8* device) {
    if (lagb_layer_mode != kLayerModeDepthTested || !layer_depth_texture_ || layer_internal_) {
        return;
    }
    IDirect3DSurface8* target = nullptr;
    IDirect3DSurface8* depth = nullptr;
    device->GetRenderTarget(&target);
    device->GetDepthStencilSurface(&depth);
    if (target && depth == layer_client_depth_surface_) {
        layer_internal_ = true;
        device->SetRenderTarget(target, layer_depth_surface_);
        layer_internal_ = false;
    }
    if (target) {
        target->Release();
    }
    if (depth) {
        depth->Release();
    }
}
// ---- ps_1_4 assembled at run time from the two texture stages ----------------------------------------------------
// One channel of one stage: op 0 none (stage 1: keep current; stage 0 alpha: diffuse), 1 select a, 2 modulate a x b;
// arguments 0 diffuse (v0), 1 current (r4 at stage 1, v0 at stage 0), 2 texture of that stage (r0 / r1, or zero when
// none is bound, as the pipeline reads an unbound texture), 3 factor (c1); each argument with the pipeline's modifiers
// (complement, alpha replicate); shift 0..2 (x1, x2, x4), saturated as the pipeline clamps after every stage.
struct LayerStageChannel {
    unsigned operation;
    unsigned first;
    unsigned second;
    unsigned first_modifiers;
    unsigned second_modifiers;
    unsigned shift;
};
constexpr unsigned kLayerChannelSelect = 1;  // a channel's operation: select its first argument
constexpr unsigned kLayerChannelModulate = 2;  // first times second
// a stage argument's modifiers (D3DTA_COMPLEMENT, D3DTA_ALPHAREPLICATE) sit above its D3DTA_SELECTMASK
constexpr DWORD kArgumentModifierShift = 4;
constexpr DWORD kLayerArgumentModifiers = D3DTA_COMPLEMENT | D3DTA_ALPHAREPLICATE;
// a channel holds an argument's modifiers shifted down to its two low bits (the key's two bits for them)
constexpr unsigned kLayerChannelComplement = D3DTA_COMPLEMENT >> kArgumentModifierShift;
constexpr unsigned kLayerChannelAlphaReplicate = D3DTA_ALPHAREPLICATE >> kArgumentModifierShift;
// an argument's modifiers as a channel holds them
inline unsigned layer_argument_modifiers(DWORD argument) {
    return (argument & kLayerArgumentModifiers) >> kArgumentModifierShift;
}
// the two texture stages of the client's the layer reproduces, and a stage's two channels
constexpr int kLayerClientStages = 2;
enum LayerChannel { kLayerColourChannel = 0, kLayerAlphaChannel = 1, kLayerStageChannels = 2 };
// what the two stages do, a channel each for colour and alpha, and whether a texture is bound on each
struct LayerStageDescription {
    LayerStageChannel channels[kLayerClientStages][kLayerStageChannels];
    bool stage0_textured;
    bool stage1_textured;
};
// The fields of a ps_1_4 parameter token as the two helpers take them, before their shifts: the register type
// (D3DSPR_*), the write mask (D3DSP_WRITEMASK_*), the swizzle and the source modifier (D3DSPSM_*)
constexpr DWORD kLayerParameterToken = 0x80000000u;  // bit 31, set in every parameter token
constexpr unsigned kLayerRegisterTypeBits = D3DSP_REGTYPE_MASK >> D3DSP_REGTYPE_SHIFT;
constexpr unsigned kLayerRegisterTemporary = D3DSPR_TEMP >> D3DSP_REGTYPE_SHIFT;
constexpr unsigned kLayerRegisterInput = D3DSPR_INPUT >> D3DSP_REGTYPE_SHIFT;
constexpr unsigned kLayerRegisterConstant = D3DSPR_CONST >> D3DSP_REGTYPE_SHIFT;
constexpr unsigned kLayerRegisterTexture = D3DSPR_TEXTURE >> D3DSP_REGTYPE_SHIFT;
constexpr unsigned kLayerWriteMaskShift = 16;  // the bit of D3DSP_WRITEMASK_0
constexpr unsigned kLayerWriteRed = D3DSP_WRITEMASK_0 >> kLayerWriteMaskShift;
constexpr unsigned kLayerWriteGreen = D3DSP_WRITEMASK_1 >> kLayerWriteMaskShift;
constexpr unsigned kLayerWriteBlue = D3DSP_WRITEMASK_2 >> kLayerWriteMaskShift;
constexpr unsigned kLayerWriteAlpha = D3DSP_WRITEMASK_3 >> kLayerWriteMaskShift;
constexpr unsigned kLayerWriteRgb = kLayerWriteRed | kLayerWriteGreen | kLayerWriteBlue;
constexpr unsigned kLayerWriteAll = D3DSP_WRITEMASK_ALL >> kLayerWriteMaskShift;
constexpr unsigned kLayerSwizzleNone = D3DSP_NOSWIZZLE >> D3DSP_SWIZZLE_SHIFT;  // .xyzw
constexpr unsigned kLayerSwizzleRed = 0x00;  // .xxxx
constexpr unsigned kLayerSwizzleAlpha = 0xFF;  // .wwww
constexpr unsigned kLayerSwizzleXyww = 0xF4;  // .xyww: a projective read's divisor in the last place
constexpr unsigned kLayerModifierComplement = D3DSPSM_COMP >> D3DSP_SRCMOD_SHIFT;
constexpr unsigned kLayerModifierDivideW = D3DSPSM_DW >> D3DSP_SRCMOD_SHIFT;
// a destination token: a temporary register (r), its write mask, its shift and whether the result is saturated
inline DWORD layer_pixel_shader_destination(unsigned register_index, unsigned mask, unsigned shift, bool saturate) {
    return kLayerParameterToken | (mask << kLayerWriteMaskShift) | (shift << D3DSP_DSTSHIFT_SHIFT) | (
        saturate ? static_cast<unsigned>(D3DSPDM_SATURATE) : 0u) | register_index;
}
// a source token: a register of a type, its swizzle and its modifier
inline DWORD layer_pixel_shader_source(
    unsigned type, unsigned register_index, unsigned swizzle = kLayerSwizzleNone, unsigned modifier = 0) {
    return kLayerParameterToken | (
        (type & kLayerRegisterTypeBits) << D3DSP_REGTYPE_SHIFT
    ) | (swizzle << D3DSP_SWIZZLE_SHIFT) | (modifier << D3DSP_SRCMOD_SHIFT) | register_index;
}
// the source token for an argument
DWORD layer_pixel_shader_argument(
    const LayerStageDescription& description, int stage, unsigned argument, unsigned modifiers) {
    // the channel's modifiers: alpha replicated into every channel, and 1 - x
    unsigned swizzle = (modifiers & kLayerChannelAlphaReplicate) ? kLayerSwizzleAlpha : kLayerSwizzleNone;
    unsigned modifier = (modifiers & kLayerChannelComplement) ? kLayerModifierComplement : 0u;
    switch (argument) {
        // diffuse v0
        case D3DTA_DIFFUSE:
            return layer_pixel_shader_source(kLayerRegisterInput, 0, swizzle, modifier);
        // current
        case D3DTA_CURRENT:
            return stage == 0
                ? layer_pixel_shader_source(kLayerRegisterInput, 0, swizzle, modifier)
                : layer_pixel_shader_source(kLayerRegisterTemporary, 4, swizzle, modifier);
        // the stage's texture, or zero (c0)
        case D3DTA_TEXTURE:
            return (stage == 0 ? description.stage0_textured : description.stage1_textured)
                ? layer_pixel_shader_source(kLayerRegisterTemporary, stage == 0 ? 0 : 1, swizzle, modifier)
                : layer_pixel_shader_source(kLayerRegisterConstant, 0, swizzle, modifier);
        // factor c1
        default:
            return layer_pixel_shader_source(kLayerRegisterConstant, 1, swizzle, modifier);
    }
}
// A description's key: two bits for the two stages' textures, then each channel's six fields in two bits each (each
// holds 0 to 3: an operation, an argument, an argument, two modifier bits twice, a shift), 12 bits a channel, 50 bits
constexpr unsigned kKeyTexturedBits = 2;
constexpr unsigned kKeyFieldBits = 2;
constexpr unsigned kKeyChannelFields = 6;
constexpr unsigned kKeyChannelBits = kKeyChannelFields * kKeyFieldBits;
constexpr unsigned kKeyChannelMask = (1u << kKeyChannelBits) - 1;
// the description packed into its key
unsigned long long layer_stage_description_key(const LayerStageDescription& description) {
    unsigned long long key = (description.stage0_textured ? 1 : 0) | (description.stage1_textured ? 2 : 0);
    unsigned position = kKeyTexturedBits;
    for (int stage = 0; stage < kLayerClientStages; ++stage) {
        for (int channel_index = 0; channel_index < kLayerStageChannels; ++channel_index) {
            const LayerStageChannel& channel = description.channels[stage][channel_index];
            // the six fields, the first lowest
            const unsigned packed = channel.operation
                | (channel.first << kKeyFieldBits)
                | (channel.second << 2 * kKeyFieldBits)
                | (channel.first_modifiers << 3 * kKeyFieldBits)
                | (channel.second_modifiers << 4 * kKeyFieldBits)
                | (channel.shift << 5 * kKeyFieldBits);
            key |= static_cast<unsigned long long>(packed & kKeyChannelMask) << position;
            position += kKeyChannelBits;
        }
    }
    return key;
}
// 2^32 over the golden ratio, odd: a description key's high half times it, mixed into the low half
constexpr std::uint32_t kLayerKeyMix = 0x9E3779B1u;
// A description's key is 50 bits and the table's keys are 32: each attempt mixes the key's two halves into one of them,
// and the entry it finds holds the whole key. An entry of another description sends the search on to the next attempt,
// so two descriptions never share a shader; entries leave all together (release), so no attempt's entry goes missing
// from under a later one. The entry, or null; with make, the entry made where the search ended (null only when no
// memory can be had). Inline: layer_draw looks a shader up for every draw it takes.
__attribute__((always_inline)) inline LayerPixelShader* layer_pixel_shader_entry(unsigned long long key, bool make) {
    constexpr unsigned kKeyHalfBits = 32;
    const std::uint32_t low = static_cast<std::uint32_t>(key);
    const std::uint32_t high = static_cast<std::uint32_t>(key >> kKeyHalfBits);
    for (std::uint32_t attempt = 0;; ++attempt) {
        const std::uintptr_t mixed = low ^ (high + attempt) * kLayerKeyMix;
        // the table stores no key 0
        if (!mixed) {
            continue;
        }
        LayerPixelShader* entry = layer_pixel_shaders_.find(mixed);
        if (!entry) {
            entry = make ? layer_pixel_shaders_.insert(mixed) : nullptr;
            if (entry) {
                entry->key = key;
            }
            return entry;
        }
        if (entry->key == key) {
            return entry;
        }
    }
}
constexpr int kPixelShaderMaxTokens = 128;  // the program's tokens: room for the longest
// The description's shader assembled and made, and its entry made (key: the description's). Kept out of layer_draw,
// which calls it only for a description it meets the first time: inlined, its assembly would take the inlining room
// layer_draw's per-draw helpers need.
__attribute__((noinline)) DWORD layer_pixel_shader_make(
    IDirect3DDevice8* device, const LayerStageDescription& description, unsigned long long key) {
    DWORD code[kPixelShaderMaxTokens];
    int length = 0;
    code[length++] = D3DPS_VERSION(1, 4);
    bool reads_texture0 = false;
    bool reads_texture1 = false;
    for (int stage = 0; stage < kLayerClientStages; ++stage) {
        for (int channel_index = 0; channel_index < kLayerStageChannels; ++channel_index) {
            const LayerStageChannel& channel = description.channels[stage][channel_index];
            if (!channel.operation) {
                continue;
            }
            if (
                channel.first == D3DTA_TEXTURE
                    || (channel.operation == kLayerChannelModulate && channel.second == D3DTA_TEXTURE)) {
                (stage == 0 ? reads_texture0 : reads_texture1) = true;
            }
        }
    }
    // texld r0, t0
    if (reads_texture0 && description.stage0_textured) {
        code[length++] = D3DSIO_TEX;
        code[length++] = layer_pixel_shader_destination(0, kLayerWriteAll, 0, false);
        code[length++] = layer_pixel_shader_source(kLayerRegisterTexture, 0);
    }
    // texld r1, t1
    if (reads_texture1 && description.stage1_textured) {
        code[length++] = D3DSIO_TEX;
        code[length++] = layer_pixel_shader_destination(1, kLayerWriteAll, 0, false);
        code[length++] = layer_pixel_shader_source(kLayerRegisterTexture, 1);
    }
    // texld r5, t5_dw.xyw: the scene depth at the texel right and down of the pixel
    code[length++] = D3DSIO_TEX;
    code[length++] = layer_pixel_shader_destination(5, kLayerWriteAll, 0, false);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTexture, 5, kLayerSwizzleXyww, kLayerModifierDivideW);
    // texld r2, t2_dw.xyw: left and up
    code[length++] = D3DSIO_TEX;
    code[length++] = layer_pixel_shader_destination(2, kLayerWriteAll, 0, false);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTexture, 2, kLayerSwizzleXyww, kLayerModifierDivideW);
    // texld r3, t3_dw.xyw: right and up
    code[length++] = D3DSIO_TEX;
    code[length++] = layer_pixel_shader_destination(3, kLayerWriteAll, 0, false);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTexture, 3, kLayerSwizzleXyww, kLayerModifierDivideW);
    // texcrd r4.rgb, t6_dw.xyw: the fragment depth
    code[length++] = D3DSIO_TEXCOORD;
    code[length++] = layer_pixel_shader_destination(4, kLayerWriteRgb, 0, false);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTexture, 6, kLayerSwizzleXyww, kLayerModifierDivideW);
    // mov r2.g, r3.r
    code[length++] = D3DSIO_MOV;
    code[length++] = layer_pixel_shader_destination(2, kLayerWriteGreen, 0, false);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTemporary, 3, kLayerSwizzleRed);
    // mov r2.b, r5.r
    code[length++] = D3DSIO_MOV;
    code[length++] = layer_pixel_shader_destination(2, kLayerWriteBlue, 0, false);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTemporary, 5, kLayerSwizzleRed);
    // sub r2.rgb, r2, r4.r: three texels less the fragment
    code[length++] = D3DSIO_SUB;
    code[length++] = layer_pixel_shader_destination(2, kLayerWriteRgb, 0, false);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTemporary, 2);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTemporary, 4, kLayerSwizzleRed);
    // mov r3.r, r4.r: the fragment depth kept while r4 takes the colour
    code[length++] = D3DSIO_MOV;
    code[length++] = layer_pixel_shader_destination(3, kLayerWriteRed, 0, false);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTemporary, 4, kLayerSwizzleRed);
    for (int stage = 0; stage < kLayerClientStages; ++stage) {
        for (int channel_index = 0; channel_index < kLayerStageChannels; ++channel_index) {
            const LayerStageChannel& channel = description.channels[stage][channel_index];
            unsigned mask = channel_index == kLayerColourChannel ? kLayerWriteRgb : kLayerWriteAlpha;
            // stage 0 without an op: diffuse; stage 1: current stays
            if (!channel.operation) {
                if (stage == 0) {
                    code[length++] = D3DSIO_MOV;
                    code[length++] = layer_pixel_shader_destination(4, mask, 0, true);
                    code[length++] = layer_pixel_shader_source(kLayerRegisterInput, 0);
                }
                continue;
            }
            if (channel.operation == kLayerChannelSelect) {
                code[length++] = D3DSIO_MOV;
                code[length++] = layer_pixel_shader_destination(4, mask, channel.shift, true);
                code[length++] = layer_pixel_shader_argument(
                    description, stage, channel.first, channel.first_modifiers);
            } else {
                code[length++] = D3DSIO_MUL;
                code[length++] = layer_pixel_shader_destination(4, mask, channel.shift, true);
                code[length++] = layer_pixel_shader_argument(
                    description, stage, channel.first, channel.first_modifiers);
                code[length++] = layer_pixel_shader_argument(
                    description, stage, channel.second, channel.second_modifiers);
            }
        }
    }
    // phase: the fourth texel needs a sampler the first phase has no register for. r4's alpha, written before it, is
    // read after it: both supported layers make nothing of the marker, so every temporary keeps its whole value
    // across it
    code[length++] = D3DSIO_PHASE;
    // texld r5, t4_dw.xyw: left and down
    code[length++] = D3DSIO_TEX;
    code[length++] = layer_pixel_shader_destination(5, kLayerWriteAll, 0, false);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTexture, 4, kLayerSwizzleXyww, kLayerModifierDivideW);
    // sub r2.a, r5.r, r3.r
    code[length++] = D3DSIO_SUB;
    code[length++] = layer_pixel_shader_destination(2, kLayerWriteAlpha, 0, false);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTemporary, 5, kLayerSwizzleRed);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTemporary, 3, kLayerSwizzleRed);
    // cmp r2, r2, c2, c0: 1 for each texel not in front of the fragment
    code[length++] = D3DSIO_CMP;
    code[length++] = layer_pixel_shader_destination(2, kLayerWriteAll, 0, false);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTemporary, 2);
    code[length++] = layer_pixel_shader_source(kLayerRegisterConstant, 2);
    code[length++] = layer_pixel_shader_source(kLayerRegisterConstant, 0);
    // dp4 r3.r, r2, c2: how many
    code[length++] = D3DSIO_DP4;
    code[length++] = layer_pixel_shader_destination(3, kLayerWriteRed, 0, false);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTemporary, 2);
    code[length++] = layer_pixel_shader_source(kLayerRegisterConstant, 2);
    // sub r3.r, r3.r, c3.r: less a half
    code[length++] = D3DSIO_SUB;
    code[length++] = layer_pixel_shader_destination(3, kLayerWriteRed, 0, false);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTemporary, 3, kLayerSwizzleRed);
    code[length++] = layer_pixel_shader_source(kLayerRegisterConstant, 3, kLayerSwizzleRed);
    // cmp r0, r3.r, r4, c0: the colour where the farthest texel is not in front, nothing otherwise
    code[length++] = D3DSIO_CMP;
    code[length++] = layer_pixel_shader_destination(0, kLayerWriteAll, 0, false);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTemporary, 3, kLayerSwizzleRed);
    code[length++] = layer_pixel_shader_source(kLayerRegisterTemporary, 4);
    code[length++] = layer_pixel_shader_source(kLayerRegisterConstant, 0);
    code[length++] = D3DPS_END();
    DWORD handle = 0;
    if (FAILED(device->CreatePixelShader(code, &handle)) || !handle) {
        handle = 0;
        engine_failure(kFailureGraphics, "effects layer pixel shader");
    }
    LayerPixelShader* made = layer_pixel_shader_entry(key, true);
    // no memory for the entry: the shader goes back and the client draws this one, as when the device refuses it
    if (!made) {
        if (handle) {
            device->DeletePixelShader(handle);
        }
        return 0;
    }
    made->handle = handle;
    return handle;
}
// the shader for a stage description, found by its key, made the first time
inline DWORD layer_pixel_shader_for(IDirect3DDevice8* device, const LayerStageDescription& description) {
    unsigned long long key = layer_stage_description_key(description);
    if (const LayerPixelShader* known = layer_pixel_shader_entry(key, false)) {
        return known->handle;
    }
    return layer_pixel_shader_make(device, description, key);
}
// the two client stages' sample states layer_draw_setup saves and layer_draw_teardown puts back
constexpr int kLayerSampleStateCount = 5;
static const D3DTEXTURESTAGESTATETYPE kLayerSampleStates[kLayerSampleStateCount] = {
    D3DTSS_ADDRESSU, D3DTSS_ADDRESSV, D3DTSS_MAGFILTER, D3DTSS_MINFILTER, D3DTSS_MIPFILTER
};
// the constant rows a draw carries: the transform block (c0 to c4), the depth, fog and texture block (c5 to c9) and
// the lighting block
constexpr DWORD kLayerTransformRows = 5;
constexpr DWORD kLayerDepthFogRows = 5;
const int kLayerLightingConstantRows = 43;  // c10..c52
constexpr int kLayerRecordBlendStates = 2;  // the draw's SRCBLEND and DESTBLEND, put back after the coverage pass
// One draw the layer takes (layer_draw fills it), as layer_draw_issue makes it: the primitives from the client's stream
// (start_vertex: the first vertex), the layer's two shaders and their constants, and how it blends. texture0, the
// stage-0 texture, is read by the debug build's checks.
struct LayerDrawRecord {
    D3DPRIMITIVETYPE primitive_type;
    UINT primitive_count;
    std::uint32_t start_vertex;
    DWORD pixel_shader;
    DWORD vertex_shader;
    bool lit;
    float transform_constants[kLayerTransformRows * kFloatsPerConstant];
    float depth_fog_constants[kLayerDepthFogRows * kFloatsPerConstant];
    float factor[kFloatsPerConstant];
    float lighting_constants[kLayerLightingConstantRows * kFloatsPerConstant];
    IDirect3DBaseTexture8* texture0;
    bool additive;
    DWORD render_states[kLayerRecordBlendStates];
};
}  // namespace
