// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the core (core.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "core.h"
#include "zone.h"
namespace {
// ---- the state cache, the device's method table and the state blocks the cache follows --------------------------
extern "C" {
// The frames presented since the load (h_Present): the skinning stamps its meshes with it.
LagbDeviceCounters lagb_dev = {};
// the material in force (a D3DMATERIAL8, 17 floats): as the game last set it or as read back from the device
float lagb_material[sizeof(D3DMATERIAL8) / sizeof(float)] = {};
// the client's vertex-shader constants as last set
float lagb_vsc[kKeptVertexConstants * kFloatsPerConstant] = {};
}
typedef HRESULT (__stdcall* ResetFn)(IDirect3DDevice8*, D3DPRESENT_PARAMETERS*);
typedef HRESULT (__stdcall* PresentFn)(IDirect3DDevice8*, const RECT*, const RECT*, HWND, const RGNDATA*);
typedef HRESULT (__stdcall* SetLightFn)(IDirect3DDevice8*, DWORD, const D3DLIGHT8*);
typedef HRESULT (__stdcall* LightEnableFn)(IDirect3DDevice8*, DWORD, BOOL);
typedef HRESULT (__stdcall* NoArgumentsFn)(IDirect3DDevice8*);
typedef HRESULT (__stdcall* CreateStateBlockFn)(IDirect3DDevice8*, D3DSTATEBLOCKTYPE, DWORD*);
typedef HRESULT (__stdcall* DrawIndexedPrimitiveUPFn)(
    IDirect3DDevice8*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
typedef HRESULT (__stdcall* SetClipPlaneFn)(IDirect3DDevice8*, DWORD, const void*);
typedef HRESULT (__stdcall* MultiplyTransformFn)(IDirect3DDevice8*, D3DTRANSFORMSTATETYPE, const D3DMATRIX*);

Cache cache_;
// Zone batching's view of the device state: order-independent sums over the render states, stage states and
// textures, kept where the cache changes, so a draw's state identity costs nothing to form; and the entries that
// changed since the frame began, so a group's state is applied and put back by difference over those alone.
// A state's key and value mixed into one term of a sum: the key and the value each multiplied, then the bits stirred
// by shifts and multiplies (the factors and shifts are the function's own).
unsigned int zone_batch_mix(unsigned int key, unsigned int value) {
    constexpr unsigned int kKeyFactor = 0x9E3779B1u;
    constexpr unsigned int kValueFactor = 0x85EBCA77u;
    constexpr unsigned int kFirstStirFactor = 0x2C1B3C6Du;
    constexpr unsigned int kSecondStirFactor = 0x297A2D39u;
    constexpr int kFirstStirShift = 15;
    constexpr int kSecondStirShift = 12;
    constexpr int kLastStirShift = 15;
    unsigned int hash = key * kKeyFactor + value * kValueFactor;
    hash ^= hash >> kFirstStirShift;
    hash *= kFirstStirFactor;
    hash ^= hash >> kSecondStirShift;
    hash *= kSecondStirFactor;
    hash ^= hash >> kLastStirShift;
    return hash;
}
unsigned int zone_batch_render_state_sum_ = 0;
unsigned int zone_batch_stage_state_sum_ = 0;
unsigned int zone_batch_texture_sum_ = 0;
std::uint8_t zone_batch_render_state_touched_[kStateCacheRenderStates];
int zone_batch_render_state_touch_list_[kStateCacheRenderStates];
int zone_batch_render_state_touch_count_ = 0;
std::uint8_t zone_batch_stage_state_touched_[kStateCacheStages][kStateCacheStageStates];
int zone_batch_stage_state_touch_list_[kStateCacheStages * kStateCacheStageStates];
int zone_batch_stage_state_touch_count_ = 0;
std::uint8_t zone_batch_texture_touched_[kStateCacheStages];
// The sums' keys: a render state's is its number; a stage state's starts at kZoneBatchStageStateKeyBase and a texture's
// at kZoneBatchTextureKeyBase, apart from those.
constexpr unsigned int kZoneBatchStageStateKeyBase = 256;
constexpr unsigned int kZoneBatchTextureKeyBase = 1024;
// a state the cache does not know is mixed as its key with this bit set, and the value 0
constexpr unsigned int kZoneBatchUnknownStateBit = 0x80000000u;
// a state's term of its sum
unsigned int zone_batch_term(unsigned int key, bool known, unsigned int value) {
    return known ? zone_batch_mix(key, value) : zone_batch_mix(key ^ kZoneBatchUnknownStateBit, 0);
}
// whether the sums and the touched lists are kept: while the batcher is on, and in a debug build while its validation
// (`zonebatch validate on`) is
bool zone_batch_sums_kept() {
    bool kept = lagb_zonebatch != 0;
    LAGB_DEBUG_ONLY(if (lagb_zonebatch_validate) { kept = true; });
    return kept;
}
// A render state, a stage state and a texture set in the cache. While the zone batcher's sums are kept, the sum
// trades the state's old term for its new one and the state is marked as touched this frame.
void cache_set_render_state(unsigned int state, DWORD value) {
    if (cache_.render_state_known[state] && cache_.render_states[state] == value) {
        return;
    }
    if (!zone_batch_sums_kept()) {
        cache_.render_states[state] = value;
        cache_.render_state_known[state] = true;
        return;
    }
    zone_batch_render_state_sum_ += zone_batch_term(state, true, value) - zone_batch_term(
        state, cache_.render_state_known[state], cache_.render_states[state]);
    if (!zone_batch_render_state_touched_[state]) {
        zone_batch_render_state_touched_[state] = 1;
        zone_batch_render_state_touch_list_[zone_batch_render_state_touch_count_++] = static_cast<int>(state);
    }
    cache_.render_states[state] = value;
    cache_.render_state_known[state] = true;
}
void cache_set_stage_state(unsigned int stage, unsigned int state, DWORD value) {
    if (cache_.stage_state_known[stage][state] && cache_.stage_states[stage][state] == value) {
        return;
    }
    if (!zone_batch_sums_kept()) {
        cache_.stage_states[stage][state] = value;
        cache_.stage_state_known[stage][state] = true;
        return;
    }
    zone_batch_stage_state_sum_ += zone_batch_term(
        kZoneBatchStageStateKeyBase + stage * kStateCacheStageStates + state, true, value)
        - zone_batch_term(
            kZoneBatchStageStateKeyBase + stage * kStateCacheStageStates + state,
            cache_.stage_state_known[stage][state],
            cache_.stage_states[stage][state]);
    if (!zone_batch_stage_state_touched_[stage][state]) {
        zone_batch_stage_state_touched_[stage][state] = 1;
        zone_batch_stage_state_touch_list_[zone_batch_stage_state_touch_count_++] = static_cast<int>(
            stage * kStateCacheStageStates + state);
    }
    cache_.stage_states[stage][state] = value;
    cache_.stage_state_known[stage][state] = true;
}
void cache_set_texture(unsigned int stage, IDirect3DBaseTexture8* texture) {
    if (cache_.texture_known[stage] && cache_.textures[stage] == texture) {
        return;
    }
    if (!zone_batch_sums_kept()) {
        cache_.textures[stage] = texture;
        cache_.texture_known[stage] = true;
        return;
    }
    zone_batch_texture_sum_ += zone_batch_term(
        kZoneBatchTextureKeyBase + stage,
        true,
        static_cast<unsigned int>(reinterpret_cast<std::uintptr_t>(texture)))
        - zone_batch_term(
            kZoneBatchTextureKeyBase + stage,
            cache_.texture_known[stage],
            static_cast<unsigned int>(reinterpret_cast<std::uintptr_t>(cache_.textures[stage])));
    zone_batch_texture_touched_[stage] = 1;
    cache_.textures[stage] = texture;
    cache_.texture_known[stage] = true;
}
// the viewport the client has set
D3DVIEWPORT8 client_viewport_ = {};
bool client_viewport_known_ = false;
// the target and depth surface the client has set: identity only
IDirect3DSurface8* client_target_ = nullptr;
IDirect3DSurface8* client_depth_stencil_ = nullptr;
// viewport changes, the pixel shader and its constants, as the client last set them
unsigned int zone_batch_viewport_generation_ = 0;
DWORD zone_batch_pixel_shader_ = 0;
float zone_batch_pixel_constants_[kKeptPixelConstants * kFloatsPerConstant] = {};
// the touched lists emptied: at the zone batcher's frame end, before the sums are rebuilt and at the cache's reset
void zone_batch_touched_clear() {
    for (int touched = 0; touched < zone_batch_render_state_touch_count_; ++touched) {
        zone_batch_render_state_touched_[zone_batch_render_state_touch_list_[touched]] = 0;
    }
    zone_batch_render_state_touch_count_ = 0;
    for (int touched = 0; touched < zone_batch_stage_state_touch_count_; ++touched) {
        zone_batch_stage_state_touched_[
            zone_batch_stage_state_touch_list_[touched] / kStateCacheStageStates
        ][zone_batch_stage_state_touch_list_[touched] % kStateCacheStageStates] = 0;
    }
    zone_batch_stage_state_touch_count_ = 0;
    std::memset(zone_batch_texture_touched_, 0, sizeof(zone_batch_texture_touched_));
}
// The sums and the touched lists are kept only while the batcher can use
// them (every state call pays for them otherwise); switching it on rebuilds
// them from the cache, with every known state marked touched so the first
// flush applies everything.
void zone_batch_sums_rebuild() {
    zone_batch_touched_clear();
    zone_batch_render_state_sum_ = 0;
    zone_batch_stage_state_sum_ = 0;
    zone_batch_texture_sum_ = 0;
    for (unsigned int state = 0; state < kStateCacheRenderStates; ++state) {
        if (cache_.render_state_known[state]) {
            zone_batch_render_state_sum_ += zone_batch_term(state, true, cache_.render_states[state]);
            zone_batch_render_state_touched_[state] = 1;
            zone_batch_render_state_touch_list_[
                zone_batch_render_state_touch_count_++] = static_cast<unsigned short>(state);
        }
    }
    for (unsigned int stage = 0; stage < kStateCacheStages; ++stage) {
        for (unsigned int state = 0; state < kStateCacheStageStates; ++state) {
            if (cache_.stage_state_known[stage][state]) {
                zone_batch_stage_state_sum_ += zone_batch_term(
                    kZoneBatchStageStateKeyBase + stage * kStateCacheStageStates + state,
                    true,
                    cache_.stage_states[stage][state]);
                zone_batch_stage_state_touched_[stage][state] = 1;
                zone_batch_stage_state_touch_list_[
                    zone_batch_stage_state_touch_count_++
                ] = static_cast<unsigned short>(stage * kStateCacheStageStates + state);
            }
        }
    }
    for (unsigned int stage = 0; stage < kStateCacheStages; ++stage) {
        if (cache_.texture_known[stage]) {
            zone_batch_texture_sum_ += zone_batch_term(
                kZoneBatchTextureKeyBase + stage,
                true,
                static_cast<unsigned int>(reinterpret_cast<std::uintptr_t>(cache_.textures[stage])));
        }
    }
}
// the cache knows nothing again (the hooks' install, a device reset)
void cache_reset() {
    std::memset(&cache_, 0, sizeof(cache_));
    zone_batch_render_state_sum_ = zone_batch_stage_state_sum_ = zone_batch_texture_sum_ = 0;
    zone_batch_touched_clear();
}
// the vertex shader as the device holds it; not known when the device does not answer
void read_back_vertex_shader(IDirect3DDevice8* device) {
    DWORD handle = 0;
    if (SUCCEEDED(LAGB_ORIGINAL(TokenOutFn, kDeviceSlotGetVertexShader)(device, &handle))) {
        cache_.vertex_shader = handle;
        cache_.vertex_shader_known = true;
    } else {
        cache_.vertex_shader_known = false;
    }
}
// the streams as the device holds them
void read_back_streams(IDirect3DDevice8* device) {
    // the client binds streams 0-2; the rest are forgotten, not read back
    constexpr UINT kStreamsReadBack = 4;
    for (UINT stream = kStreamsReadBack; stream < kStateCacheStreams; ++stream) {
        cache_.stream_known[stream] = false;
    }
    for (UINT stream = 0; stream < kStreamsReadBack; ++stream) {
        IDirect3DVertexBuffer8* buffer = nullptr;
        UINT stride = 0;
        if (SUCCEEDED(LAGB_ORIGINAL(GetStreamSourceFn, kDeviceSlotGetStreamSource)(device, stream, &buffer, &stride))) {
            cache_.stream_buffers[stream] = buffer;
            cache_.stream_strides[stream] = stride;
            cache_.stream_known[stream] = true;
            if (buffer) {
                buffer->Release();
            }
        } else {
            cache_.stream_known[stream] = false;
        }
    }
}
// the index buffer and its base as the device holds them
void read_back_indices(IDirect3DDevice8* device) {
    IDirect3DIndexBuffer8* index_buffer = nullptr;
    UINT base_vertex_index = 0;
    if (SUCCEEDED(LAGB_ORIGINAL(GetIndicesFn, kDeviceSlotGetIndices)(device, &index_buffer, &base_vertex_index))) {
        cache_.index_buffer = index_buffer;
        cache_.base_vertex_index = base_vertex_index;
        cache_.indices_known = true;
        if (index_buffer) {
            index_buffer->Release();
        }
    } else {
        cache_.indices_known = false;
    }
}
// the five transforms a skinned draw reads, as the device holds them
void read_back_transforms(IDirect3DDevice8* device) {
    static const D3DTRANSFORMSTATETYPE kReadBackTransforms[] = {
        D3DTS_WORLD, D3DTS_VIEW, D3DTS_PROJECTION, D3DTS_TEXTURE0, D3DTS_TEXTURE1
    };
    constexpr int kTransformsReadBack = sizeof(kReadBackTransforms) / sizeof(kReadBackTransforms[0]);
    for (int listed = 0; listed < kTransformsReadBack; ++listed) {
        int index;
        D3DMATRIX matrix;
        if (
            transform_index(kReadBackTransforms[listed], index)
                && SUCCEEDED(
                    LAGB_ORIGINAL(GetTransformFn, kDeviceSlotGetTransform)(
                        device, kReadBackTransforms[listed], &matrix))) {
            std::memcpy(cache_.transforms[index], &matrix._11, sizeof(D3DMATRIX));
            cache_.transform_known[index] = true;
        }
    }
}
// a light never set is off
void read_back_lights(IDirect3DDevice8* device) {
    for (DWORD light_index = 0; light_index < kStateCacheLights; ++light_index) {
        BOOL enabled = 0;
        if (SUCCEEDED(LAGB_ORIGINAL(GetLightEnableFn, kDeviceSlotGetLightEnable)(device, light_index, &enabled))) {
            cache_.light_enabled[light_index] = enabled;
            cache_.light_enabled_known[light_index] = true;
        } else {
            cache_.light_enabled[light_index] = 0;
            cache_.light_enabled_known[light_index] = true;
        }
        if (cache_.light_enabled[light_index]) {
            D3DLIGHT8 light;
            if (SUCCEEDED(LAGB_ORIGINAL(GetLightFn, kDeviceSlotGetLight)(device, light_index, &light))) {
                cache_.light[light_index] = light;
                cache_.light_known[light_index] = true;
            }
        }
    }
}
// the material as the device holds it
void read_back_material(IDirect3DDevice8* device) {
    D3DMATERIAL8 material;
    if (SUCCEEDED(LAGB_ORIGINAL(GetMaterialFn, kDeviceSlotGetMaterial)(device, &material))) {
        std::memcpy(lagb_material, &material, sizeof(lagb_material));
    }
}
// the skinned draw's inputs and the safe-opaque rule's states (z enable, z write, alpha test, cull, z func, alpha
// blend)
void read_back_render_states(IDirect3DDevice8* device) {
    static const unsigned int kReadBackRenderStates[] = {
        D3DRS_LIGHTING, D3DRS_AMBIENT, D3DRS_COLORVERTEX, D3DRS_NORMALIZENORMALS, D3DRS_DIFFUSEMATERIALSOURCE,
        D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ALPHATESTENABLE, D3DRS_CULLMODE, D3DRS_ZFUNC, D3DRS_ALPHABLENDENABLE,
        D3DRS_FOGENABLE, D3DRS_FOGTABLEMODE, D3DRS_FOGVERTEXMODE, D3DRS_FOGSTART, D3DRS_FOGEND, D3DRS_RANGEFOGENABLE
    };
    constexpr int kRenderStatesReadBack = sizeof(kReadBackRenderStates) / sizeof(kReadBackRenderStates[0]);
    for (int listed = 0; listed < kRenderStatesReadBack; ++listed) {
        DWORD value = 0;
        if (
            SUCCEEDED(
                LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(
                    device, static_cast<D3DRENDERSTATETYPE>(kReadBackRenderStates[listed]), &value))) {
            cache_set_render_state(kReadBackRenderStates[listed], value);
        }
    }
}
// the texture-coordinate index and transform flags of the skinned draw's two stages
void read_back_texture_coordinate_states(IDirect3DDevice8* device) {
    constexpr DWORD kSkinnedDrawStages = 2;
    for (DWORD stage = 0; stage < kSkinnedDrawStages; ++stage) {
        DWORD value = 0;
        if (
            SUCCEEDED(
                LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(
                    device, stage, D3DTSS_TEXCOORDINDEX, &value))) {
            cache_set_stage_state(stage, D3DTSS_TEXCOORDINDEX, value);
        }
        value = 0;
        if (
            SUCCEEDED(
                LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(
                    device, stage, D3DTSS_TEXTURETRANSFORMFLAGS, &value))) {
            cache_set_stage_state(stage, D3DTSS_TEXTURETRANSFORMFLAGS, value);
        }
    }
}
// the pixel shader and its constants, which the zone batcher's groups compare; a new viewport generation
void read_back_pixel_shader(IDirect3DDevice8* device) {
    DWORD handle = 0;
    if (SUCCEEDED(LAGB_ORIGINAL(TokenOutFn, kDeviceSlotGetPixelShader)(device, &handle))) {
        zone_batch_pixel_shader_ = handle;
    }
    float constants[kKeptPixelConstants * kFloatsPerConstant];
    if (
        SUCCEEDED(
            LAGB_ORIGINAL(GetConstantsFn, kDeviceSlotGetPixelShaderConstant)(device, 0, constants, kKeptPixelConstants))
    ) {
        std::memcpy(zone_batch_pixel_constants_, constants, sizeof(zone_batch_pixel_constants_));
    }
    ++zone_batch_viewport_generation_;
}
// The states an apply must leave exact for the skinned draw and the batchers, read back after the apply of a block the
// cache did not see recorded (h_ApplyStateBlock): the shader, streams, indices, the transforms, lights, material, the
// inputs read_back_render_states and read_back_texture_coordinate_states list and the pixel shader (about 35 reads).
void cache_refresh_small(IDirect3DDevice8* device) {
    read_back_vertex_shader(device);
    read_back_streams(device);
    read_back_indices(device);
    std::memset(cache_.transform_known, 0, sizeof(cache_.transform_known));
    std::memset(cache_.light_known, 0, sizeof(cache_.light_known));
    std::memset(cache_.light_enabled_known, 0, sizeof(cache_.light_enabled_known));
    // what the skinned draw needs, read back here at the apply so that every skinned draw after it trusts the cache
    // instead of asking the device
    read_back_transforms(device);
    read_back_lights(device);
    read_back_material(device);
    read_back_render_states(device);
    read_back_texture_coordinate_states(device);
    read_back_pixel_shader(device);
}
// The cache read back from the device where state may have changed past the hooks: after the apply of a block the
// cache does not follow (h_ApplyStateBlock), and at Present when table slots the runtime had written over were hooked
// again (device_hooks_rehook). Every render and stage state the cache knew, the first stages' textures, and what
// cache_refresh_small reads.
void cache_refresh(IDirect3DDevice8* device) {
    for (unsigned int state = 1; state < kStateCacheRenderStates; ++state) {
        if (!cache_.render_state_known[state]) {
            continue;
        }
        DWORD value = 0;
        if (
            SUCCEEDED(
                LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(
                    device, static_cast<D3DRENDERSTATETYPE>(state), &value))) {
            cache_set_render_state(state, value);
        }
    }
    for (unsigned int stage = 0; stage < kStateCacheStages; ++stage) {
        for (unsigned int state = 1; state < kStateCacheStageStates; ++state) {
            if (!cache_.stage_state_known[stage][state]) {
                continue;
            }
            DWORD value = 0;
            if (
                SUCCEEDED(
                    LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(
                        device, stage, static_cast<D3DTEXTURESTAGESTATETYPE>(state), &value))) {
                cache_set_stage_state(stage, state, value);
            }
        }
    }
    // the client binds stages 0-1; the upper stages are not read back, only forgotten
    constexpr unsigned int kStagesReadBack = 4;
    for (unsigned int stage = kStagesReadBack; stage < kStateCacheStages; ++stage) {
        cache_.texture_known[stage] = false;
    }
    for (unsigned int stage = 0; stage < kStagesReadBack; ++stage) {
        IDirect3DBaseTexture8* texture = nullptr;
        if (SUCCEEDED(LAGB_ORIGINAL(GetTextureFn, kDeviceSlotGetTexture)(device, stage, &texture))) {
            cache_set_texture(stage, texture);
            if (texture) {
                texture->Release();
            }
        }
    }
    cache_refresh_small(device);
}
// The state blocks the cache follows: a block the hooks saw recorded, every call of which an Entry carries, by its
// token. The table keeps no key 0, so a block whose token is 0 would be followed by reading the device back, as any
// block the cache does not follow; neither supported layer hands one out (D3D8Device's BeginStateBlock and
// CreateStateBlock: DXVK 2.5.1 counts the tokens from 1, d8vk 1.0 hands out the block's address). A block's entries
// are a block of memory of their own, given back when the cache stops following it: the block deleted, captured, or
// made or recorded anew under its token, a device reset, the unload. A block the cache did not see recorded is not
// followed, and every apply of one is followed by a read-back of about 150 device states: what one read-back learned
// cannot serve later applies, because it need not hold every state the block sets. The blocks the client recorded
// before the add-on was loaded are therefore recorded again (state_tables_record_again).
struct StateBlockEntries {
    Entry* entries;
    std::uint32_t count;
};
GrowingTable<StateBlockEntries> state_blocks_;
// True between BeginStateBlock and EndStateBlock. The client draws nothing inside a recording, so the draw hooks, whose
// layer bind, paint and unbind would put their own state calls into the client's block, never run in one. The
// client's recordings on the device (the renderer's state reset, the effects' state-block holders, the zone draw, the
// character-creation viewer's set-up and the statically linked D3DX code's) set render and stage states, a texture,
// streams, indices and a viewport.
bool recording_ = false;
GrowingArray<Entry> state_block_recording_;  // the recording's calls so far; given back at its end
// false once the recording holds a call no Entry carries (untracked) or one there was no memory to note: the block it
// makes is not followed
bool recording_known_ = true;
// the block's entries when the cache follows it, else null
inline const StateBlockEntries* state_block_find(DWORD token) {
    return state_blocks_.find(token);
}
// the cache follows the block no longer
void state_block_forget(DWORD token) {
    if (const StateBlockEntries* block = state_blocks_.find(token)) {
        std::free(block->entries);
        state_blocks_.erase(token);
    }
}
// every block forgotten (a device reset, the unload)
void state_blocks_release() {
    state_blocks_.walk([](std::uintptr_t, StateBlockEntries& block) { std::free(block.entries); });
    state_blocks_.release();
}
// The recording's calls kept as the block's entries. Without memory for them the block is not followed.
void state_block_keep(DWORD token) {
    const std::size_t count = state_block_recording_.count();
    Entry* entries = count ? static_cast<Entry*>(std::malloc(count * sizeof(Entry))) : nullptr;
    if (count && !entries) {
        return;
    }
    StateBlockEntries* block = state_blocks_.insert(token);
    if (!block) {
        std::free(entries);
        return;
    }
    if (count) {
        std::memcpy(static_cast<void*>(entries), &state_block_recording_[0], count * sizeof(Entry));
    }
    block->entries = entries;
    block->count = static_cast<std::uint32_t>(count);
}
// h_BeginStateBlock: a recording begins
void state_block_recording_begin() {
    state_block_recording_.clear();
    recording_ = true;
    recording_known_ = true;
}
// h_EndStateBlock: the recording ends. token: the block it made, null when the device made none. What the cache had
// under that token goes, and the recording's calls are kept under it when every one of them was noted.
void state_block_recording_end(const DWORD* token) {
    if (!recording_) {
        return;
    }
    recording_ = false;
    if (token) {
        state_block_forget(*token);
        if (recording_known_) {
            state_block_keep(*token);
        }
    }
    state_block_recording_.release();
}
// ---- the client's saved state tables, recorded again for an engine loaded into a running game ---------------------
// The client records each of its tables once, at its first use, keeps it in a list and applies it by token from then
// on. An engine loaded after that never saw the recordings, and could only read the device's state back after every
// apply (cache_refresh). So each table of the list is released the way the client's own release does it (its block
// deleted, the table marked not recorded and taken off the list): the client records it again at its next use, and
// the BeginStateBlock and EndStateBlock hooks learn it.
// A table of the client's list, as its link and unlink functions keep it.
struct ClientStateTable {
    int token;  // the table's block; kClientTableNotRecorded until the client records it
    ClientStateTable* previous;
    ClientStateTable* next;
};
constexpr int kClientTableNotRecorded = -1;
constexpr int kClientTablesMost = 4096;  // a list longer than this is not the client's
// The client's link function, the two bytes between, and its unlink function:
//   mov eax,[owner]; mov edx,[eax+0xc]; mov [ecx+8],edx; mov eax,[owner]; mov [eax+0xc],ecx; mov eax,[ecx+8];
//   test eax,eax; je; mov [eax+4],ecx; ret
//   mov eax,[ecx+4]; test eax,eax; je; mov edx,[ecx+8]; mov [eax+8],edx; mov eax,[ecx+8]; test eax,eax; je;
//   mov ecx,[ecx+4]; mov [eax+4],ecx; ret
const std::uint8_t kClientTableListSignature[] = {
    0xa1, 0xcc, 0xcc, 0xcc, 0xcc, 0x8b, 0x50, 0x0c, 0x89, 0x51, 0x08, 0xa1, 0xcc, 0xcc, 0xcc, 0xcc, 0x89, 0x48, 0x0c,
    0x8b, 0x41, 0x08, 0x85, 0xc0, 0x74, 0x03, 0x89, 0x48, 0x04, 0xc3, 0xcc, 0xcc, 0x8b, 0x41, 0x04, 0x85, 0xc0, 0x74,
    0x06, 0x8b, 0x51, 0x08, 0x89, 0x50, 0x08, 0x8b, 0x41, 0x08, 0x85, 0xc0, 0x74, 0x06, 0x8b, 0x49, 0x04, 0x89, 0x48,
    0x04, 0xc3
};
// Where the list's owner keeps its first table; null when that cannot be had. *matched: the client's code is the
// signature's and names an owner that can be read, so a null with it means the client has made no owner yet and has
// recorded nothing.
ClientStateTable** client_state_table_list(bool* matched) {
    constexpr int kMatchesKept = 4;  // the signature must match once; more are only counted
    constexpr int kOwnerOperandOffset = 1;  // the address in the link function's `mov eax, [owner]`
    constexpr int kOwnerFirstTableOffset = 0xc;
    *matched = false;
    std::uint8_t* matches[kMatchesKept];
    if (
        find_wildcard_pattern(kClientTableListSignature, sizeof(kClientTableListSignature), matches, kMatchesKept)
            != 1) {
        return nullptr;
    }
    std::uint8_t** owner_at;
    std::memcpy(&owner_at, matches[0] + kOwnerOperandOffset, sizeof(owner_at));
    if (IsBadReadPtr(owner_at, sizeof(*owner_at))) {
        return nullptr;
    }
    std::uint8_t* owner = *owner_at;
    if (owner && IsBadWritePtr(owner + kOwnerFirstTableOffset, sizeof(ClientStateTable*))) {
        return nullptr;
    }
    *matched = true;
    return owner ? reinterpret_cast<ClientStateTable**>(owner + kOwnerFirstTableOffset) : nullptr;
}
// The tables of a list the release can walk: every table recorded, writable and linked both ways, and no more of them
// than a client has. -1 for a list that is not that.
int client_state_tables_count(ClientStateTable* first) {
    int count = 0;
    for (ClientStateTable* table = first; table; table = table->next) {
        if (
            ++count > kClientTablesMost
                || IsBadWritePtr(table, sizeof(ClientStateTable))
                || table->token == kClientTableNotRecorded
                || (
                    table->next
                        && (
                            IsBadReadPtr(table->next, sizeof(ClientStateTable))
                                || table->next->previous != table))) {
            return -1;
        }
    }
    return count;
}
// The client's tables released, so that it records each again at its next use: how many, or -1 when the client's list
// was not found or is not one the release can walk. Nothing is changed then: it is reported, and the read-back after
// every apply stays.
int state_tables_record_again(IDirect3DDevice8* device) {
    bool matched = false;
    ClientStateTable** first = client_state_table_list(&matched);
    const int count = first ? client_state_tables_count(*first) : 0;
    if (!matched || count < 0) {
        engine_failure(kFailureMatch, "state table list");
        return -1;
    }
    if (!first) {
        return 0;
    }
    for (ClientStateTable* table = *first; table;) {
        ClientStateTable* next = table->next;
        const DWORD token = static_cast<DWORD>(table->token);
        state_block_forget(token);
        LAGB_ORIGINAL(TokenFn, kDeviceSlotDeleteStateBlock)(device, token);
        table->token = kClientTableNotRecorded;
        table->previous = nullptr;
        table->next = nullptr;
        table = next;
    }
    *first = nullptr;
    return count;
}
// Once a load, at the first frame after the start (h_Present): the tables the client recorded before the engine was
// loaded are recorded again. The ones it records afterwards the hooks see.
bool state_tables_recorded_again_ = false;
void state_tables_first_frame(IDirect3DDevice8* device) {
    if (state_tables_recorded_again_ || !engine_started_) {
        return;
    }
    state_tables_recorded_again_ = true;
    state_tables_record_again(device);
}
// the unload, after the hooks are out: the blocks, and a recording begun and not ended, whose EndStateBlock no longer
// reaches h_EndStateBlock
void blocks_free() {
    state_blocks_release();
    state_block_recording_.release();
    recording_ = false;
}

// A stage state's key in an Entry: its stage above the low kStageKeyShift bits, its state's number in them.
constexpr int kStageKeyShift = 8;
constexpr std::uint32_t kStateKeyMask = (1u << kStageKeyShift) - 1;
// the cache's table is indexed by the transform's own number: D3DTS_VIEW 2 to D3DTS_WORLDMATRIX(255) 511
inline bool transform_index(D3DTRANSFORMSTATETYPE state, int& index) {
    index = static_cast<int>(state);
    return index >= 0 && index < kStateCacheTransforms;
}
// A call inside a recording, kept for the block the recording makes (not inlined: it stays out of the state hooks,
// which reach it only between BeginStateBlock and EndStateBlock). Without memory for it the block is not followed.
__attribute__((noinline)) void state_block_note(
    EntryKind kind, std::uint32_t key, DWORD value, DWORD stride, const float* matrix, const D3DLIGHT8* light) {
    Entry* entry = state_block_recording_.push();
    if (!entry) {
        recording_known_ = false;
        return;
    }
    entry->kind = kind;
    entry->key = key;
    entry->value = value;
    entry->stride = stride;
    if (matrix) {
        std::memcpy(entry->matrix, matrix, sizeof(entry->matrix));
    }
    if (light) {
        entry->light = *light;
    }
}
// a state call of the client's, noted when it comes inside a recording
inline void note(
    EntryKind kind,
    std::uint32_t key,
    DWORD value,
    DWORD stride = 0,
    const float* matrix = nullptr,
    const D3DLIGHT8* light = nullptr) {
    if (recording_) {
        state_block_note(kind, key, value, stride, matrix, light);
    }
}
// a call recorded into a known state block, applied to the cache once the block is applied on the device
// (h_ApplyStateBlock)
void entry_apply(const Entry& entry) {
    switch (entry.kind) {
        case kEntryRenderState:
            if (entry.key < kStateCacheRenderStates) {
                cache_set_render_state(entry.key, entry.value);
            }
            break;
        case kEntryStageState: {
            std::uint32_t stage = entry.key >> kStageKeyShift;
            std::uint32_t state = entry.key & kStateKeyMask;
            if (stage < kStateCacheStages && state < kStateCacheStageStates) {
                cache_set_stage_state(stage, state, entry.value);
            }
            break;
        }
        case kEntryTexture:
            if (entry.key < kStateCacheStages) {
                cache_set_texture(entry.key, reinterpret_cast<IDirect3DBaseTexture8*>(entry.value));
            }
            break;
        case kEntryTransform:
            if (entry.key < kStateCacheTransforms) {
                std::memcpy(cache_.transforms[entry.key], entry.matrix, sizeof(entry.matrix));
                cache_.transform_known[entry.key] = true;
            }
            break;
        case kEntryLight:
            if (entry.key < kStateCacheLights) {
                cache_.light[entry.key] = entry.light;
                cache_.light_known[entry.key] = true;
            }
            break;
        case kEntryLightEnable:
            if (entry.key < kStateCacheLights) {
                cache_.light_enabled[entry.key] = static_cast<BOOL>(entry.value);
                cache_.light_enabled_known[entry.key] = true;
            }
            break;
        case kEntryVertexShader:
            cache_.vertex_shader = entry.value;
            cache_.vertex_shader_known = true;
            break;
        case kEntryStream:
            if (entry.key < kStateCacheStreams) {
                cache_.stream_buffers[entry.key] = reinterpret_cast<IDirect3DVertexBuffer8*>(entry.value);
                cache_.stream_strides[entry.key] = entry.stride;
                cache_.stream_known[entry.key] = true;
            }
            break;
    }
}
// IDirect3DVertexBuffer8 / IDirect3DIndexBuffer8: slot 13 GetDesc (Lock and Unlock are core.h's BufferLockFn,
// BufferUnlockFn)
typedef HRESULT (__stdcall* BufferGetDescFn)(void*, void*);
void** vertex_buffer_table_ = nullptr;
void* vertex_buffer_lock_original_ = nullptr;
void* vertex_buffer_unlock_original_ = nullptr;
void* vertex_buffer_release_original_ = nullptr;
void* index_buffer_release_original_ = nullptr;
void** index_buffer_table_ = nullptr;
void* index_buffer_lock_original_ = nullptr;
void* index_buffer_unlock_original_ = nullptr;
}  // namespace
