// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the core (core.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "core.h"
#include "probe.h"
#include "skin.h"
#include "zone.h"
#include "layer.h"
#include "share.h"
#include "trim.h"
#include "shadow.h"
namespace {
// Every state the game sets is remembered, for the batchers, the skinning path and the effects layer. Recorded state
// blocks are tracked (Begin/End/Capture/Delete) so the cache stays right after one is applied. Everything runs on the
// thread that owns the device.
void** device_table_ = nullptr;
void* device_originals_[kSavedDeviceSlots];
bool device_hooked_ = false;
// whether the device's table holds the hooks
bool device_hooked() {
    return device_hooked_;
}
// the device's MaxPrimitiveCount; 0 while not asked or not told, asked again then
UINT device_most_primitives_ = 0;
// the most primitives one draw call may hold, as the device's caps say; 0 while the device has not said
UINT device_most_primitives(IDirect3DDevice8* device) {
    D3DCAPS8 caps;
    if (!device_most_primitives_ && SUCCEEDED(device->GetDeviceCaps(&caps))) {
        device_most_primitives_ = caps.MaxPrimitiveCount;
    }
    return device_most_primitives_;
}
// ---- the user-pointer draw, shader and stream hooks, and the device hook table ----------------------------------
// the stream a user-pointer draw's vertices go through: Direct3D's stream zero (pVertexStreamZeroData), which the cache
// no longer knows after the draw
constexpr int kStreamZero = 0;
// DrawPrimitiveUP: a capture quad the copy stands for is not drawn; the engine's own quads go straight through; a
// client draw has each part's step first (the shadow session falls back, the layer paints or closes, the copy is
// retired or redirected to, an open zone run is drawn), then the device's draw.
HRESULT __stdcall h_DrawPrimitiveUP(
    IDirect3DDevice8* device, D3DPRIMITIVETYPE primitive_type, UINT primitive_count, const void* vertices, UINT stride
) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(debug_draw_mark());
    if (capture_quad_draw(device)) {
        return D3D_OK;
    }
    shadow_batch_fallback_if_open(device);
    // the engine's own user-pointer draws (the layer's composite quad, the probe pass's quads): drawn now, under the
    // state the engine set for them, with none of what a client draw sets off below (paint, close, zone flush)
    if (layer_internal_ || probe_pass_drawing_) {
        capture_own_draw();
        HRESULT result = LAGB_ORIGINAL(DrawPrimitiveUPFn, kDeviceSlotDrawPrimitiveUP)(
            device, primitive_type, primitive_count, vertices, stride);
        if (SUCCEEDED(result)) {
            cache_.stream_known[kStreamZero] = false;
        }
        return result;
    }
    int capture_stage = capture_redirect_stage();
    if (capture_stage < 0) {
        layer_paint_before_draw(device);
    }
    LAGB_DEBUG_ONLY(debug_census_draw(kDebugCensusDrawPrimitiveUserPointer, primitive_count));
    layer_close(device);
    capture_note_draw(device);
    skin_stream_unbound();
    LAGB_DEBUG_ONLY(
        trace(
            kDeviceSlotDrawPrimitiveUP,
            static_cast<unsigned int>(primitive_type),
            static_cast<unsigned int>(primitive_count)));
    zone_batch_flush(device, kZoneBatchFlushUserPointerDraw);
    LAGB_DEBUG_ONLY(debug_draw_counted(kDebugCensusDrawPrimitiveUserPointer, primitive_count));
    if (capture_stage >= 0) {
        capture_redirect_on(device, capture_stage);
    }
    HRESULT result = LAGB_ORIGINAL(DrawPrimitiveUPFn, kDeviceSlotDrawPrimitiveUP)(
        device, primitive_type, primitive_count, vertices, stride);
    if (capture_stage >= 0) {
        capture_redirect_off(device, capture_stage);
    }
    if (SUCCEEDED(result)) {
        cache_.stream_known[kStreamZero] = false;
    }
    return result;
}
// DrawIndexedPrimitiveUP: the same steps as a client's DrawPrimitiveUP, without the copy's redirect
HRESULT __stdcall h_DrawIndexedPrimitiveUP(
    IDirect3DDevice8* device,
    D3DPRIMITIVETYPE primitive_type,
    UINT min_index,
    UINT vertex_count,
    UINT primitive_count,
    const void* indices,
    D3DFORMAT index_format,
    const void* vertices,
    UINT stride) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(debug_draw_mark());
    if (capture_quad_draw(device)) {
        return D3D_OK;
    }
    shadow_batch_fallback_if_open(device);
    layer_paint_before_draw(device);
    LAGB_DEBUG_ONLY(debug_census_draw(kDebugCensusDrawIndexedPrimitiveUserPointer, primitive_count));
    layer_close(device);
    capture_note_draw(device);
    skin_stream_unbound();
    LAGB_DEBUG_ONLY(
        trace(
            kDeviceSlotDrawIndexedPrimitiveUP,
            static_cast<unsigned int>(primitive_type),
            static_cast<unsigned int>(min_index)));
    zone_batch_flush(device, kZoneBatchFlushUserPointerDraw);
    LAGB_DEBUG_ONLY(debug_draw_counted(kDebugCensusDrawIndexedPrimitiveUserPointer, primitive_count));
    HRESULT result = LAGB_ORIGINAL(DrawIndexedPrimitiveUPFn, kDeviceSlotDrawIndexedPrimitiveUP)(
        device, primitive_type, min_index, vertex_count, primitive_count, indices, index_format, vertices, stride);
    if (SUCCEEDED(result)) {
        cache_.stream_known[kStreamZero] = false;
    }
    return result;
}
// SetVertexShader: a handle a built mesh is drawn with stays off the device while the skinning is on (its draw binds
// the skinning shader); any other handle gets the client's constants back first and goes to the device. The cache
// keeps the handle either way.
HRESULT __stdcall h_SetVertexShader(IDirect3DDevice8* device, DWORD handle) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotSetVertexShader, static_cast<unsigned int>(handle), 0));
    note(kEntryVertexShader, 0, handle);
    LAGB_DEBUG_ONLY(
        debug_repeat(kDeviceSlotSetVertexShader, 0, cache_.vertex_shader_known && cache_.vertex_shader == handle));
    // drawn through the skinning shader instead
    if (lagb_skin && skin_mesh_by_handle(handle)) {
        if (!recording_) {
            cache_.vertex_shader = handle;
            cache_.vertex_shader_known = true;
        }
        return D3D_OK;
    }
    skin_client_shader(device);
    HRESULT result = LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(device, handle);
    if (SUCCEEDED(result) && !recording_) {
        cache_.vertex_shader = handle;
        cache_.vertex_shader_known = true;
    }
    return result;
}
// SetStreamSource: the buffer goes to hook_buffer_vtable (the vertex buffers' Lock, Unlock and Release are hooked
// through it), the skinning is told, and the stream is kept in the cache once the device took it outside a recording.
HRESULT __stdcall h_SetStreamSource(
    IDirect3DDevice8* device, UINT stream, IDirect3DVertexBuffer8* buffer, UINT stride) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(
        trace(kDeviceSlotSetStreamSource, static_cast<unsigned int>(stream), reinterpret_cast<unsigned int>(buffer)));
    hook_buffer_vtable(
        buffer,
        &vertex_buffer_table_,
        &vertex_buffer_lock_original_,
        &vertex_buffer_unlock_original_,
        reinterpret_cast<void*>(&h_VertexBufferLock),
        reinterpret_cast<void*>(&h_VertexBufferUnlock),
        &vertex_buffer_release_original_,
        reinterpret_cast<void*>(&h_VertexBufferRelease));
    skin_stream_set(stream);
    if (stream < kStateCacheStreams) {
        note(kEntryStream, stream, reinterpret_cast<DWORD>(buffer), stride);
        HRESULT result = LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(device, stream, buffer, stride);
        if (SUCCEEDED(result) && !recording_) {
            cache_.stream_buffers[stream] = buffer;
            cache_.stream_strides[stream] = stride;
            cache_.stream_known[stream] = true;
        }
        return result;
    }
    return LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(device, stream, buffer, stride);
}

