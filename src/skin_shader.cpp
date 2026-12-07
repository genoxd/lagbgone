// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the GPU skinning (skin.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "skin.h"
#include "shader_asm.h"
#include "shadow.h"
namespace {
// the shader's constant layout (described above skin_vertex_shader_build): four floats a register, three registers a
// bone, four a light
constexpr int kSkinRegistersPerLight = 4;
constexpr int kSkinConstantWorldViewProjection = 0;  // c0-c3
constexpr int kSkinConstantWorldViewRotation = 4;  // c4-c6
constexpr int kSkinConstantWorldView = 7;  // c7-c9
constexpr int kSkinConstantTexture1 = 10;  // c10-c12
constexpr int kSkinConstantAmbient = 13;
constexpr int kSkinConstantFlags = 14;  // (0, 1, stage-0 transform flag, stage-1 transform flag)
constexpr int kSkinConstantStage1Selector = 15;
constexpr int kSkinConstantStage0Selector = 16;
constexpr int kSkinConstantFog = 17;
constexpr int kSkinConstantTexture0 = 18;  // c18-c21
const int kSkinLightBase = 22;  // c22: light 0's first register
constexpr int kSkinLightCount = 8;  // the device's lights, all of which the shader can take
constexpr int kSkinLightTypes = 3;  // off, directional, point: a light configuration's key counts in base 3
// skin_saved_vertex_constants_: the client's constants c0 to c95, which the skinning's c0 to c254 are put back over.
// The client sets no register above c18 and reads none above it: its only SetVertexShaderConstant calls are the zone
// draw's, of c0 (4), c4 (1), c5 (5 and 6), c11 (one register a point light, at most 4) and c15 (4); it never calls
// GetVertexShaderConstant, and the programs that read them are its five zone programs. Of the engine, the layer saves
// and puts back c0 to c95 around its own draws, the zone flush and the shadow mask's replay set every register their
// programs read and put back what they wrote: nothing reads a register above c95 that the skinning wrote but the
// skinning itself, whose palette note goes where those are written over.
constexpr int kSkinSavedConstantRegisters = 96;
// a client write the state cache keeps (h_SetVertexShaderConstant clamps it to kKeptVertexConstants) lands inside the
// save (skin_constants_written)
static_assert(
    kSkinSavedConstantRegisters >= kKeptVertexConstants, "every register the cache keeps of the client's is saved");
// a light's type in a light configuration (skin_vertex_shader_build's types[i])
constexpr unsigned char kSkinLightOff = 0;
constexpr unsigned char kSkinLightDirectional = 1;
constexpr unsigned char kSkinLightPoint = 2;
// ---- the skinning vertex shader, assembled here per light configuration (vs_1_1 tokens) ----
// Inputs: v0 = (posA.xyz, wA), v1 = (posB.xyz, wB), v2 = nA, v3 = nB, v4 = (bone A constant base, bone B base) as
// floats, v5 = uv (stream 2). Constants: c0-c3 world-view-projection columns; c4-c6 world-view rotation columns; c7-c9
// world-view columns with translation; c10-c12 texture-1 matrix columns; c13 = global ambient * Ma + emissive +
// directional ambients * Ma, w = Md.a (1, 1, 1, 1 with lighting off); c14 = (0, 1, stage-0 transform flag, stage-1
// transform flag); c15 /
// c16 = stage 1 / stage 0 coordinate selectors (x the uv, y the view-space normal, z the reflection vector, w the
// view-space position); c17 = fog (1 / (end - start), end, vertex-fog flag, range flag); c18-c21 texture-0 matrix
// columns (four, for the projected count-4 transform); c22 + 4 i = light i: its direction towards the light
// (directional) or position (point) in view space, diffuse * Md, (atten0, atten1, atten2, range), ambient * Ma (point);
// bones from c54, three columns each. The lit colour follows the fixed-function rules of Direct3D 8: view space, normal
// normalised, N.L clamped to 0..1, point attenuation 1 / (a0 + a1 d + a2 d^2) cut at the range, a point light's ambient
// attenuated, the sum with c13 saturated, alpha = Md.a. Vertex fog is the factor a vertex shader hands the pipeline:
// sat((end - d) / (end - start)) with d = |z| or the view-space distance under range fog, 1 when the draw has no vertex
// fog (table fog stays the pipeline's own). Each texture stage's coordinates are the uv, the view-space normal, the
// reflection vector or the view-space position as its TEXCOORDINDEX asks, through its texture matrix when its transform
// flags are set; stage 0 writes four components so a projected count-4 transform divides as the pipeline expects.
// types[i]: 0 off, 1 directional, 2 point; returns the instruction count
int skin_vertex_shader_build(const unsigned char* types, shader_assembly::ShaderProgram& program) {
    using namespace shader_assembly;
    program.token_count = 0;
    program.instruction_count = 0;
    program.tokens[program.token_count++] = D3DVS_VERSION(1, 1);
    const DWORD zero = source_register(C, kSkinConstantFlags, "x");
    const DWORD one = source_register(C, kSkinConstantFlags, "y");
    // through a temporary: one Direct3D 8 layer mistranslates a0 loaded from an input register
    program.mov(destination_register(R, 11, X), source_register(V, 4, "x"));
    program.mov(destination_register(A, 0, X), source_register(R, 11, "x"));
    program.dp4(destination_register(R, 0, X), source_register(V, 0), source_register(C, 0, "xyzw", false, true));
    program.dp4(destination_register(R, 0, Y), source_register(V, 0), source_register(C, 1, "xyzw", false, true));
    program.dp4(destination_register(R, 0, Z), source_register(V, 0), source_register(C, 2, "xyzw", false, true));
    program.dp3(destination_register(R, 1, X), source_register(V, 2), source_register(C, 0, "xyzw", false, true));
    program.dp3(destination_register(R, 1, Y), source_register(V, 2), source_register(C, 1, "xyzw", false, true));
    program.dp3(destination_register(R, 1, Z), source_register(V, 2), source_register(C, 2, "xyzw", false, true));
    program.mov(destination_register(R, 11, X), source_register(V, 4, "y"));
    program.mov(destination_register(A, 0, X), source_register(R, 11, "x"));
    program.dp4(destination_register(R, 2, X), source_register(V, 1), source_register(C, 0, "xyzw", false, true));
    program.dp4(destination_register(R, 2, Y), source_register(V, 1), source_register(C, 1, "xyzw", false, true));
    program.dp4(destination_register(R, 2, Z), source_register(V, 1), source_register(C, 2, "xyzw", false, true));
    program.dp3(destination_register(R, 3, X), source_register(V, 3), source_register(C, 0, "xyzw", false, true));
    program.dp3(destination_register(R, 3, Y), source_register(V, 3), source_register(C, 1, "xyzw", false, true));
    program.dp3(destination_register(R, 3, Z), source_register(V, 3), source_register(C, 2, "xyzw", false, true));
    // skinned position (actor space)
    program.add(destination_register(R, 0, XYZ), source_register(R, 0), source_register(R, 2));
    program.mov(destination_register(R, 0, W), one);
    program.add(destination_register(R, 1, XYZ), source_register(R, 1), source_register(R, 3));  // skinned normal
    program.dp4(
        destination_register(O, 0, X), source_register(R, 0), source_register(C, kSkinConstantWorldViewProjection));
    program.dp4(
        destination_register(O, 0, Y), source_register(R, 0), source_register(C, kSkinConstantWorldViewProjection + 1));
    program.dp4(
        destination_register(O, 0, Z), source_register(R, 0), source_register(C, kSkinConstantWorldViewProjection + 2));
    program.dp4(
        destination_register(O, 0, W), source_register(R, 0), source_register(C, kSkinConstantWorldViewProjection + 3));
    // view-space normal, normalised
    program.dp3(
        destination_register(R, 7, X), source_register(R, 1), source_register(C, kSkinConstantWorldViewRotation));
    program.dp3(
        destination_register(R, 7, Y), source_register(R, 1), source_register(C, kSkinConstantWorldViewRotation + 1));
    program.dp3(
        destination_register(R, 7, Z), source_register(R, 1), source_register(C, kSkinConstantWorldViewRotation + 2));
    program.dp3(destination_register(R, 7, W), source_register(R, 7), source_register(R, 7));
    program.rsq(destination_register(R, 7, W), source_register(R, 7, "w"));
    program.mul(destination_register(R, 7, XYZ), source_register(R, 7), source_register(R, 7, "w"));
    // view-space position
    program.dp4(destination_register(R, 3, X), source_register(R, 0), source_register(C, kSkinConstantWorldView));
    program.dp4(destination_register(R, 3, Y), source_register(R, 0), source_register(C, kSkinConstantWorldView + 1));
    program.dp4(destination_register(R, 3, Z), source_register(R, 0), source_register(C, kSkinConstantWorldView + 2));
    program.mov(destination_register(R, 3, W), one);
    bool first = true;
    for (int light = 0; light < kSkinLightCount; ++light) {
        if (!types[light]) {
            continue;
        }
        int light_register = kSkinLightBase + kSkinRegistersPerLight * light;
        if (types[light] == kSkinLightDirectional) {
            program.dp3(destination_register(R, 5, X), source_register(R, 7), source_register(C, light_register));
            program.max_(destination_register(R, 5, X), source_register(R, 5, "x"), zero);
            program.min_(destination_register(R, 5, X), source_register(R, 5, "x"), one);
            if (first) {
                program.mul(
                    destination_register(R, 6, XYZ), source_register(C, light_register + 1), source_register(R, 5, "x")
                );
            } else {
                program.mad(
                    destination_register(R, 6, XYZ),
                    source_register(C, light_register + 1),
                    source_register(R, 5, "x"),
                    source_register(R, 6));
            }
        } else {
            // towards the light, unit; d^2, 1/d
            program.sub(destination_register(R, 4, XYZ), source_register(C, light_register), source_register(R, 3));
            program.dp3(destination_register(R, 4, W), source_register(R, 4), source_register(R, 4));
            program.rsq(destination_register(R, 5, W), source_register(R, 4, "w"));
            program.mul(destination_register(R, 4, XYZ), source_register(R, 4), source_register(R, 5, "w"));
            program.mul(destination_register(R, 5, Z), source_register(R, 4, "w"), source_register(R, 5, "w"));  // d
            program.mad(
                destination_register(R, 5, Y),
                source_register(C, light_register + 2, "z"),
                source_register(R, 4, "w"),
                source_register(C, light_register + 2, "x"));
            program.mad(
                destination_register(R, 5, Y),
                source_register(C, light_register + 2, "y"),
                source_register(R, 5, "z"),
                source_register(R, 5, "y"));
            program.rcp(destination_register(R, 5, Y), source_register(R, 5, "y"));
            // attenuation, cut at the range
            program.sge(
                destination_register(R, 5, Z), source_register(C, light_register + 2, "w"), source_register(R, 5, "z"));
            program.mul(destination_register(R, 5, Y), source_register(R, 5, "y"), source_register(R, 5, "z"));
            program.dp3(destination_register(R, 5, X), source_register(R, 7), source_register(R, 4));
            program.max_(destination_register(R, 5, X), source_register(R, 5, "x"), zero);
            program.min_(destination_register(R, 5, X), source_register(R, 5, "x"), one);
            program.mul(destination_register(R, 5, X), source_register(R, 5, "x"), source_register(R, 5, "y"));
            if (first) {
                program.mul(
                    destination_register(R, 6, XYZ), source_register(C, light_register + 1), source_register(R, 5, "x")
                );
            } else {
                program.mad(
                    destination_register(R, 6, XYZ),
                    source_register(C, light_register + 1),
                    source_register(R, 5, "x"),
                    source_register(R, 6));
            }
            // attenuated light ambient
            program.mad(
                destination_register(R, 6, XYZ),
                source_register(C, light_register + 3),
                source_register(R, 5, "y"),
                source_register(R, 6));
        }
        first = false;
    }
    if (first) {
        program.mov(destination_register(R, 6, XYZ), zero);
    }
    program.add(destination_register(R, 6, XYZ), source_register(R, 6), source_register(C, kSkinConstantAmbient));
    program.max_(destination_register(R, 6, XYZ), source_register(R, 6), zero);
    program.min_(destination_register(R, 6, XYZ), source_register(R, 6), one);
    program.mov(destination_register(OD, 0, XYZ), source_register(R, 6));
    program.mov(destination_register(OD, 0, W), source_register(C, kSkinConstantAmbient, "w"));
    // fog: |z|
    program.max_(destination_register(R, 2, Y), source_register(R, 3, "z"), source_register(R, 3, "z", true));
    // the view-space distance (rcp of rsq: 0 at a zero length)
    program.dp3(destination_register(R, 2, Z), source_register(R, 3), source_register(R, 3));
    program.rsq(destination_register(R, 2, W), source_register(R, 2, "z"));
    program.rcp(destination_register(R, 2, Z), source_register(R, 2, "w"));
    // range fog takes the distance
    program.sub(destination_register(R, 2, Z), source_register(R, 2, "z"), source_register(R, 2, "y"));
    program.mad(
        destination_register(R, 2, Y),
        source_register(R, 2, "z"),
        source_register(C, kSkinConstantFog, "w"),
        source_register(R, 2, "y"));
    program.sub(destination_register(R, 2, Y), source_register(C, kSkinConstantFog, "y"), source_register(R, 2, "y"));
    program.mul(destination_register(R, 2, Y), source_register(R, 2, "y"), source_register(C, kSkinConstantFog, "x"));
    program.max_(destination_register(R, 2, Y), source_register(R, 2, "y"), zero);
    program.min_(destination_register(R, 2, Y), source_register(R, 2, "y"), one);
    // 1 without vertex fog. Two instructions: a vs_1_1 instruction may read one constant register, and a mad would
    // read two (c17 and c14's 1.0)
    program.sub(destination_register(R, 2, Y), source_register(R, 2, "y"), one);
    program.mul(destination_register(R, 2, Y), source_register(R, 2, "y"), source_register(C, kSkinConstantFog, "z"));
    program.add(destination_register(O, 1, X), source_register(R, 2, "y"), one);
    // E = normalised eye-to-vertex
    program.dp3(destination_register(R, 8, W), source_register(R, 3), source_register(R, 3));
    program.rsq(destination_register(R, 8, W), source_register(R, 8, "w"));
    program.mul(destination_register(R, 8, XYZ), source_register(R, 3), source_register(R, 8, "w"));
    // R = E - 2 (N.E) N
    program.dp3(destination_register(R, 9, X), source_register(R, 7), source_register(R, 8));
    program.add(destination_register(R, 9, X), source_register(R, 9, "x"), source_register(R, 9, "x"));
    program.mad(
        destination_register(R, 9, XYZ), source_register(R, 7), source_register(R, 9, "x", true), source_register(R, 8)
    );
    // stage 0: selector c16, matrix c18-c21, four outputs; stage 1: c15, c10-c12, three
    constexpr int kTextureStages = 2;  // the two stages the shader makes coordinates for
    for (int stage = 0; stage < kTextureStages; ++stage) {
        int selector = stage == 0 ? kSkinConstantStage0Selector : kSkinConstantStage1Selector;
        int matrix = stage == 0 ? kSkinConstantTexture0 : kSkinConstantTexture1;
        const char* transform_flag = stage == 0 ? "z" : "w";
        unsigned output_mask = stage == 0 ? XYZW : XYZ;
        program.mul(destination_register(R, 10, XYZ), source_register(V, 5), source_register(C, selector, "x"));
        program.mad(
            destination_register(R, 10, XYZ),
            source_register(R, 7),
            source_register(C, selector, "y"),
            source_register(R, 10));
        program.mad(
            destination_register(R, 10, XYZ),
            source_register(R, 9),
            source_register(C, selector, "z"),
            source_register(R, 10));
        program.mad(
            destination_register(R, 10, XYZ),
            source_register(R, 3),
            source_register(C, selector, "w"),
            source_register(R, 10));
        program.mov(destination_register(R, 10, W), one);
        program.dp4(destination_register(R, 11, X), source_register(R, 10), source_register(C, matrix));
        program.dp4(destination_register(R, 11, Y), source_register(R, 10), source_register(C, matrix + 1));
        program.dp4(destination_register(R, 11, Z), source_register(R, 10), source_register(C, matrix + 2));
        if (stage == 0) {
            program.dp4(destination_register(R, 11, W), source_register(R, 10), source_register(C, matrix + 3));
        }
        program.sub(destination_register(R, 11, output_mask), source_register(R, 11), source_register(R, 10));
        program.mad(
            destination_register(OT, stage, output_mask),
            source_register(R, 11),
            source_register(C, kSkinConstantFlags, transform_flag),
            source_register(R, 10));
    }
    program.tokens[program.token_count++] = D3DVS_END();
    return program.instruction_count;
}
// One shader per light configuration (key = sum of types[i] * 3^i), made at the configuration's first draw: the key's
// 8 lights of 3 types allow 6,561. The draws, the bind note (skin_vertex_shader_bound_) and the shadow batcher's
// records keep a shader's number, its place in the array (the elements move when the array grows).
GrowingArray<SkinShaderVariant> skin_shader_variants_;
int skin_shader_variant_count_ = 0;
// a light configuration's shader number, by its key plus kSkinVariantKeyOffset
GrowingTable<int> skin_variant_by_key_;
constexpr unsigned kSkinVariantKeyOffset = 1;  // the table refuses key 0, and configuration 0 (every light off) is one
SkinMesh* skin_current_mesh_ = nullptr;
int skin_current_variant_ = -1;
std::uint32_t skin_current_palette_serial_ = 0;
// A composite or replay round-trips the device's shader, states and stream through the hooks (device_state_save,
// device_state_restore): the hooks must hold the client's own shader again afterwards, which may be a mesh handle the
// skinning path keeps off the device until that mesh's draw. A restore that wrote the device's handle over the
// remembered one between a skinned part's SetVertexShader and its draw would send the part to the device as a
// fixed-function draw of a skinning vertex layout. The palette goes up again at the next skinned draw, since the
// restore in the hook may have put the client's constants over it.
inline void skin_pass_keep(SkinPassKeep& kept) {
    kept.vertex_shader = cache_.vertex_shader;
    kept.vertex_shader_known = cache_.vertex_shader_known;
}
inline void skin_pass_put_back(const SkinPassKeep& kept) {
    cache_.vertex_shader = kept.vertex_shader;
    cache_.vertex_shader_known = kept.vertex_shader_known;
    skin_current_mesh_ = nullptr;
}
// the skinning shader variant bound on the device, or -1
int skin_vertex_shader_bound_ = -1;
IDirect3DVertexBuffer8* skin_vertex_buffer_bound_ = nullptr;
float skin_saved_vertex_constants_[kSkinSavedConstantRegisters * kFloatsPerConstant];
bool skin_saved_ok_ = false;
// The skinning is about to give up one of its vertex buffers: the bound-buffer note, the state cache's stream 0 and the
// device let go of it, so no later bind of the cached stream (capture_stream_back, trim_draw, shadow_batch_replay)
// hands the device a freed buffer. The add-on binds its buffers only in skin_issue_draw, which notes them in the cache,
// and in shadow_batch_replay, which leaves one bound only where the cache does not know stream 0 and so names it
// nowhere.
void skin_buffer_unbind(IDirect3DVertexBuffer8* buffer) {
    if (skin_vertex_buffer_bound_ == buffer) {
        skin_vertex_buffer_bound_ = nullptr;
    }
    if (!cache_.stream_known[0] || cache_.stream_buffers[0] != buffer) {
        return;
    }
    // inside the recording of a state block the call would go into the client's block, not to the device
    if (!recording_ && device_) {
        LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(device_, 0, nullptr, 0);
    }
    cache_.stream_known[0] = false;
}
// The client's vertex-shader constants back where the skinned draws wrote c0 and up (skin_issue_draw saved them before
// its first upload)
inline bool skin_constants_back(IDirect3DDevice8* device) {
    if (skin_vertex_shader_bound_ != -1 && skin_saved_ok_) {
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(
            device, 0, skin_saved_vertex_constants_, kSkinSavedConstantRegisters);
        skin_saved_ok_ = false;
        return true;
    }
    return false;
}
// Another part bound the device itself (the sharing's stream, the probe pass's restore): the skinning shader and buffer
// are bound again at the next skinned draw; with the palette as well after a replay or a zone flush, which wrote
// constants over it.
void skin_unbound() {
    skin_vertex_shader_bound_ = -1;
    skin_vertex_buffer_bound_ = nullptr;
}
// the same, and the palette is uploaded again at the next skinned draw
void skin_unbound_with_palette() {
    skin_vertex_shader_bound_ = -1;
    skin_vertex_buffer_bound_ = nullptr;
    skin_current_mesh_ = nullptr;
}
// h_ApplyStateBlock: the block may have set the shader, stream 0 or constants on the device: the skinned draw binds
// again (a mesh drawn with the client's handle over the skinning buffer sits at its bone origin)
void skin_block_applied() {
    if (skin_vertex_shader_bound_ != -1 || skin_vertex_buffer_bound_) {
        skin_vertex_shader_bound_ = -1;
        skin_vertex_buffer_bound_ = nullptr;
        skin_current_mesh_ = nullptr;
    }
}
// h_SetVertexShaderConstant: the client's upload of `written` registers from `first_register` (`asked` asked)
void skin_constants_written(DWORD first_register, const void* data, DWORD asked, DWORD written) {
    // written while the skinning shader is bound: the restore at the client's next shader carries it
    if (skin_vertex_shader_bound_ != -1 && skin_saved_ok_) {
        std::memcpy(
            skin_saved_vertex_constants_ + first_register * kFloatsPerConstant,
            data,
            written * kFloatsPerConstant * sizeof(float));
    }
    // the client wrote over the palette: uploaded again at the next skinned draw
    if (first_register + asked > static_cast<DWORD>(kSkinBoneBase) && skin_current_mesh_) {
        skin_current_mesh_ = nullptr;
    }
}
// h_SetVertexShader, the client's own shader: the skinning shader wrote c0 and up, so the client's constants go back
// before it runs
void skin_client_shader(IDirect3DDevice8* device) {
    skin_constants_back(device);
    skin_vertex_shader_bound_ = -1;
}
// h_DrawPrimitiveUP, h_DrawIndexedPrimitiveUP: native D3D8 unbinds stream 0 after a user-pointer draw: the next skinned
// draw must bind its buffer again
void skin_stream_unbound() {
    skin_vertex_buffer_bound_ = nullptr;
}
// the shader of one light configuration (the shadow batcher's replay binds the variant each record was drawn with)
inline DWORD skin_shader_variant_handle(int shader_variant) {
    return skin_shader_variants_[shader_variant].handle;
}

// the entry of a mesh resource, or null
SkinMesh* skin_mesh_find(void* resource) {
    SkinMesh** entry = skin_meshes_by_resource_.find(reinterpret_cast<std::uintptr_t>(resource));
    return entry ? *entry : nullptr;
}
// the entry built on a mesh object, or null
SkinMesh* skin_mesh_by_object(const std::uint8_t* mesh) {
    SkinMesh** entry = skin_meshes_by_object_.find(reinterpret_cast<std::uintptr_t>(mesh));
    return entry ? *entry : nullptr;
}
// render thread, before a lookup a dead object's entry could answer: the releases other threads queued applied
// (model_release.cpp)
inline void skin_releases_apply();
// the built entry drawn with a shader handle, or null; always inlined: h_SetVertexShader and h_DrawIndexedPrimitive
// ask at every call
__attribute__((always_inline)) inline SkinMesh* skin_mesh_by_handle(DWORD handle) {
    skin_releases_apply();
    SkinMesh** entry = skin_meshes_by_handle_.find(handle);
    return entry ? *entry : nullptr;
}
// the release hooks' counts, as skin.h describes them
extern "C" {
unsigned int lagb_skin_rel[kSkinReleaseCount] = {};
// the leak gauge, refreshed every 16th frame: [0] live (built, valid) entries, [1] the places made for entries since
// the last skin_meshes_release, which is the most entries alive at once (a place is reused before another is made)
// What lagb_skin_table holds, by position
enum SkinTable { kSkinTableLive = 0, kSkinTableSlotsUsed = 1, kSkinTableCounts = 2 };
unsigned int lagb_skin_table[kSkinTableCounts] = {};
}
// the leak gauge brought up to now (h_Present, every 16th frame)
void skin_table_gauge() {
    const std::size_t blocks = skin_mesh_blocks_.count();
    lagb_skin_table[kSkinTableLive] = skin_live_meshes_;
    lagb_skin_table[kSkinTableSlotsUsed] = blocks ? static_cast<unsigned int>(
        (blocks - 1) * kSkinMeshesPerBlock + skin_mesh_block_used_) : 0;
}
// Once a frame (Present), outside the draws: the tables doubled now where an insert inside a hook would soon have to.
void skin_tables_grow_ahead() {
    skin_meshes_by_resource_.grow_ahead();
    skin_meshes_by_object_.grow_ahead();
    skin_meshes_by_handle_.grow_ahead();
    skin_claims_.grow_ahead();
    skin_variant_by_key_.grow_ahead();
    // the answers' inner tables grow only at a pair's first answer, which asks the device up to six times anyway
    skin_handle_compatibilities_.grow_ahead();
}
// a buffer's claim, or null; good until the next change to the buffer map
SkinClaim* skin_claim_find(void* vertex_buffer) {
    return skin_claims_.find(reinterpret_cast<std::uintptr_t>(vertex_buffer));
}
// A claim out of its mesh's list. Its neighbours are found by their buffers (a find moves nothing in the map).
void skin_claim_unlink(const SkinClaim& claim) {
    if (!claim.previous_claim) {
        claim.mesh->first_claim = claim.next_claim;
    } else if (SkinClaim* previous = skin_claim_find(claim.previous_claim)) {
        previous->next_claim = claim.next_claim;
    }
    if (SkinClaim* next = skin_claim_find(claim.next_claim)) {
        next->previous_claim = claim.previous_claim;
    }
}
// A claim at the head of its mesh's list.
void skin_claim_link(void* vertex_buffer, SkinClaim& claim) {
    claim.previous_claim = nullptr;
    claim.next_claim = claim.mesh->first_claim;
    if (SkinClaim* next = skin_claim_find(claim.next_claim)) {
        next->previous_claim = vertex_buffer;
    }
    claim.mesh->first_claim = vertex_buffer;
}
// The buffer claimed by a mesh and variant at this frame's refresh (from another mesh, if that one held it); false when
// the map could get no memory for it.
bool skin_claim_make(void* vertex_buffer, SkinMesh* skin_mesh, int variant) {
    if (!vertex_buffer || !skin_mesh) {
        return true;
    }
    SkinClaim* claim = skin_claims_.insert(reinterpret_cast<std::uintptr_t>(vertex_buffer));
    if (!claim) {
        return false;
    }
    if (claim->mesh != skin_mesh) {
        if (claim->mesh) {
            skin_claim_unlink(*claim);
        }
        claim->vertex_buffer = vertex_buffer;
        claim->mesh = skin_mesh;
        skin_claim_link(vertex_buffer, *claim);
    }
    claim->variant = variant;
    claim->stamp = lagb_dev.present;
    lagb_skin_vbmap[kSkinClaimsNow] = static_cast<unsigned int>(skin_claims_.count());
    return true;
}
// A claim goes: out of its mesh's list and out of the map. The pointer is no good afterwards.
void skin_claim_kill(SkinClaim* claim) {
    if (!claim) {
        return;
    }
    void* vertex_buffer = claim->vertex_buffer;
    skin_claim_unlink(*claim);
    skin_claims_.erase(reinterpret_cast<std::uintptr_t>(vertex_buffer));
    lagb_skin_vbmap[kSkinClaimsNow] = static_cast<unsigned int>(skin_claims_.count());
}
// h_SetStreamSource: a mapped buffer bound is passed through (it may be another model's now); the skinned draw binds
// its own buffer
void skin_stream_set(UINT stream) {
    if (stream == 0) {
        skin_vertex_buffer_bound_ = nullptr;
    }
}
// The entry no longer found by its resource, its mesh object or its shader handle (an index names it only where it
// holds the key).
void skin_index_erase(GrowingTable<SkinMesh*>& index, std::uintptr_t key, const SkinMesh* skin_mesh) {
    SkinMesh** holder = index.find(key);
    if (holder && *holder == skin_mesh) {
        index.erase(key);
    }
}
// the entry out of the three indexes
void skin_mesh_unindex(const SkinMesh& skin_mesh) {
    skin_index_erase(skin_meshes_by_resource_, reinterpret_cast<std::uintptr_t>(skin_mesh.resource), &skin_mesh);
    skin_index_erase(skin_meshes_by_object_, reinterpret_cast<std::uintptr_t>(skin_mesh.mesh), &skin_mesh);
    skin_index_erase(skin_meshes_by_handle_, skin_mesh.handle, &skin_mesh);
}
// The entry goes: its GPU buffers, its claims, its keys; its place is the next build's. The shadow-mask batching's
// records of it are dropped with it (shadow_batch.cpp). An entry already dropped stays as it is.
void skin_mesh_drop(SkinMesh& skin_mesh) {
    if (!skin_mesh.resource) {
        return;
    }
    for (int variant = 0; variant < kSkinVariants; ++variant) {
        SkinMeshVariant& skin_variant = skin_mesh.variants[variant];
        if (skin_variant.vertex_buffer) {
            // a debug build's `debug releases` counts what names the buffer before the device lets go of it and after
            LAGB_DEBUG_ONLY(debug_skin_buffer_before_unbind(kDebugSkinGpuDrop, skin_variant.vertex_buffer));
            skin_buffer_unbind(skin_variant.vertex_buffer);
            LAGB_DEBUG_ONLY(debug_skin_buffer_given_up(kDebugSkinGpuDrop, skin_variant.vertex_buffer));
            skin_variant.vertex_buffer->Release();
            skin_variant.vertex_buffer = nullptr;
        }
        LAGB_DEBUG_ONLY(debug_skin_free_vertices(&skin_variant));
        skin_variant.built = false;
    }
    // every claim of the mesh: each kill takes the head of its list off
    while (SkinClaim* claim = skin_claim_find(skin_mesh.first_claim)) {
        skin_claim_kill(claim);
    }
    skin_mesh.first_claim = nullptr;
    skin_mesh_unindex(skin_mesh);
    if (skin_mesh.valid) {
        --skin_live_meshes_;
    }
    // the place is reused: the next build there must upload its palette
    skin_mesh.valid = false;
    skin_mesh.resource = nullptr;
    if (skin_current_mesh_ == &skin_mesh) {
        skin_current_mesh_ = nullptr;
    }
    shadow_mask_forget(skin_mesh);
    skin_mesh.next_free = skin_free_meshes_;
    skin_free_meshes_ = &skin_mesh;
}
}  // namespace
