// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the core (core.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "core.h"
#include "probe.h"
#include "skin.h"
#include "zone.h"
#include "layer.h"
#include "shadow.h"
namespace {
// ---- the device's hooks of the state the cache does not follow value by value: each marks a state block being
// recorded as one the cache cannot judge (untracked), keeps what the engine needs of the call, and passes it on ----
// SetViewport: the shadow session swallows the mask's viewport; otherwise the layer closes its run, and the client's
// viewport is kept with a count of its changes (a zone run holds one viewport).
HRESULT __stdcall h_SetViewport(IDirect3DDevice8* device, const void* viewport) {
    HookGuard guard;
    if (shadow_batch_viewport()) {
        return D3D_OK;
    }
    layer_close(device);
    LAGB_DEBUG_ONLY(trace(kDeviceSlotSetViewport, 0, 0));
    untracked();
    if (!recording_) {
        ++zone_batch_viewport_generation_;
        if (viewport) {
            std::memcpy(&client_viewport_, viewport, sizeof(D3DVIEWPORT8));
            client_viewport_known_ = true;
        }
    }
    return LAGB_ORIGINAL(PointerArgumentFn, kDeviceSlotSetViewport)(device, viewport);
}
// SetMaterial: the material is kept (lagb_material) for the lighting the layer and the skinning reproduce
HRESULT __stdcall h_SetMaterial(IDirect3DDevice8* device, const void* material) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotSetMaterial, 0, 0));
    untracked();
    LAGB_DEBUG_ONLY(
        debug_repeat(
            kDeviceSlotSetMaterial, 0, material && std::memcmp(lagb_material, material, sizeof(lagb_material)) == 0));
    if (material) {
        std::memcpy(lagb_material, material, sizeof(lagb_material));
    }
    return LAGB_ORIGINAL(PointerArgumentFn, kDeviceSlotSetMaterial)(device, material);
}
// SetClipPlane, SetClipStatus and SetCurrentTexturePalette: nothing kept
HRESULT __stdcall h_SetClipPlane(IDirect3DDevice8* device, DWORD index, const void* plane) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotSetClipPlane, static_cast<unsigned int>(index), 0));
    untracked();
    return LAGB_ORIGINAL(SetClipPlaneFn, kDeviceSlotSetClipPlane)(device, index, plane);
}
HRESULT __stdcall h_SetClipStatus(IDirect3DDevice8* device, const void* clip_status) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotSetClipStatus, 0, 0));
    untracked();
    return LAGB_ORIGINAL(PointerArgumentFn, kDeviceSlotSetClipStatus)(device, clip_status);
}
HRESULT __stdcall h_SetCurrentTexturePalette(IDirect3DDevice8* device, DWORD palette) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotSetCurrentTexturePalette, static_cast<unsigned int>(palette), 0));
    untracked();
    return LAGB_ORIGINAL(TokenFn, kDeviceSlotSetCurrentTexturePalette)(device, palette);
}
// the client's SetVertexShaderConstant passed on to the driver; a debug build times it
HRESULT set_vertex_constants_original(IDirect3DDevice8* device, DWORD first, const void* values, DWORD count) {
    LAGB_DEBUG_ONLY(const unsigned long long original_start = time_stamp_counter());
    HRESULT result = LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(device, first, values, count);
    LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuConstantSetOriginals] += time_stamp_counter() - original_start);
    LAGB_DEBUG_ONLY(++lagb_cpu[kDebugCpuConstantSetCalls]);
    return result;
}
// SetVertexShaderConstant: the layer's saved copy and the engine's copy of the client's first registers (lagb_vsc)
// take the values, and the skinning is told what was written
HRESULT __stdcall h_SetVertexShaderConstant(IDirect3DDevice8* device, DWORD first, const void* values, DWORD count) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotSetVertexShaderConstant, static_cast<unsigned int>(first), 0));
    untracked();
    layer_vertex_constants_set(first, values, count);
    if (values && first < kKeptVertexConstants) {
        DWORD kept = count;
        if (first + kept > kKeptVertexConstants) {
            kept = kKeptVertexConstants - first;
        }
        std::memcpy(lagb_vsc + first * kFloatsPerConstant, values, kept * kBytesPerConstant);
        skin_constants_written(first, values, count, kept);
    }
    return set_vertex_constants_original(device, first, values, count);
}
// SetIndices: the buffer goes to hook_buffer_vtable (the index buffers' Lock, Unlock and Release are hooked through
// it), and the indices are kept in the cache once the device took them outside a recording
HRESULT __stdcall h_SetIndices(IDirect3DDevice8* device, IDirect3DIndexBuffer8* index_buffer, UINT base_vertex_index) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(
        trace(
            kDeviceSlotSetIndices,
            reinterpret_cast<unsigned int>(index_buffer),
            static_cast<unsigned int>(base_vertex_index)));
    untracked();
    hook_buffer_vtable(
        index_buffer,
        &index_buffer_table_,
        &index_buffer_lock_original_,
        &index_buffer_unlock_original_,
        reinterpret_cast<void*>(&h_IndexBufferLock),
        reinterpret_cast<void*>(&h_IndexBufferUnlock),
        &index_buffer_release_original_,
        reinterpret_cast<void*>(&h_IndexBufferRelease));
    HRESULT result = LAGB_ORIGINAL(SetIndicesFn, kDeviceSlotSetIndices)(device, index_buffer, base_vertex_index);
    if (SUCCEEDED(result) && !recording_) {
        cache_.index_buffer = index_buffer;
        cache_.base_vertex_index = base_vertex_index;
        cache_.indices_known = true;
    }
    return result;
}
// SetPixelShader and SetPixelShaderConstant: the shader and the first kKeptPixelConstants registers are kept as the
// client last set them (the zone batcher and the shadow batcher put them back)
HRESULT __stdcall h_SetPixelShader(IDirect3DDevice8* device, DWORD handle) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotSetPixelShader, static_cast<unsigned int>(handle), 0));
    untracked();
    HRESULT result = LAGB_ORIGINAL(TokenFn, kDeviceSlotSetPixelShader)(device, handle);
    if (SUCCEEDED(result) && !recording_) {
        zone_batch_pixel_shader_ = handle;
    }
    return result;
}
HRESULT __stdcall h_SetPixelShaderConstant(IDirect3DDevice8* device, DWORD first, const void* values, DWORD count) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotSetPixelShaderConstant, static_cast<unsigned int>(first), 0));
    untracked();
    layer_pixel_constants_set(first, values, count);
    HRESULT result = LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetPixelShaderConstant)(device, first, values, count);
    if (SUCCEEDED(result) && !recording_ && values) {
        for (DWORD written = 0; written < count; ++written) {
            if (first + written < kKeptPixelConstants) {
                std::memcpy(
                    zone_batch_pixel_constants_ + (first + written) * kFloatsPerConstant,
                    static_cast<const float*>(values) + written * kFloatsPerConstant,
                    kBytesPerConstant);
            }
        }
    }
    return result;
}
// The client draws each character's shadow by switching to a second back-buffer-sized colour target with no depth,
// drawing the character's meshes there flat, and switching back: two switches a caster. The client ends and begins
// the scene around its shadow mask clear: an EndScene inside a mask session is not the frame's end
// (shadow_batch_scene_end).
HRESULT __stdcall h_EndScene(IDirect3DDevice8* device) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotEndScene, 0, 0));
    if (probe_pass_drawing_) {
        return LAGB_ORIGINAL(NoArgumentsFn, kDeviceSlotEndScene)(device);
    }
    if (shadow_batch_scene_end(device)) {
        layer_frame_end(device);
    }
    zone_batch_flush(device, kZoneBatchFlushEndScene);
    return LAGB_ORIGINAL(NoArgumentsFn, kDeviceSlotEndScene)(device);
}
}  // namespace