// the device methods the engine hooks: each one's slot in the device's method table and the hook that goes there
struct DeviceHook {
    int slot;
    void* function;
};
const DeviceHook kDeviceHooks[] = {
    { kDeviceSlotReset, reinterpret_cast<void*>(&h_Reset) },
    { kDeviceSlotPresent, reinterpret_cast<void*>(&h_Present) },
    { kDeviceSlotBeginScene, reinterpret_cast<void*>(&h_BeginScene) },
    { kDeviceSlotEndScene, reinterpret_cast<void*>(&h_EndScene) },
    { kDeviceSlotCopyRects, reinterpret_cast<void*>(&h_CopyRects) },
    { kDeviceSlotSetRenderTarget, reinterpret_cast<void*>(&h_SetRenderTarget) },
    { kDeviceSlotClear, reinterpret_cast<void*>(&h_Clear) },
    { kDeviceSlotSetTransform, reinterpret_cast<void*>(&h_SetTransform) },
    { kDeviceSlotSetLight, reinterpret_cast<void*>(&h_SetLight) },
    { kDeviceSlotLightEnable, reinterpret_cast<void*>(&h_LightEnable) },
    { kDeviceSlotSetRenderState, reinterpret_cast<void*>(&h_SetRenderState) },
    { kDeviceSlotBeginStateBlock, reinterpret_cast<void*>(&h_BeginStateBlock) },
    { kDeviceSlotEndStateBlock, reinterpret_cast<void*>(&h_EndStateBlock) },
    { kDeviceSlotApplyStateBlock, reinterpret_cast<void*>(&h_ApplyStateBlock) },
    { kDeviceSlotCaptureStateBlock, reinterpret_cast<void*>(&h_CaptureStateBlock) },
    { kDeviceSlotDeleteStateBlock, reinterpret_cast<void*>(&h_DeleteStateBlock) },
    { kDeviceSlotCreateStateBlock, reinterpret_cast<void*>(&h_CreateStateBlock) },
    { kDeviceSlotSetTexture, reinterpret_cast<void*>(&h_SetTexture) },
    { kDeviceSlotSetTextureStageState, reinterpret_cast<void*>(&h_SetTextureStageState) },
    { kDeviceSlotDrawPrimitive, reinterpret_cast<void*>(&h_DrawPrimitive) },
    { kDeviceSlotDrawIndexedPrimitive, reinterpret_cast<void*>(&h_DrawIndexedPrimitive) },
    { kDeviceSlotDrawPrimitiveUP, reinterpret_cast<void*>(&h_DrawPrimitiveUP) },
    { kDeviceSlotDrawIndexedPrimitiveUP, reinterpret_cast<void*>(&h_DrawIndexedPrimitiveUP) },
    { kDeviceSlotSetVertexShader, reinterpret_cast<void*>(&h_SetVertexShader) },
    { kDeviceSlotSetStreamSource, reinterpret_cast<void*>(&h_SetStreamSource) },
    { kDeviceSlotMultiplyTransform, reinterpret_cast<void*>(&h_MultiplyTransform) },
    { kDeviceSlotSetViewport, reinterpret_cast<void*>(&h_SetViewport) },
    { kDeviceSlotSetMaterial, reinterpret_cast<void*>(&h_SetMaterial) },
    { kDeviceSlotSetClipPlane, reinterpret_cast<void*>(&h_SetClipPlane) },
    { kDeviceSlotSetClipStatus, reinterpret_cast<void*>(&h_SetClipStatus) },
    { kDeviceSlotSetCurrentTexturePalette, reinterpret_cast<void*>(&h_SetCurrentTexturePalette) },
    { kDeviceSlotSetVertexShaderConstant, reinterpret_cast<void*>(&h_SetVertexShaderConstant) },
    { kDeviceSlotSetIndices, reinterpret_cast<void*>(&h_SetIndices) },
    { kDeviceSlotSetPixelShader, reinterpret_cast<void*>(&h_SetPixelShader) },
    { kDeviceSlotSetPixelShaderConstant, reinterpret_cast<void*>(&h_SetPixelShaderConstant) },
    { kDeviceSlotCreateVertexBuffer, reinterpret_cast<void*>(&h_CreateVertexBuffer) },
    { kDeviceSlotCreateIndexBuffer, reinterpret_cast<void*>(&h_CreateIndexBuffer) },
    // only a debug build hooks CreateVertexShader: its crash trace is all the hook does
    LAGB_DEBUG_ONLY({ kDeviceSlotCreateVertexShader, reinterpret_cast<void*>(&debug_create_vertex_shader_hook) },)
    { kDeviceSlotDeleteVertexShader, reinterpret_cast<void*>(&h_DeleteVertexShader) }
};
// The device hooks put in: the table's first kSavedDeviceSlots entries kept, the state cache emptied, and every
// listed slot pointed at its hook. False when they could not be (reported: engine_failure).
bool device_hooks_install() {
    if (lagb_teardown_done) {
        engine_failure(kFailureSetup, "device hooks");
        return false;
    }
    // a debug build's count-only mode (`hooks count`) holds the Present slot: it is undone before the full hooks go in
    LAGB_DEBUG_ONLY(
        if (!debug_count_only_undo()) {
            engine_failure(kFailureSetup, "device hooks");
            return false;
        });
    if (device_hooked_) {
        return true;
    }
    // a fresh install only: with the hooks live the render thread may be replaying the shadow mask with the index
    // buffers this releases
    shadow_batch_reset();
    if (!device_) {
        engine_failure(kFailureSetup, "device hooks");
        return false;
    }
    device_table_ = *reinterpret_cast<void***>(device_);
    DWORD old_protection;
    if (!VirtualProtect(device_table_, kSavedDeviceSlots * sizeof(void*), PAGE_READWRITE, &old_protection)) {
        engine_failure(kFailureSetup, "device hooks");
        return false;
    }
    std::memcpy(device_originals_, device_table_, kSavedDeviceSlots * sizeof(void*));
    cache_reset();
    for (auto& hook : kDeviceHooks) {
        device_table_[hook.slot] = hook.function;
    }
    DWORD ignored;
    VirtualProtect(device_table_, kSavedDeviceSlots * sizeof(void*), old_protection, &ignored);
    device_hooked_ = true;
    LAGB_DEBUG_ONLY(debug_count_only_cursor_back());
    return true;
}
// Native d3d8.dll rewrites the recordable state slots of the device table (SetTransform, SetRenderState, SetTexture,
// the shaders and their constants, the streams, ApplyStateBlock...) with its own entries when the game records a state
// block; d8vk never touches the table. A slot found back at the entry saved at install gets the hook again; a slot
// holding anything else is someone else's and is left alone.
int device_hooks_rehook() {
    LAGB_DEBUG_ONLY(if (debug_count_only_on()) { return 0; });
    // nothing is put back once the teardown is asked: a frame during the unload's last resort would hook again the
    // slots it restored
    if (lagb_teardown_req) {
        return 0;
    }
    if (!device_hooked_ || !device_table_) {
        return 0;
    }
    int slots_to_rehook = 0;
    for (auto& hook : kDeviceHooks) {
        if (device_table_[hook.slot] == device_originals_[hook.slot] && device_originals_[hook.slot] != hook.function) {
            ++slots_to_rehook;
        }
    }
    if (!slots_to_rehook) {
        return 0;
    }
    DWORD old_protection;
    if (!VirtualProtect(device_table_, kSavedDeviceSlots * sizeof(void*), PAGE_READWRITE, &old_protection)) {
        return 0;
    }
    for (auto& hook : kDeviceHooks) {
        if (device_table_[hook.slot] == device_originals_[hook.slot] && device_originals_[hook.slot] != hook.function) {
            device_table_[hook.slot] = hook.function;
        }
    }
    DWORD ignored;
    VirtualProtect(device_table_, kSavedDeviceSlots * sizeof(void*), old_protection, &ignored);
    return slots_to_rehook;
}

