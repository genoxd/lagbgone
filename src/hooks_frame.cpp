// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the core (core.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "core.h"
#include "probe.h"
#include "step.h"
#include "skin.h"
#include "zone.h"
#include "layer.h"
#include "share.h"
#include "trim.h"
#include "shadow.h"
#include "input.h"
namespace {
// ---- the device's hooks of the frame and of its state: each does the engine's part and passes the call on --------
// Present, the frame's end: each part's once-a-frame work, in the order below, then the client's Present. An unload
// asked for is done here, on the render thread, once the open zone run is drawn; the rest of the frame's end is then
// left out.
HRESULT __stdcall h_Present(
    IDirect3DDevice8* device,
    const RECT* source_rect,
    const RECT* destination_rect,
    HWND destination_window,
    const RGNDATA* dirty_region) {
    // a debug build's `debug unload hold` parks the frame here until the unload has returned, as a console unload holds
    // the render thread
    LAGB_DEBUG_ONLY(
        if (debug_present_held()) {
            return LAGB_ORIGINAL(PresentFn, kDeviceSlotPresent)(
                device, source_rect, destination_rect, destination_window, dirty_region);
        });
    HookGuard guard;
    LAGB_DEBUG_ONLY(debug_present(device));
    state_tables_first_frame(device);
    dxvk_rules_first_frame();
    /* the capture's frame ends here, not at BeginScene: the client brackets its offscreen round trips in scene pairs
       of their own */
    capture_frame_begin();
    pol_frame();
    send_frame_cursor();
    {
        // skin.h: every 16th frame the leak gauge is refreshed
        constexpr unsigned int kSkinUpkeepFrames = 16;
        static unsigned int skin_upkeep_frames = 0;
        if ((++skin_upkeep_frames % kSkinUpkeepFrames) == 0) {
            skin_table_gauge();
        }
    }
    {
        int slots_rehooked = device_hooks_rehook();
        if (slots_rehooked) {
            lagb_rehook[kRehookSlotsAtPresent] += static_cast<unsigned int>(slots_rehooked);
            ++lagb_rehook[kRehooksAtPresent];
            cache_refresh(device);
        }
    }
    LAGB_DEBUG_ONLY(debug_cpu_count_frame());
    LAGB_DEBUG_ONLY(trace(kDeviceSlotPresent, 0, 0));
    lagb_render_tid = current_thread_id();
    zone_batch_flush(device, kZoneBatchFlushPresent);
    LAGB_DEBUG_ONLY(debug_skin_comparison_frame_end());
    if (lagb_teardown_req && !lagb_teardown_done) {
        PresentFn original_present = LAGB_ORIGINAL(PresentFn, kDeviceSlotPresent);
        teardown_now();
        return original_present(device, source_rect, destination_rect, destination_window, dirty_region);
    }
    // the frame's end: a replay here would be outside the scene; the EndScene replay covered what mattered
    shadow_batch_reset();
    // a debug build's `fx frame` (and `debug grab`) writes the frame as pictures
    LAGB_DEBUG_ONLY(debug_frame_dump(device));
    layer_frame_end(device);
    capture_resize_apply();
    layer_depth_texture_frame_end(device);
    haze_layer_check(device);
    haze_frame_end(device);
    trim_frame_end();
    LAGB_DEBUG_ONLY(debug_census_frame_end());
    // a debug build's `fx census`: the frame recorded is written out as text, a frame asked for begins
    LAGB_DEBUG_ONLY(debug_effect_census_frame_end());
    LAGB_DEBUG_ONLY(const unsigned long long probe_flush_start = time_stamp_counter());
    probe_pass_flush();
    LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuProbeFlush] += time_stamp_counter() - probe_flush_start);
    zone_batch_frame_end();
    mirrors_frame_end();
    ++lagb_dev.present;
    LAGB_DEBUG_ONLY(const unsigned long long present_start = time_stamp_counter());
    HRESULT result = LAGB_ORIGINAL(PresentFn, kDeviceSlotPresent)(
        device, source_rect, destination_rect, destination_window, dirty_region);
    LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuPresentOriginal] += time_stamp_counter() - present_start);
    return result;
}
// CopyRects: the capture sharing and the shadow batch look at the copy; an open zone run and the layer's paint
// (layer_paint_before_copy) go onto the frame before it.
HRESULT __stdcall h_CopyRects(
    IDirect3DDevice8* device,
    IDirect3DSurface8* source,
    const RECT* source_rects,
    UINT rect_count,
    IDirect3DSurface8* destination,
    const POINT* destination_points) {
    HookGuard guard;
    capture_copy_rects(device, source, destination);
    shadow_batch_copy(device, source, destination);
    LAGB_DEBUG_ONLY(trace(kDeviceSlotCopyRects, reinterpret_cast<unsigned int>(source), 0));
    zone_batch_flush(device, kZoneBatchFlushDeviceChange);
    layer_paint_before_copy(device);
    return LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(
        device, source, source_rects, rect_count, destination, destination_points);
}
// SetRenderTarget: a switch the shadow batch takes is not passed on; otherwise the capture sharing and the layer do
// their part of the switch, the client's target and its depth surface (as the layer maps it) are remembered, and an
// open zone run is drawn before the target changes.
HRESULT __stdcall h_SetRenderTarget(
    IDirect3DDevice8* device, IDirect3DSurface8* target, IDirect3DSurface8* depth_stencil) {
    HookGuard guard;
    if (shadow_batch_switch(device, target, depth_stencil)) {
        return D3D_OK;
    }
    const bool capture_switch = capture_switch_begin(device, target);
    // what the layer paints onto the frame here, before the client captures it, retires the shared copy as any draw
    // onto the frame does: the capture then copies the frame again, with that paint in it (capture_switch_begin)
    depth_stencil = layer_depth_surface_map(depth_stencil);
    // taken before layer_paint_before_switch below, whose composite empties the layer
    LAGB_DEBUG_ONLY(const bool census_layer_held_draws = layer_dirty_);
    layer_close(device);
    layer_paint_before_switch(device, target);
    capture_switch_end(capture_switch);
    client_target_ = target;
    client_depth_stencil_ = depth_stencil;
    LAGB_DEBUG_ONLY(debug_census_switch(target, census_layer_held_draws));
    LAGB_DEBUG_ONLY(
        trace(
            kDeviceSlotSetRenderTarget,
            reinterpret_cast<unsigned int>(target),
            reinterpret_cast<unsigned int>(depth_stencil)));
    zone_batch_flush(device, kZoneBatchFlushDeviceChange);
    return LAGB_ORIGINAL(SetRenderTargetFn, kDeviceSlotSetRenderTarget)(device, target, depth_stencil);
}
// Clear: the layer closes its run and the capture sharing sees the clear; one the shadow batch takes is not passed
// on; an open zone run is drawn before the client's clear (the layer's own clears go straight through).
HRESULT __stdcall h_Clear(
    IDirect3DDevice8* device,
    DWORD rect_count,
    const D3DRECT* rects,
    DWORD flags,
    D3DCOLOR color,
    float z,
    DWORD stencil) {
    HookGuard guard;
    layer_close(device);
    capture_clear(device, flags);
    if (shadow_batch_clear(flags, color)) {
        return D3D_OK;
    }
    if (layer_internal_) {
        return LAGB_ORIGINAL(ClearFn, kDeviceSlotClear)(device, rect_count, rects, flags, color, z, stencil);
    }
    LAGB_DEBUG_ONLY(trace(kDeviceSlotClear, static_cast<unsigned int>(rect_count), 0));
    zone_batch_flush(device, kZoneBatchFlushDeviceChange);
    return LAGB_ORIGINAL(ClearFn, kDeviceSlotClear)(device, rect_count, rects, flags, color, z, stencil);
}
// SetTransform, SetLight, LightEnable, SetRenderState, SetTexture and SetTextureStageState below: the value is
// noted for a state block being recorded, passed on, and kept in the state cache once the device took it outside a
// recording.
HRESULT __stdcall h_SetTransform(IDirect3DDevice8* device, D3DTRANSFORMSTATETYPE state, const D3DMATRIX* matrix) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotSetTransform, static_cast<unsigned int>(state), 0));
    int index;
    if (matrix && transform_index(state, index)) {
        note(kEntryTransform, index, 0, 0, &matrix->_11);
        LAGB_DEBUG_ONLY(
            if (
                debug_repeat(
                    kDeviceSlotSetTransform,
                    0,
                    !recording_
                        && cache_.transform_known[index]
                        && std::memcmp(cache_.transforms[index], &matrix->_11, sizeof(D3DMATRIX)) == 0)
            ) { return D3D_OK; });
        HRESULT result = LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(device, state, matrix);
        if (SUCCEEDED(result) && !recording_) {
            std::memcpy(cache_.transforms[index], &matrix->_11, sizeof(D3DMATRIX));
            cache_.transform_known[index] = true;
        }
        return result;
    }
    return LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(device, state, matrix);
}
HRESULT __stdcall h_SetLight(IDirect3DDevice8* device, DWORD index, const D3DLIGHT8* light) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotSetLight, static_cast<unsigned int>(index), 0));
    if (light && index < kStateCacheLights) {
        note(kEntryLight, index, 0, 0, nullptr, light);
        HRESULT result = LAGB_ORIGINAL(SetLightFn, kDeviceSlotSetLight)(device, index, light);
        if (SUCCEEDED(result) && !recording_) {
            cache_.light[index] = *light;
            cache_.light_known[index] = true;
        }
        return result;
    }
    return LAGB_ORIGINAL(SetLightFn, kDeviceSlotSetLight)(device, index, light);
}
HRESULT __stdcall h_LightEnable(IDirect3DDevice8* device, DWORD index, BOOL enable) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotLightEnable, static_cast<unsigned int>(index), static_cast<unsigned int>(enable)));
    if (index < kStateCacheLights) {
        note(kEntryLightEnable, index, enable);
        HRESULT result = LAGB_ORIGINAL(LightEnableFn, kDeviceSlotLightEnable)(device, index, enable);
        if (SUCCEEDED(result) && !recording_) {
            cache_.light_enabled[index] = enable;
            cache_.light_enabled_known[index] = true;
        }
        return result;
    }
    return LAGB_ORIGINAL(LightEnableFn, kDeviceSlotLightEnable)(device, index, enable);
}
HRESULT __stdcall h_SetRenderState(IDirect3DDevice8* device, D3DRENDERSTATETYPE state, DWORD value) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(
        trace(kDeviceSlotSetRenderState, static_cast<unsigned int>(state), static_cast<unsigned int>(value)));
    std::uint32_t number = static_cast<std::uint32_t>(state);
    if (number < kStateCacheRenderStates) {
        note(kEntryRenderState, number, value);
        LAGB_DEBUG_ONLY(
            if (
                debug_repeat(
                    kDeviceSlotSetRenderState,
                    number,
                    !recording_ && cache_.render_state_known[number] && cache_.render_states[number] == value)
            ) { return D3D_OK; });
        LAGB_DEBUG_ONLY(const unsigned long long original_start = time_stamp_counter());
        HRESULT result = LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, state, value);
        LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuStateSetOriginals] += time_stamp_counter() - original_start);
        LAGB_DEBUG_ONLY(++lagb_cpu[kDebugCpuStateSetCalls]);
        if (SUCCEEDED(result) && !recording_) {
            cache_set_render_state(number, value);
        }
        return result;
    }
    return LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, state, value);
}
// BeginScene: the layer's two steps (layer_back_buffer_learn, layer_depth_texture_begin_scene) and the probes'
// copies that are due; not during the probe pass's own scene.
HRESULT __stdcall h_BeginScene(IDirect3DDevice8* device) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotBeginScene, 0, 0));
    if (probe_pass_drawing_) {
        return LAGB_ORIGINAL(NoArgumentsFn, kDeviceSlotBeginScene)(device);
    }
    layer_back_buffer_learn(device);
    layer_depth_texture_begin_scene(device);
    // the probe copies at the frame's first BeginScene
    probe_scene_begin();
    return LAGB_ORIGINAL(NoArgumentsFn, kDeviceSlotBeginScene)(device);
}
// The state block calls: the cache follows a block the client records (Begin, End) and takes its entries when the
// block is applied; a block whose contents it does not know (captured, created by type, or recorded while the
// runtime had put its own entries back) is not followed, and applying such a block makes the cache read the device's
// state again.
HRESULT __stdcall h_BeginStateBlock(IDirect3DDevice8* device) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotBeginStateBlock, 0, 0));
    HRESULT result = LAGB_ORIGINAL(NoArgumentsFn, kDeviceSlotBeginStateBlock)(device);
    if (SUCCEEDED(result)) {
        state_block_recording_begin();
    }
    return result;
}
HRESULT __stdcall h_EndStateBlock(IDirect3DDevice8* device, DWORD* token) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotEndStateBlock, reinterpret_cast<unsigned int>(token), 0));
    HRESULT result = LAGB_ORIGINAL(TokenOutFn, kDeviceSlotEndStateBlock)(device, token);
    // the runtime recorded through its own entries: the block's contents are unknown to the cache
    {
        int slots_rehooked = device_hooks_rehook();
        if (slots_rehooked) {
            lagb_rehook[kRehookSlotsAtEndStateBlock] += static_cast<unsigned int>(slots_rehooked);
            ++lagb_rehook[kRehooksAtEndStateBlock];
            recording_known_ = false;
        }
    }
    state_block_recording_end(SUCCEEDED(result) ? token : nullptr);
    return result;
}
HRESULT __stdcall h_ApplyStateBlock(IDirect3DDevice8* device, DWORD token) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kDeviceSlotApplyStateBlock, static_cast<unsigned int>(token), 0));
    // The entries are a block of memory of their own, freed only where the cache stops following the block
    // (state_block_forget, state_blocks_release): the pointer stands across the calls below, none of which does that.
    const StateBlockEntries* followed = state_block_find(token);
    const bool known = followed != nullptr;
    const Entry* entries = known ? followed->entries : nullptr;
    const std::uint32_t entry_count = known ? followed->count : 0;
    LAGB_DEBUG_ONLY(debug_apply_state_block(known));
    LAGB_DEBUG_ONLY(const unsigned long long apply_start = time_stamp_counter());
    HRESULT result = LAGB_ORIGINAL(TokenFn, kDeviceSlotApplyStateBlock)(device, token);
    LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuApplyStateBlockOriginal] += time_stamp_counter() - apply_start);
    if (SUCCEEDED(result)) {
        if (known) {
            for (std::uint32_t entry = 0; entry < entry_count; ++entry) {
                entry_apply(entries[entry]);
            }
        } else {
            LAGB_DEBUG_ONLY(const unsigned long long refresh_start = time_stamp_counter());
            cache_refresh(device);
            LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuRecordRefresh] += time_stamp_counter() - refresh_start);
            LAGB_DEBUG_ONLY(++lagb_cpu[kDebugCpuRecordRefreshCalls]);
        }
        skin_block_applied();
    }
    return result;
}
HRESULT __stdcall h_CaptureStateBlock(IDirect3DDevice8* device, DWORD token) {
    HookGuard guard;
    HRESULT result = LAGB_ORIGINAL(TokenFn, kDeviceSlotCaptureStateBlock)(device, token);
    // its values are now whatever the device holds; forget it rather than guess
    if (SUCCEEDED(result)) {
        state_block_forget(token);
    }
    return result;
}
HRESULT __stdcall h_DeleteStateBlock(IDirect3DDevice8* device, DWORD token) {
    HookGuard guard;
    state_block_forget(token);
    return LAGB_ORIGINAL(TokenFn, kDeviceSlotDeleteStateBlock)(device, token);
}
HRESULT __stdcall h_CreateStateBlock(IDirect3DDevice8* device, D3DSTATEBLOCKTYPE type, DWORD* token) {
    HookGuard guard;
    HRESULT result = LAGB_ORIGINAL(CreateStateBlockFn, kDeviceSlotCreateStateBlock)(device, type, token);
    if (SUCCEEDED(result) && token) {
        state_block_forget(*token);
    }
    return result;
}
HRESULT __stdcall h_SetTexture(IDirect3DDevice8* device, DWORD stage, IDirect3DBaseTexture8* texture) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(
        trace(kDeviceSlotSetTexture, static_cast<unsigned int>(stage), reinterpret_cast<unsigned int>(texture)));
    // the decal reads the mask: it is drawn now
    shadow_batch_texture(device, texture);
    if (stage < kStateCacheStages) {
        note(kEntryTexture, stage, reinterpret_cast<DWORD>(texture));
        LAGB_DEBUG_ONLY(
            debug_repeat(kDeviceSlotSetTexture, 0, cache_.texture_known[stage] && cache_.textures[stage] == texture));
        // always passed on, even when the cache holds the same pointer: a texture freed and made again at the same
        // address would look unchanged to it
        LAGB_DEBUG_ONLY(const unsigned long long original_start = time_stamp_counter());
        HRESULT result = LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, stage, texture);
        LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuStateSetOriginals] += time_stamp_counter() - original_start);
        LAGB_DEBUG_ONLY(++lagb_cpu[kDebugCpuStateSetCalls]);
        if (SUCCEEDED(result) && !recording_) {
            cache_set_texture(stage, texture);
            // a debug build's `debug releases` watches stage 0 after a ring of the glow
            LAGB_DEBUG_ONLY(debug_stage_texture_set(stage));
        }
        return result;
    }
    return LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, stage, texture);
}
HRESULT __stdcall h_SetTextureStageState(
    IDirect3DDevice8* device, DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(
        trace(kDeviceSlotSetTextureStageState, static_cast<unsigned int>(stage), static_cast<unsigned int>(type)));
    std::uint32_t number = static_cast<std::uint32_t>(type);
    if (stage < kStateCacheStages && number < kStateCacheStageStates) {
        note(kEntryStageState, (stage << kStageKeyShift) | number, value);
        LAGB_DEBUG_ONLY(
            if (
                debug_repeat(
                    kDeviceSlotSetTextureStageState,
                    0,
                    !recording_
                        && cache_.stage_state_known[stage][number]
                        && cache_.stage_states[stage][number] == value)) { return D3D_OK; });
        LAGB_DEBUG_ONLY(const unsigned long long original_start = time_stamp_counter());
        HRESULT result = LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
            device, stage, type, value);
        LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuStateSetOriginals] += time_stamp_counter() - original_start);
        LAGB_DEBUG_ONLY(++lagb_cpu[kDebugCpuStateSetCalls]);
        if (SUCCEEDED(result) && !recording_) {
            cache_set_stage_state(stage, number, value);
        }
        return result;
    }
    return LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(device, stage, type, value);
}
// the client's DrawPrimitive passed on to the driver; a debug build times it
HRESULT draw_primitive_original(
    IDirect3DDevice8* device, D3DPRIMITIVETYPE primitive_type, UINT start_vertex, UINT primitive_count) {
    LAGB_DEBUG_ONLY(const unsigned long long original_start = time_stamp_counter());
    HRESULT result = LAGB_ORIGINAL(DrawPrimitiveFn, kDeviceSlotDrawPrimitive)(
        device, primitive_type, start_vertex, primitive_count);
    LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuDrawPrimitiveOriginals] += time_stamp_counter() - original_start);
    LAGB_DEBUG_ONLY(++lagb_cpu[kDebugCpuDrawPrimitiveCalls]);
    return result;
}
}  // namespace
