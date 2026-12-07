// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the core (core.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "core.h"
#include "probe.h"
#include "skin.h"
#include "zone.h"
#include "layer.h"
#include "share.h"
#include "shadow.h"
#include "glow.h"
namespace {
// Reset: every device object the engine made is given back first, and the state cache and the followed state blocks
// start over.
HRESULT __stdcall h_Reset(IDirect3DDevice8* device, D3DPRESENT_PARAMETERS* presentation_parameters) {
    HookGuard guard;
    layer_target_release();
    glow_release();
    layer_back_buffer_forget();
    capture_release();
    layer_depth_texture_release();
    layer_shaders_release(device);
    shadow_mask_release();
    zone_batch_device_lost();
    LAGB_DEBUG_ONLY(trace(kDeviceSlotReset, 0, 0));
    skin_meshes_release();
    probe_device_reset();
    cache_reset();
    state_blocks_release();
    HRESULT result = LAGB_ORIGINAL(ResetFn, kDeviceSlotReset)(device, presentation_parameters);
    return result;
}
// State the filter does not track: a block recorded with one of these cannot be judged, so it is never skipped.
inline void untracked() {
    if (recording_) {
        recording_known_ = false;
    }
}
// MultiplyTransform: the cache no longer knows the transform it changes
HRESULT __stdcall h_MultiplyTransform(IDirect3DDevice8* device, D3DTRANSFORMSTATETYPE state, const D3DMATRIX* matrix) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotMultiplyTransform, static_cast<unsigned int>(state), 0));
    untracked();
    int index;
    if (transform_index(state, index)) {
        cache_.transform_known[index] = false;
    }
    return LAGB_ORIGINAL(MultiplyTransformFn, kDeviceSlotMultiplyTransform)(device, state, matrix);
}
typedef HRESULT (__stdcall* CreateVertexBufferFn)(
    IDirect3DDevice8*, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer8**);
typedef HRESULT (__stdcall* CreateIndexBufferFn)(
    IDirect3DDevice8*, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer8**);
// CreateVertexBuffer and CreateIndexBuffer: a new buffer may lie at a freed one's address, so what the mirrors (and,
// for a vertex buffer, the zone batcher, the layer and the skinning: mirror_buffer_gone) knew of that address goes
HRESULT __stdcall h_CreateVertexBuffer(
    IDirect3DDevice8* device, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer8** created) {
    // a buffer may be made on any thread (buffer_mirrors.cpp hands it over)
    EntryGuard guard;
    LAGB_DEBUG_ONLY(
        trace(kDeviceSlotCreateVertexBuffer, static_cast<unsigned int>(length), static_cast<unsigned int>(usage)));
    HRESULT result = LAGB_ORIGINAL(
        CreateVertexBufferFn, kDeviceSlotCreateVertexBuffer)(device, length, usage, fvf, pool, created);
    if (SUCCEEDED(result) && created && *created) {
        // a debug build's `debug releases` notes the thread of the buffer creations
        LAGB_DEBUG_ONLY(debug_thread_event(kDebugBufferCreation));
        mirror_buffer_gone(*created);
    }
    return result;
}
HRESULT __stdcall h_CreateIndexBuffer(
    IDirect3DDevice8* device, UINT length, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DIndexBuffer8** created
) {
    // as h_CreateVertexBuffer
    EntryGuard guard;
    LAGB_DEBUG_ONLY(
        trace(kDeviceSlotCreateIndexBuffer, static_cast<unsigned int>(length), static_cast<unsigned int>(usage)));
    HRESULT result = LAGB_ORIGINAL(
        CreateIndexBufferFn, kDeviceSlotCreateIndexBuffer)(device, length, usage, format, pool, created);
    if (SUCCEEDED(result) && created && *created) {
        // counted with the vertex buffers' creations: the thread of every creation that changes the mirrors' table
        LAGB_DEBUG_ONLY(debug_thread_event(kDebugBufferCreation));
        mirror_reset(*created);
    }
    return result;
}
// The client deletes a mesh's shader inside the mesh's release, which the worker thread of start-up state 5 can run
// (model_release.cpp, skin_shader_deleted): the guard is the interlocked one
HRESULT __stdcall h_DeleteVertexShader(IDirect3DDevice8* device, DWORD handle) {
    EntryGuard guard;
    zone_batch_handle_forget(handle);
    skin_shader_deleted(handle);
    return LAGB_ORIGINAL(TokenFn, kDeviceSlotDeleteVertexShader)(device, handle);
}
// A render state as the device holds it: the cache when it knows, the device when a state has not been set since the
// load.
inline DWORD render_state_now(IDirect3DDevice8* device, unsigned state) {
    if (cache_.render_state_known[state]) {
        return cache_.render_states[state];
    }
    DWORD value = 0;
    if (
        device
            && SUCCEEDED(
                LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(
                    device, static_cast<D3DRENDERSTATETYPE>(state), &value))) {
        cache_set_render_state(state, value);
    }
    return value;
}
// whether the client's viewport is known: as the hook kept it, or as the device holds it when no hook has seen one
inline bool viewport_now(IDirect3DDevice8* device) {
    if (client_viewport_known_) {
        return true;
    }
    if (device && SUCCEEDED(LAGB_ORIGINAL(GetViewportFn, kDeviceSlotGetViewport)(device, &client_viewport_))) {
        client_viewport_known_ = true;
    }
    return client_viewport_known_;
}
}  // namespace