// The device's table, its buffers' tables and the texture table back as they were (the unload, `hooks count`); what
// the hooks kept goes in device_hooks_release.
void device_hooks_unhook() {
    LAGB_DEBUG_ONLY(debug_count_only_undo());
    unhook_buffer_vtables();
    trim_unhook();
    if (!device_hooked_) {
        return;
    }
    // Put back only the slots that still point at this module: anything hooked
    // on top of us afterwards is left alone.
    HMODULE this_module = nullptr;
    GetModuleHandleExA(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCSTR>(&device_hooks_unhook),
        &this_module);
    MODULEINFO module_info = {};
    bool module_known = this_module
        && GetModuleInformation(GetCurrentProcess(), this_module, &module_info, sizeof(module_info));
    DWORD old_protection;
    if (VirtualProtect(device_table_, kSavedDeviceSlots * sizeof(void*), PAGE_READWRITE, &old_protection)) {
        for (int slot = 0; slot < kSavedDeviceSlots; ++slot) {
            std::uint8_t* method = static_cast<std::uint8_t*>(device_table_[slot]);
            bool ours = module_known ? (
                method >= static_cast<std::uint8_t*>(module_info.lpBaseOfDll)
                    && method < static_cast<std::uint8_t*>(module_info.lpBaseOfDll) + module_info.SizeOfImage
            ) : (device_table_[slot] != device_originals_[slot]);
            if (ours) {
                device_table_[slot] = device_originals_[slot];
            }
        }
        DWORD ignored;
        VirtualProtect(device_table_, kSavedDeviceSlots * sizeof(void*), old_protection, &ignored);
    }
    device_hooked_ = false;
}
// after device_hooks_unhook: the shadow-mask records with the index buffers they hold, the texture maps
void device_hooks_release() {
    shadow_batch_reset();
    trim_release();
}
}  // namespace
