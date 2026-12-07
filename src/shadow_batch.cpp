// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the shadow mask batcher (shadow.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "shadow.h"
#include "skin.h"
#include "layer.h"
#include "share.h"
namespace {
// The shadow mask: the client renders each body part's shadow silhouette into a texture the size of the back buffer
// and samples it on the very next draw, about a hundred write-then-read turns a frame with shadows on High. The shadow
// camera is an 11-degree lens fitted to one actor's bounding box, so the part fills the texture whatever its size; the
// mask is the size of the client's world texture (one setting pair sizes both). The client's projection into the mask
// is in 0..1 texture space. The code here keeps the client's mask, known by the client's own pointer to it
// (shadow_mask_pointer_install).
// the client's pointer to its shadow mask texture, from the constructor that creates it (shadow_mask_pointer_install)
IDirect3DBaseTexture8** shadow_mask_global_ = nullptr;
// the mask's level-0 surface and texture as the client's global names them (shadow_mask_is); no reference held: the
// client keeps the texture for the session and releases it at shutdown
IDirect3DSurface8* shadow_mask_client_surface_ = nullptr;
IDirect3DBaseTexture8* shadow_mask_client_texture_ = nullptr;

unsigned shadow_mask_client_width_ = 0;
unsigned shadow_mask_client_height_ = 0;
// is `surface` the client's shadow mask? The client's global names the texture; `surface` is the mask when it is that
// texture's level 0. (Its shape would not tell it apart: the screen-pass copy texture is built by the same
// constructor shape, depthless, world-sized, A8R8G8B8.)
bool shadow_mask_is(IDirect3DSurface8* surface) {
    IDirect3DBaseTexture8* texture = shadow_mask_global_ ? *shadow_mask_global_ : nullptr;
    if (!texture) {
        return false;
    }
    if (texture == shadow_mask_client_texture_ && surface == shadow_mask_client_surface_) {
        return true;
    }
    if (texture_level0(texture) != surface) {
        return false;
    }
    D3DSURFACE_DESC description = {};
    if (FAILED(surface->GetDesc(&description))) {
        return false;
    }
    shadow_mask_client_surface_ = surface;
    shadow_mask_client_texture_ = texture;
    shadow_mask_client_width_ = description.Width;
    shadow_mask_client_height_ = description.Height;
    return true;
}
// The client's own pointers to the two objects the hooks must recognise, read from the code that creates or uses them:
// the shadow mask's texture, kept in one global for the session (created by the first model owner, released at
// shutdown, never re-created), and the effect capture holder (a pointer to the object whose +4 is the texture; created
// at start-up, released at teardown). The mask's constructor shares its byte shape with the screen-pass copy's
// constructor, so it is reached through the model owner's constructor, whose first call it is.
// ModelOwner::ModelOwner: push esi; mov esi,ecx; lea ecx,[esi+0x48]; mov [esi],vtable; call
// ModelShadow::ModelShadow
const std::uint8_t kModelOwnerSignature[] = {
    0x56, 0x8b, 0xf1, 0x8d, 0x4e, 0x48, 0xc7, 0x06, 0xcc, 0xcc, 0xcc, 0xcc, 0xe8
};
// ModelShadow::ModelShadow: push esi; mov esi,ecx; mov [esi],vtable; mov eax,[the mask global]; test eax,eax; jne
const std::uint8_t kModelShadowConstructorSignature[] = {
    0x56, 0x8b, 0xf1, 0xc7, 0x06, 0xcc, 0xcc, 0xcc, 0xcc, 0xa1, 0xcc, 0xcc, 0xcc, 0xcc, 0x85, 0xc0, 0x75, 0x28
};
// The two pointers read at the engine's start: the shadow mask's from the constructor the model owner's constructor
// calls, and the capture holder's (capture_holder_install). False when one was not found (reported: engine_failure).
bool shadow_mask_pointer_install() {
    constexpr int kMatchesKept = 4;  // more matches of a signature are only counted
    constexpr int kConstructorCallOffset = 12;  // the model owner's call of the shadow's constructor: its last byte
    constexpr int kMaskGlobalOperandOffset = 10;  // the address in the constructor's `mov eax, [the mask global]`
    std::uint8_t* matches[kMatchesKept];
    int match_count = find_wildcard_pattern(kModelOwnerSignature, sizeof(kModelOwnerSignature), matches, kMatchesKept);
    if (match_count != 1) {
        engine_failure(kFailureMatch, "model owner constructor");
        return false;
    }
    std::int32_t call_displacement;
    std::memcpy(&call_displacement, matches[0] + kConstructorCallOffset + 1, kDisplacementBytes);
    std::uint8_t* constructor = matches[0] + kConstructorCallOffset + kRelativeBranchBytes + call_displacement;
    std::uint8_t* constructors[kMatchesKept];
    int constructor_count = find_wildcard_pattern(
        kModelShadowConstructorSignature, sizeof(kModelShadowConstructorSignature), constructors, kMatchesKept);
    bool matched = false;
    for (int index = 0; index < constructor_count; ++index) {
        if (constructors[index] == constructor) {
            matched = true;
        }
    }
    if (!matched) {
        engine_failure(kFailureMatch, "shadow constructor");
        return false;
    }
    std::uint32_t mask_global_address;
    std::memcpy(&mask_global_address, constructor + kMaskGlobalOperandOffset, sizeof(mask_global_address));
    shadow_mask_global_ = reinterpret_cast<IDirect3DBaseTexture8**>(mask_global_address);
    return capture_holder_install();
}
// Shadow mask batching: the client handles a shadowed actor part by part: draw the part, switch to the
// mask, draw the part's silhouette, switch back; after the last part it binds the mask once for the ground decal.
// The parts' own draws never sample the mask (one bind per actor, before the decal), so the mask's content matters only
// at that bind, and the mask has no depth: the silhouette draws can all be made then, in one pass. The switch to the
// mask is answered without switching; the clear, the viewport and the skinned draws that follow are recorded (the
// constants the skinned path prepares, the bone palette as it is now, the index buffer, the client's render and stage
// states at the first draw); the switch back is a no-op. When the client binds the mask, or at a switch to any other
// target, a copy from the mask or the end of the scene, the recording is replayed onto the mask and the client's state
// put back. A draw in the mask that is not a skinned draw the addon can replay makes the switch real for the rest of
// that part (`fallbacks`).
// [0] sessions (mask clears taken), [1] draws recorded, [2] replays, [3] draws replayed, [4] fallbacks, [5] records
// refused (the draw not prepared, or no memory), [6] replays at scene end, [7] replays at a foreign switch, [8] records
// whose mesh was gone, [9] replays before a copy
extern "C" {
int lagb_shadow_batch = 1;
volatile LONG lagb_shadow_batch_asked = kShadowBatchNotAsked;
unsigned int lagb_shadow_batch_stats[kShadowStats] = {};
}
// What lagb_shadow_batch_stats counts, by position. A replay's cause (shadow_batch_replay's why) is the position it is
// counted at besides kShadowStatReplays; the decal's bind of the mask passes kShadowStatReplays itself, counted once.
enum ShadowBatchStat {
    kShadowStatSessions = 0,  // mask clears taken
    kShadowStatDrawsRecorded = 1,
    kShadowStatReplays = 2,
    kShadowStatDrawsReplayed = 3,
    kShadowStatFallbacks = 4,
    kShadowStatRecordsRefused = 5,  // the draw not prepared, or no memory for its record
    kShadowStatReplaysAtSceneEnd = 6,
    kShadowStatReplaysAtForeignSwitch = 7,
    kShadowStatRecordsWithoutMesh = 8,
    kShadowStatReplaysBeforeCopy = 9
};
// the client's state at a session's first draw: render states, the two texture stages' states, eight textures
constexpr int kShadowRenderStates = 256;
constexpr int kShadowStages = 2;
constexpr int kShadowStageStates = 64;
constexpr int kShadowTextureStages = 8;
constexpr int kShadowAlphaStates = 3;  // ShadowBatchRecord::alpha_states: ALPHATESTENABLE, ALPHAREF, ALPHAFUNC
constexpr unsigned int kShadowStateUnknown = 0xffffffffu;  // a state the cache did not know, an index base not bound
// the skinning's palette as the replay uploads it: three registers a bone, four floats a register
constexpr int kShadowBatchPaletteFloats = kSkinMaxBones * kSkinRegistersPerBone * kFloatsPerConstant;
// One recorded silhouette draw. alpha_states: ALPHATESTENABLE, ALPHAREF, ALPHAFUNC as the cache has them
// (kShadowStateUnknown: not known); texture0: stage 0's texture, for parts drawn with a cutout; palette: the mesh's
// bone palette at the record, its first slot_count bones. The constructor does nothing, so the recording's push leaves
// a new record as it finds it (value-initialization would clear its 4 KB first); shadow_batch_record writes every
// field the replay reads.
struct ShadowBatchRecord {
    ShadowBatchRecord() {}
    SkinMesh* skin_mesh;
    int variant;
    int shader_variant;
    D3DPRIMITIVETYPE primitive_type;
    UINT min_index;
    UINT vertex_count;
    UINT start_index;
    UINT primitive_count;  // 0 once the record's mesh is forgotten (shadow_mask_forget): not replayed
    IDirect3DIndexBuffer8* index_buffer;
    UINT base_vertex_index;
    unsigned slot_count;
    IDirect3DBaseTexture8* texture0;
    DWORD alpha_states[kShadowAlphaStates];
    float constants[kSkinBoneBase * kFloatsPerConstant];
    float palette[kShadowBatchPaletteFloats];
    // the slot's buffer when the record was made, for a debug build's `debug releases`
    LAGB_DEBUG_ONLY(IDirect3DVertexBuffer8* recorded_buffer);
};
// A mask session's recorded draws, and the distinct index buffers they name, each held by a reference until the replay
// (a release on another thread cannot free one under a record). Nothing in the game's code bounds a session's draws:
// both grow. They are emptied where the session's replay ends (and at a new session's clear and shadow_batch_reset);
// their memory is kept from session to session and given back at the first shadow_batch_reset after a frame that
// recorded nothing (the frame's end, h_Present), and at a device reset and the unload (shadow_mask_release). The replay
// names each record's mesh by the record's own pointer, which the skinning keeps for as long as the mesh lives
// (shadow_mask_forget).
GrowingArray<ShadowBatchRecord> shadow_batch_records_;
GrowingArray<IDirect3DIndexBuffer8*> shadow_batch_index_buffers_;
bool shadow_batch_used_ = false;  // a draw was recorded since the last shadow_batch_reset
bool shadow_batch_held_ = false;  // the recording holds memory: a frame since its last release recorded a draw
// one draw's constants, prepared before its record is made: a draw the skinning refuses leaves no record behind
float shadow_batch_constants_[kSkinBoneBase * kFloatsPerConstant];
// the index buffers held for the recording given back
inline void shadow_batch_release_held() {
    for (std::size_t index = 0; index < shadow_batch_index_buffers_.count(); ++index) {
        if (shadow_batch_index_buffers_[index]) {
            shadow_batch_index_buffers_[index]->Release();
        }
    }
    shadow_batch_index_buffers_.clear();
}
// the index buffer held until the replay, once however many records name it; false when no memory can be had for it
bool shadow_batch_hold_index_buffer(IDirect3DIndexBuffer8* index_buffer) {
    for (std::size_t index = 0; index < shadow_batch_index_buffers_.count(); ++index) {
        if (shadow_batch_index_buffers_[index] == index_buffer) {
            return true;
        }
    }
    IDirect3DIndexBuffer8** held = shadow_batch_index_buffers_.push();
    if (!held) {
        return false;
    }
    index_buffer->AddRef();
    *held = index_buffer;
    return true;
}
// the client's switch to the mask was answered without switching: what follows is recorded
bool shadow_batch_in_mask_ = false;
// the switch to the mask was made for real (a fallback): nothing is recorded until the client switches out
bool shadow_batch_live_ = false;
bool shadow_batch_clear_pending_ = false;  // the session's clear is taken and still to be made on the mask
DWORD shadow_batch_clear_flags_ = 0;
D3DCOLOR shadow_batch_clear_color_ = 0;
// the client's render and stage states at a session's first draw, put back after the replay
struct ShadowBatchState {
    DWORD render_states[kShadowRenderStates];
    bool render_state_known[kShadowRenderStates];
    DWORD stage_states[kShadowStages][kShadowStageStates];
    bool stage_state_known[kShadowStages][kShadowStageStates];
    IDirect3DBaseTexture8* textures[kShadowTextureStages];
    bool texture_known[kShadowTextureStages];
    DWORD pixel_shader;
    bool taken;
};
ShadowBatchState shadow_batch_state_ = {};
// The recording dropped and its index buffers released, a `shadowbatch on|off` taken, and the recording's memory
// given back when nothing was recorded since the last reset.
void shadow_batch_reset() {
    LAGB_DEBUG_ONLY(debug_shadow_compare_frame_end());
    shadow_batch_release_held();
    shadow_batch_records_.clear();
    shadow_batch_in_mask_ = false;
    shadow_batch_live_ = false;
    shadow_batch_clear_pending_ = false;
    shadow_batch_state_.taken = false;
    // `shadowbatch on|off` taken here, where no session is open
    if (lagb_shadow_batch_asked >= 0) {
        lagb_shadow_batch = static_cast<int>(InterlockedExchange(&lagb_shadow_batch_asked, kShadowBatchNotAsked));
    }
    if (shadow_batch_used_) {
        shadow_batch_held_ = true;
    } else if (shadow_batch_held_) {
        shadow_batch_records_.release();
        shadow_batch_index_buffers_.release();
        shadow_batch_held_ = false;
    }
    shadow_batch_used_ = false;
}
// the mask's notes and the recording dropped, the recording's memory given back (a device reset, the unload)
void shadow_mask_release() {
    shadow_batch_reset();
    shadow_batch_records_.release();
    shadow_batch_index_buffers_.release();
    shadow_batch_held_ = false;
    shadow_mask_client_surface_ = nullptr;
    shadow_mask_client_texture_ = nullptr;
}
// Mesh drops seen off the drawing thread, and of them the ones a replay has answered (shadow_batch_draw_records).
// skin_mesh_drop, which forgets the mesh here, runs at Present for a release queued from another thread, but also
// inside the buffer release and creation hooks and the mesh refresh hook, whose threads the code does not establish
// (the debug build's `debug releases` counts those events off the drawing thread).
volatile LONG shadow_batch_forgets_elsewhere_ = 0;
LONG shadow_batch_forgets_answered_ = 0;
// A record of this mesh slot is not replayed: the slot's buffers are gone, and a build may take the slot for another
// mesh before the replay (the replay's own test sees a slot built again as valid and would draw its new buffer under
// the record's indices and palette). From another thread the recording, which the drawing thread may be growing, is
// not touched: the drop is counted, and the next replay draws none of its records.
void shadow_mask_forget(const SkinMesh& mesh) {
    if (!on_render_thread()) {
        InterlockedIncrement(&shadow_batch_forgets_elsewhere_);
        return;
    }
    for (std::size_t index = 0; index < shadow_batch_records_.count(); ++index) {
        if (shadow_batch_records_[index].skin_mesh == &mesh) {
            shadow_batch_records_[index].primitive_count = 0;
        }
    }
}
// A skinned silhouette draw recorded for the replay: its index buffer held, its constants prepared by the skinning,
// the client's state taken at the session's first draw. False (counted) when the draw cannot be prepared or no
// memory can be had: nothing is recorded.
bool shadow_batch_record(
    IDirect3DDevice8* device,
    SkinMesh& skin_mesh,
    int variant,
    D3DPRIMITIVETYPE primitive_type,
    UINT min_index,
    UINT vertex_count,
    UINT start_index,
    UINT primitive_count) {
    SkinMeshVariant& skin_variant = skin_mesh.variants[variant];
    if (!cache_.indices_known || !cache_.index_buffer || !skin_variant.built || !skin_variant.vertex_buffer) {
        ++lagb_shadow_batch_stats[kShadowStatRecordsRefused];
        return false;
    }
    shadow_batch_used_ = true;
    int shader_variant = 0;
    ShadowBatchRecord* record = nullptr;
    if (
        !shadow_batch_hold_index_buffer(cache_.index_buffer)
            || !skin_draw_prepare(device, skin_mesh, variant, shadow_batch_constants_, shader_variant)
            || !(record = shadow_batch_records_.push())) {
        ++lagb_shadow_batch_stats[kShadowStatRecordsRefused];
        return false;
    }
    // the mask state, as the client has it at its first silhouette draw of the session
    if (!shadow_batch_state_.taken) {
        std::memcpy(shadow_batch_state_.render_states, cache_.render_states, sizeof(shadow_batch_state_.render_states));
        std::memcpy(
            shadow_batch_state_.render_state_known,
            cache_.render_state_known,
            sizeof(shadow_batch_state_.render_state_known));
        for (int stage = 0; stage < kShadowStages; ++stage) {
            std::memcpy(
                shadow_batch_state_.stage_states[stage],
                cache_.stage_states[stage],
                sizeof(shadow_batch_state_.stage_states[stage]));
            std::memcpy(
                shadow_batch_state_.stage_state_known[stage],
                cache_.stage_state_known[stage],
                sizeof(shadow_batch_state_.stage_state_known[stage]));
        }
        for (int stage = 0; stage < kShadowTextureStages; ++stage) {
            shadow_batch_state_.textures[stage] = cache_.textures[stage];
            shadow_batch_state_.texture_known[stage] = cache_.texture_known[stage];
        }
        shadow_batch_state_.pixel_shader = zone_batch_pixel_shader_;
        shadow_batch_state_.taken = true;
    }
    record->skin_mesh = &skin_mesh;
    LAGB_DEBUG_ONLY(record->recorded_buffer = skin_variant.vertex_buffer);
    record->variant = variant;
    record->shader_variant = shader_variant;
    record->primitive_type = primitive_type;
    record->min_index = min_index;
    record->vertex_count = vertex_count;
    record->start_index = start_index;
    record->primitive_count = primitive_count;
    record->index_buffer = cache_.index_buffer;
    record->base_vertex_index = cache_.base_vertex_index;
    record->slot_count = static_cast<unsigned>(skin_variant.slot_count);
    record->texture0 = cache_.texture_known[0] ? cache_.textures[0] : nullptr;
    record->alpha_states[0] = cache_.render_state_known[D3DRS_ALPHATESTENABLE]
        ? cache_.render_states[D3DRS_ALPHATESTENABLE]
        : kShadowStateUnknown;
    record->alpha_states[1] = cache_.render_state_known[D3DRS_ALPHAREF]
        ? cache_.render_states[D3DRS_ALPHAREF]
        : kShadowStateUnknown;
    record->alpha_states[2] = cache_.render_state_known[D3DRS_ALPHAFUNC]
        ? cache_.render_states[D3DRS_ALPHAFUNC]
        : kShadowStateUnknown;
    std::memcpy(record->constants, shadow_batch_constants_, sizeof(shadow_batch_constants_));
    std::memcpy(
        record->palette,
        skin_variant.palette,
        kSkinRegistersPerBone * record->slot_count * kFloatsPerConstant * sizeof(float));
    ++lagb_shadow_batch_stats[kShadowStatDrawsRecorded];
    return true;
}
// The most bone slots a record uses: the constants the replay writes over reach that far.
unsigned shadow_batch_max_slots() {
    unsigned most_slots = 0;
    for (std::size_t index = 0; index < shadow_batch_records_.count(); ++index) {
        if (shadow_batch_records_[index].slot_count > most_slots) {
            most_slots = shadow_batch_records_[index].slot_count;
        }
    }
    return most_slots;
}
// The session's mask state (the client's render and stage states, textures and pixel shader at its first silhouette
// draw) set where the device holds other values, each one set marked to be put back (a render or stage state with
// the value it replaced).
void shadow_batch_apply_state(
    IDirect3DDevice8* device,
    DWORD* render_state_before,
    bool* render_state_changed,
    DWORD (*stage_state_before)[kShadowStageStates],
    bool (*stage_state_changed)[kShadowStageStates],
    bool* texture_changed,
    bool& pixel_shader_changed) {
    for (unsigned state = 1; state < kShadowRenderStates; ++state) {
        if (!shadow_batch_state_.render_state_known[state]) {
            continue;
        }
        DWORD current = 0;
        bool known = cache_.render_state_known[state];
        if (known) {
            current = cache_.render_states[state];
        } else if (
            FAILED(
                LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(
                    device, static_cast<D3DRENDERSTATETYPE>(state), &current))) {
            continue;
        }
        if (current != shadow_batch_state_.render_states[state]) {
            render_state_before[state] = current;
            render_state_changed[state] = true;
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
                device, static_cast<D3DRENDERSTATETYPE>(state), shadow_batch_state_.render_states[state]);
        }
    }
    for (unsigned stage = 0; stage < kShadowStages; ++stage) {
        for (unsigned state = 1; state < kShadowStageStates; ++state) {
            if (!shadow_batch_state_.stage_state_known[stage][state]) {
                continue;
            }
            DWORD current = 0;
            bool known = cache_.stage_state_known[stage][state];
            if (known) {
                current = cache_.stage_states[stage][state];
            } else if (
                FAILED(
                    LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(
                        device, stage, static_cast<D3DTEXTURESTAGESTATETYPE>(state), &current))) {
                continue;
            }
            if (current != shadow_batch_state_.stage_states[stage][state]) {
                stage_state_before[stage][state] = current;
                stage_state_changed[stage][state] = true;
                LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
                    device,
                    stage,
                    static_cast<D3DTEXTURESTAGESTATETYPE>(state),
                    shadow_batch_state_.stage_states[stage][state]);
            }
        }
    }
    for (unsigned stage = 0; stage < kShadowTextureStages; ++stage) {
        IDirect3DBaseTexture8* wanted = shadow_batch_state_.texture_known[stage]
            ? shadow_batch_state_.textures[stage]
            : nullptr;
        IDirect3DBaseTexture8* current = cache_.texture_known[stage] ? cache_.textures[stage] : nullptr;
        if (wanted != current) {
            texture_changed[stage] = true;
            LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, stage, wanted);
        }
    }
    if (shadow_batch_state_.pixel_shader != zone_batch_pixel_shader_) {
        pixel_shader_changed = true;
        LAGB_ORIGINAL(TokenFn, kDeviceSlotSetPixelShader)(device, shadow_batch_state_.pixel_shader);
    }
}
// The records drawn onto the mask (a record whose mesh is gone is skipped, counted; after a mesh drop on another
// thread, which records it made is not known: all are): each with its constants, and its stage-0 texture, alpha test,
// palette, shader, buffer and indices where they differ from the record before; what the records' textures and alpha
// tests touched is marked to be put back.
void shadow_batch_draw_records(IDirect3DDevice8* device, bool& texture0_touched, bool* alpha_test_touched) {
    const LONG forgets = shadow_batch_forgets_elsewhere_;
    const bool all_forgotten = forgets != shadow_batch_forgets_answered_;
    shadow_batch_forgets_answered_ = forgets;
    int bound_shader_variant = -1;
    IDirect3DVertexBuffer8* bound_buffer = nullptr;
    IDirect3DIndexBuffer8* bound_indices = nullptr;
    UINT bound_index_base = kShadowStateUnknown;
    const SkinMesh* palette_mesh = nullptr;
    int palette_variant = -1;
    IDirect3DBaseTexture8* texture0_now = shadow_batch_state_.taken
        && shadow_batch_state_.texture_known[0] ? shadow_batch_state_.textures[0] : nullptr;
    DWORD alpha_test_now[kShadowAlphaStates];
    for (int alpha_state = 0; alpha_state < kShadowAlphaStates; ++alpha_state) {
        unsigned render_state =
            alpha_state == 0 ? D3DRS_ALPHATESTENABLE : alpha_state == 1 ? D3DRS_ALPHAREF : D3DRS_ALPHAFUNC;
        alpha_test_now[alpha_state] = shadow_batch_state_.taken && shadow_batch_state_.render_state_known[render_state]
            ? shadow_batch_state_.render_states[render_state]
            : kShadowStateUnknown;
    }
    for (std::size_t index = 0; index < shadow_batch_records_.count(); ++index) {
        ShadowBatchRecord& record = shadow_batch_records_[index];
        // a forgotten record's mesh is not read: it may be gone
        const bool forgotten = all_forgotten || !record.primitive_count;
        LAGB_DEBUG_ONLY(
            debug_shadow_record_replayed(
                forgotten,
                !forgotten && record.skin_mesh->valid,
                forgotten ? nullptr : record.skin_mesh->variants[record.variant].vertex_buffer,
                record.recorded_buffer));
        if (
            forgotten
                || !record.skin_mesh->valid
                || !record.skin_mesh->variants[record.variant].built
                || !record.skin_mesh->variants[record.variant].vertex_buffer) {
            ++lagb_shadow_batch_stats[kShadowStatRecordsWithoutMesh];
            continue;
        }
        if (record.texture0 != texture0_now) {
            LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, 0, record.texture0);
            texture0_now = record.texture0;
            texture0_touched = true;
        }
        for (int alpha_state = 0; alpha_state < kShadowAlphaStates; ++alpha_state) {
            if (
                record.alpha_states[alpha_state] != kShadowStateUnknown
                    && record.alpha_states[alpha_state] != alpha_test_now[alpha_state]) {
                unsigned render_state =
                    alpha_state == 0 ? D3DRS_ALPHATESTENABLE : alpha_state == 1 ? D3DRS_ALPHAREF : D3DRS_ALPHAFUNC;
                LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
                    device, static_cast<D3DRENDERSTATETYPE>(render_state), record.alpha_states[alpha_state]);
                alpha_test_now[alpha_state] = record.alpha_states[alpha_state];
                alpha_test_touched[alpha_state] = true;
            }
        }
        SkinMeshVariant& skin_variant = record.skin_mesh->variants[record.variant];
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(device, 0, record.constants, kSkinBoneBase);
        if (palette_mesh != record.skin_mesh || palette_variant != record.variant) {
            LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(
                device, kSkinBoneBase, record.palette, kSkinRegistersPerBone * record.slot_count);
            palette_mesh = record.skin_mesh;
            palette_variant = record.variant;
        }
        if (bound_shader_variant != record.shader_variant) {
            LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(
                device, skin_shader_variant_handle(record.shader_variant));
            bound_shader_variant = record.shader_variant;
        }
        if (bound_buffer != skin_variant.vertex_buffer) {
            LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(
                device, 0, skin_variant.vertex_buffer, kSkinVertexStride);
            bound_buffer = skin_variant.vertex_buffer;
        }
        if (bound_indices != record.index_buffer || bound_index_base != record.base_vertex_index) {
            LAGB_ORIGINAL(SetIndicesFn, kDeviceSlotSetIndices)(device, record.index_buffer, record.base_vertex_index);
            bound_indices = record.index_buffer;
            bound_index_base = record.base_vertex_index;
        }
        LAGB_ORIGINAL(DrawIndexedPrimitiveFn, kDeviceSlotDrawIndexedPrimitive)(
            device,
            record.primitive_type,
            record.min_index,
            record.vertex_count,
            record.start_index,
            record.primitive_count);
        ++lagb_shadow_batch_stats[kShadowStatDrawsReplayed];
    }
}
// The render and stage states, textures and pixel shader the replay changed, put back as they were.
void shadow_batch_restore_states(
    IDirect3DDevice8* device,
    const DWORD* render_state_before,
    const bool* render_state_changed,
    const DWORD (*stage_state_before)[kShadowStageStates],
    const bool (*stage_state_changed)[kShadowStageStates],
    const bool* texture_changed,
    bool pixel_shader_changed) {
    for (unsigned state = 1; state < kShadowRenderStates; ++state) {
        if (render_state_changed[state]) {
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
                device, static_cast<D3DRENDERSTATETYPE>(state), render_state_before[state]);
        }
    }
    for (unsigned stage = 0; stage < kShadowStages; ++stage) {
        for (unsigned state = 1; state < kShadowStageStates; ++state) {
            if (stage_state_changed[stage][state]) {
                LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
                    device, stage, static_cast<D3DTEXTURESTAGESTATETYPE>(state), stage_state_before[stage][state]);
            }
        }
    }
    for (unsigned stage = 0; stage < kShadowTextureStages; ++stage) {
        if (texture_changed[stage]) {
            LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(
                device, stage, cache_.texture_known[stage] ? cache_.textures[stage] : nullptr);
        }
    }
    if (pixel_shader_changed) {
        LAGB_ORIGINAL(TokenFn, kDeviceSlotSetPixelShader)(device, zone_batch_pixel_shader_);
    }
}
// The client's indices, stream 0 and vertex shader bound again where the cache knows them.
void shadow_batch_restore_bindings(IDirect3DDevice8* device) {
    if (cache_.indices_known) {
        LAGB_ORIGINAL(SetIndicesFn, kDeviceSlotSetIndices)(device, cache_.index_buffer, cache_.base_vertex_index);
    }
    if (cache_.stream_known[0]) {
        LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(
            device, 0, cache_.stream_buffers[0], cache_.stream_strides[0]);
    }
    if (cache_.vertex_shader_known) {
        LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(device, cache_.vertex_shader);
    }
}
// The stage-0 texture the records set, put back, and the alpha test states they set, where the state restore has not
// put them back.
void shadow_batch_restore_cutout(
    IDirect3DDevice8* device, bool texture0_touched, const bool* alpha_test_touched, const bool* render_state_changed) {
    if (texture0_touched) {
        LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(
            device, 0, cache_.texture_known[0] ? cache_.textures[0] : nullptr);
    }
    for (int alpha_state = 0; alpha_state < kShadowAlphaStates; ++alpha_state) {
        if (alpha_test_touched[alpha_state]) {
            unsigned render_state =
                alpha_state == 0 ? D3DRS_ALPHATESTENABLE : alpha_state == 1 ? D3DRS_ALPHAREF : D3DRS_ALPHAFUNC;
            DWORD value = 0;
            if (cache_.render_state_known[render_state]) {
                value = cache_.render_states[render_state];
            } else if (
                FAILED(
                    LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(
                        device, static_cast<D3DRENDERSTATETYPE>(render_state), &value))) {
                continue;
            }
            if (!render_state_changed[render_state]) {
                LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
                    device, static_cast<D3DRENDERSTATETYPE>(render_state), value);
            }
        }
    }
}
// What is recorded drawn onto the mask now (the session's clear, then its records under the client's state at its
// first draw), and everything the replay changed on the device put back. `why`: the position of
// lagb_shadow_batch_stats that counts the cause.
void shadow_batch_replay(IDirect3DDevice8* device, int why) {
    // the compared session's end: the client's drawing of the mask and this replay of it, compared
    LAGB_DEBUG_ONLY(if (debug_shadow_compare_replay(device, why)) { return; });
    if (!shadow_batch_records_.count() && !shadow_batch_clear_pending_) {
        shadow_batch_state_.taken = false;
        return;
    }
    IDirect3DSurface8* target = nullptr;
    unsigned width = 0;
    unsigned height = 0;
    target = shadow_mask_client_surface_;
    width = shadow_mask_client_width_;
    height = shadow_mask_client_height_;
    if (!target || !width) {
        shadow_batch_reset();
        return;
    }
    ++lagb_shadow_batch_stats[kShadowStatReplays];
    if (why == kShadowStatReplaysAtSceneEnd) {
        ++lagb_shadow_batch_stats[kShadowStatReplaysAtSceneEnd];
    } else if (why == kShadowStatReplaysAtForeignSwitch) {
        ++lagb_shadow_batch_stats[kShadowStatReplaysAtForeignSwitch];
    } else if (why == kShadowStatReplaysBeforeCopy) {
        ++lagb_shadow_batch_stats[kShadowStatReplaysBeforeCopy];
    }
    unsigned most_slots = shadow_batch_max_slots();
    // the client's constants the replay overwrites
    unsigned registers = kSkinBoneBase + kSkinRegistersPerBone * most_slots;
    static float saved_constants[(kSkinBoneBase + kSkinRegistersPerBone * kSkinMaxBones) * kFloatsPerConstant];
    bool constants_saved = SUCCEEDED(
        LAGB_ORIGINAL(GetConstantsFn, kDeviceSlotGetVertexShaderConstant)(device, 0, saved_constants, registers));
    IDirect3DSurface8* client_target = client_target_;
    IDirect3DSurface8* client_depth_stencil = client_depth_stencil_;
    LAGB_ORIGINAL(SetRenderTargetFn, kDeviceSlotSetRenderTarget)(device, target, nullptr);
    D3DVIEWPORT8 viewport = { 0, 0, width, height, 0.0f, 1.0f };
    LAGB_ORIGINAL(PointerArgumentFn, kDeviceSlotSetViewport)(device, &viewport);
    if (shadow_batch_clear_pending_) {
        LAGB_ORIGINAL(ClearFn, kDeviceSlotClear)(
            device, 0, nullptr, shadow_batch_clear_flags_, shadow_batch_clear_color_, 1.0f, 0);
    }
    static DWORD render_state_before[kShadowRenderStates];
    static bool render_state_changed[kShadowRenderStates];
    static DWORD stage_state_before[kShadowStages][kShadowStageStates];
    static bool stage_state_changed[kShadowStages][kShadowStageStates];
    std::memset(render_state_changed, 0, sizeof(render_state_changed));
    std::memset(stage_state_changed, 0, sizeof(stage_state_changed));
    bool texture_changed[kShadowTextureStages] = {};
    bool pixel_shader_changed = false;
    if (shadow_batch_state_.taken) {
        shadow_batch_apply_state(
            device,
            render_state_before,
            render_state_changed,
            stage_state_before,
            stage_state_changed,
            texture_changed,
            pixel_shader_changed);
    }
    bool texture0_touched = false;
    bool alpha_test_touched[kShadowAlphaStates] = {};
    shadow_batch_draw_records(device, texture0_touched, alpha_test_touched);
    // the client's state back: target, viewport, the states touched, textures, shaders, streams, indices, constants
    LAGB_ORIGINAL(SetRenderTargetFn, kDeviceSlotSetRenderTarget)(device, client_target, client_depth_stencil);
    if (client_viewport_known_) {
        LAGB_ORIGINAL(PointerArgumentFn, kDeviceSlotSetViewport)(device, &client_viewport_);
    }
    shadow_batch_restore_states(
        device,
        render_state_before,
        render_state_changed,
        stage_state_before,
        stage_state_changed,
        texture_changed,
        pixel_shader_changed);
    shadow_batch_restore_bindings(device);
    shadow_batch_restore_cutout(device, texture0_touched, alpha_test_touched, render_state_changed);
    // the client's constants, as the skinned path would put back at the client's next shader bind
    if (!skin_constants_back(device) && constants_saved) {
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(device, 0, saved_constants, registers);
    }
    // the skinned path binds again after the replay
    skin_unbound_with_palette();
    shadow_batch_release_held();
    shadow_batch_records_.clear();
    shadow_batch_clear_pending_ = false;
    shadow_batch_state_.taken = false;
}
// a draw in the mask the recorder cannot take: what is recorded goes onto the mask now, then the switch the client
// asked for is made for real
void shadow_batch_fallback(IDirect3DDevice8* device) {
    ++lagb_shadow_batch_stats[kShadowStatFallbacks];
    shadow_batch_replay(device, kShadowStatFallbacks);
    shadow_batch_in_mask_ = false;
    shadow_batch_live_ = true;
    if (shadow_mask_client_surface_) {
        h_SetRenderTarget(device, shadow_mask_client_surface_, nullptr);
        D3DVIEWPORT8 viewport = { 0, 0, shadow_mask_client_width_, shadow_mask_client_height_, 0.0f, 1.0f };
        h_SetViewport(device, &viewport);
    }
}
// h_SetRenderTarget: the client's switch while the mask is batched; true: not made
bool shadow_batch_switch(IDirect3DDevice8* device, IDirect3DSurface8* target, IDirect3DSurface8* depth_stencil) {
    if (lagb_shadow_batch) {
        // a debug build's comparison (`shadowbatch compare`) makes the switches of the session it compares
        LAGB_DEBUG_ONLY(if (debug_shadow_compare_switch(device, target, depth_stencil)) { return false; });
        // the mask: not switched; what follows is recorded. The effects layer is closed first, as the real switch would
        if (target && !depth_stencil && !shadow_batch_live_ && !layer_internal_ && client_target_) {
            layer_close(device);
            if (!layer_is_bound() && shadow_mask_is(target)) {
                shadow_batch_in_mask_ = true;
                return true;
            }
        }
        // back to the target the device never left: nothing to do; anything else needs the mask complete first
        if (shadow_batch_in_mask_) {
            shadow_batch_in_mask_ = false;
            if (target == client_target_ && layer_depth_surface_map(depth_stencil) == client_depth_stencil_) {
                return true;
            }
            shadow_batch_replay(device, kShadowStatReplaysAtForeignSwitch);
        }
        // a real round trip ends at its switch out
        if (shadow_batch_live_ && !(target && !depth_stencil)) {
            shadow_batch_live_ = false;
        }
    }
    return false;
}
// h_Clear: the mask's clear in a session starts the recording; the replay makes it over the whole mask, with the flags
// and the colour taken. That is all of the game's clear: its one clear of the mask is Renderer::ClearBetweenScenes at
// an actor's first silhouette, in ModelShadow::BeginSilhouetteDraw right after Renderer::PushTargetOrigin set the
// viewport to the whole mask: Clear(0, NULL, D3DCLEAR_TARGET, 0, 0.0, 0), no rectangle, and no depth or stencil.
bool shadow_batch_clear(DWORD flags, D3DCOLOR color) {
    if (shadow_batch_in_mask_ && !shadow_batch_live_ && lagb_shadow_batch) {
        shadow_batch_clear_pending_ = true;
        shadow_batch_clear_flags_ = flags;
        shadow_batch_clear_color_ = color;
        shadow_batch_release_held();
        shadow_batch_records_.clear();
        shadow_batch_state_.taken = false;
        ++lagb_shadow_batch_stats[kShadowStatSessions];
        // the compared session's clear is recorded and made
        LAGB_DEBUG_ONLY(if (debug_shadow_compare_live()) { return false; });
        return true;
    }
    return false;
}
// h_SetViewport: the mask's viewport in a session
bool shadow_batch_viewport() {
    if (shadow_batch_in_mask_ && !shadow_batch_live_ && lagb_shadow_batch) {
        LAGB_DEBUG_ONLY(if (debug_shadow_compare_live()) { return false; });
        return true;
    }
    return false;
}
// h_DrawIndexedPrimitive: a skinned draw of a pool buffer the mesh still names
bool shadow_batch_take(
    IDirect3DDevice8* device,
    SkinMesh& skin_mesh,
    int variant,
    D3DPRIMITIVETYPE primitive_type,
    UINT min_index,
    UINT vertex_count,
    UINT start_index,
    UINT primitive_count) {
    if (shadow_batch_in_mask_ && !shadow_batch_live_ && lagb_shadow_batch) {
        if (
            shadow_batch_record(
                device, skin_mesh, variant, primitive_type, min_index, vertex_count, start_index, primitive_count)) {
            // the compared session's draws are recorded and made
            LAGB_DEBUG_ONLY(if (debug_shadow_compare_live()) { return false; });
            return true;
        }
        LAGB_DEBUG_ONLY(if (debug_shadow_compare_live()) { debug_shadow_compare_left_out(); return false; });
        shadow_batch_fallback(device);
    }
    return false;
}
// the draw hooks: a draw the recorder does not take
void shadow_batch_fallback_if_open(IDirect3DDevice8* device) {
    if (shadow_batch_in_mask_ && !shadow_batch_live_ && lagb_shadow_batch) {
        LAGB_DEBUG_ONLY(if (debug_shadow_compare_live()) { debug_shadow_compare_left_out(); return; });
        shadow_batch_fallback(device);
    }
}
// h_CopyRects
void shadow_batch_copy(IDirect3DDevice8* device, IDirect3DSurface8* source, IDirect3DSurface8* destination) {
    if (
        (shadow_batch_records_.count() || shadow_batch_clear_pending_)
            && (source == shadow_mask_client_surface_ || destination == shadow_mask_client_surface_)) {
        shadow_batch_replay(device, kShadowStatReplaysBeforeCopy);
    }
}
// h_SetTexture: the decal reads the mask: it is drawn now
void shadow_batch_texture(IDirect3DDevice8* device, IDirect3DBaseTexture8* texture) {
    if (
        texture
            && texture == shadow_mask_client_texture_
            && (shadow_batch_records_.count() || shadow_batch_clear_pending_)) {
        shadow_batch_replay(device, kShadowStatReplays);
    }
}
// h_EndScene
bool shadow_batch_scene_end(IDirect3DDevice8* device) {
    if (!shadow_batch_in_mask_ && (shadow_batch_records_.count() || shadow_batch_clear_pending_)) {
        shadow_batch_replay(device, kShadowStatReplaysAtSceneEnd);
    }
    return !shadow_batch_in_mask_;
}
}  // namespace
