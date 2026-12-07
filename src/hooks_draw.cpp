// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the core (core.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "core.h"
#include "skin.h"
#include "zone.h"
#include "layer.h"
#include "share.h"
#include "trim.h"
#include "shadow.h"
namespace {
// DrawPrimitive: each part is offered the draw in turn, and the first that takes it ends the call: a capture quad the
// copy stands for is skipped; an effect path's draw goes into the layer; a haze fan sampling the copy into the fan
// batch; a zone draw into the zone batcher's run; a sprite through the sprite cut. A draw no part takes goes to the
// device, after what the layer holds and (unless the draw can go before it) the open zone run.
HRESULT __stdcall h_DrawPrimitive(
    IDirect3DDevice8* device, D3DPRIMITIVETYPE primitive_type, UINT start_vertex, UINT primitive_count) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(debug_draw_mark());
    LAGB_DEBUG_ONLY(debug_sprite(device, primitive_type, start_vertex, primitive_count));
    if (capture_quad_draw(device)) {
        return D3D_OK;
    }
    shadow_batch_fallback_if_open(device);
    LAGB_DEBUG_ONLY(
        trace(
            kDeviceSlotDrawPrimitive, static_cast<unsigned int>(primitive_type), static_cast<unsigned int>(start_vertex)
        ));
    LAGB_DEBUG_ONLY(debug_census_draw(kDebugCensusDrawPrimitive, primitive_count));
    int capture_stage = capture_redirect_stage();
    if (lagb_layer_mode == kLayerModeDepthTested && !layer_internal_ && capture_stage < 0) {
        // an effect path's draw, through the layer
        if (layer_caller_is_effect() && layer_takes_blend(device)) {
            LAGB_DEBUG_ONLY(if (debug_particle(device, primitive_type, primitive_count)) { return D3D_OK; });
            if (layer_draw(device, primitive_type, start_vertex, primitive_count)) {
                LAGB_DEBUG_ONLY(debug_sprite_taken());
                LAGB_DEBUG_ONLY(debug_draw_counted(kDebugCensusDrawPrimitive, primitive_count));
                return D3D_OK;
            }
        }
        // any other draw (a zone element, an actor part, a refused effect, a subtracting blend) goes onto the frame
        // now: what the layer holds goes first
        layer_paint_before_draw(device);
    }
    LAGB_DEBUG_ONLY(debug_draw_primitive(device, primitive_type, primitive_count));
    layer_close(device);
    capture_note_draw(device);
    if (capture_stage >= 0 && capture_fan_take(device, primitive_type, primitive_count)) {
        LAGB_DEBUG_ONLY(debug_draw_counted(kDebugCensusDrawPrimitive, primitive_count));
        return D3D_OK;
    }
    // a debug build's `fx census`, while it records a frame, records the draw when it is a triangle list
    LAGB_DEBUG_ONLY(debug_effect_census_draw(device, primitive_type, start_vertex, primitive_count));
    LAGB_DEBUG_ONLY(debug_draw_counted(kDebugCensusDrawPrimitive, primitive_count));
    {
        int zone_answer = (lagb_zonebatch && !recording_) ? zone_batch_try(
            device, primitive_type, start_vertex, primitive_count) : kZoneDrawNotTaken;
        if (zone_answer == kZoneDrawReplaced) {
            return D3D_OK;
        }
        if (zone_answer == kZoneDrawNotTaken) {
            // a debug build's validation leaves out every other DrawPrimitive while a run is open: the cleared frame
            // holds the run's draws alone
            LAGB_DEBUG_ONLY(if (zone_batch_draw_count_ && debug_zone_run_validated()) { return D3D_OK; });
            zone_batch_other_draw(device);
        }
    }
    {
        if (capture_stage >= 0) {
            capture_redirect_on(device, capture_stage);
        }
        LAGB_DEBUG_ONLY(const bool particle_test = capture_stage < 0 && debug_particle_test_on(device));
        HRESULT result = (
            capture_stage < 0 && trim_draw(device, primitive_type, start_vertex, primitive_count)
        ) ? D3D_OK : draw_primitive_original(device, primitive_type, start_vertex, primitive_count);
        LAGB_DEBUG_ONLY(if (particle_test) { debug_particle_test_off(device); });
        if (capture_stage >= 0) {
            capture_redirect_off(device, capture_stage);
        }
        LAGB_DEBUG_ONLY(trace(kTraceDrawPrimitiveReturned, static_cast<unsigned int>(result)));
        return result;
    }
}
// DrawIndexedPrimitive: a capture quad the copy stands for is skipped; a skinned mesh's draw goes through the
// skinning shader or into the shadow mask's recording; any other draw goes to the device, sampling the copy where it
// samples the client's capture.
HRESULT __stdcall h_DrawIndexedPrimitive(
    IDirect3DDevice8* device,
    D3DPRIMITIVETYPE primitive_type,
    UINT min_index,
    UINT vertex_count,
    UINT start_index,
    UINT primitive_count) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(debug_draw_mark());
    if (capture_quad_draw(device)) {
        return D3D_OK;
    }
    LAGB_DEBUG_ONLY(
        trace(
            kDeviceSlotDrawIndexedPrimitive,
            static_cast<unsigned int>(primitive_type),
            static_cast<unsigned int>(min_index)));
    LAGB_DEBUG_ONLY(debug_census_draw(kDebugCensusDrawIndexedPrimitive, primitive_count));
    layer_paint_before_draw(device);
    layer_close(device);
    capture_note_draw(device);
    zone_batch_indexed_draw(device);
    LAGB_DEBUG_ONLY(debug_draw_counted(kDebugCensusDrawIndexedPrimitive, primitive_count));
    // a debug build's pixel comparison (`skin ab`) may take this draw: it draws it both ways and compares the two
    LAGB_DEBUG_ONLY(
        if (
            debug_skin_comparison_draw(device, primitive_type, min_index, vertex_count, start_index, primitive_count)
        ) { return D3D_OK; });
    HRESULT skinned_result = D3D_OK;
    if (
        skin_indexed_draw(
            device, primitive_type, min_index, vertex_count, start_index, primitive_count, &skinned_result)) {
        return skinned_result;
    }
    shadow_batch_fallback_if_open(device);
    // an indexed draw sampling the capture is redirected to the copy like a DrawPrimitive band: the client's texture
    // holds nothing current once its capture was skipped
    {
        LAGB_DEBUG_ONLY(const unsigned long long draw_start = time_stamp_counter());
        int capture_stage = capture_redirect_stage();
        if (capture_stage >= 0) {
            capture_redirect_on(device, capture_stage);
        }
        HRESULT result = LAGB_ORIGINAL(DrawIndexedPrimitiveFn, kDeviceSlotDrawIndexedPrimitive)(
            device, primitive_type, min_index, vertex_count, start_index, primitive_count);
        if (capture_stage >= 0) {
            capture_redirect_off(device, capture_stage);
        }
        LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuDrawIndexedPrimitiveOriginals] += time_stamp_counter() - draw_start);
        LAGB_DEBUG_ONLY(++lagb_cpu[kDebugCpuDrawIndexedPrimitiveCalls]);
        LAGB_DEBUG_ONLY(trace(kTraceDrawIndexedPrimitiveReturned, static_cast<unsigned int>(result)));
        return result;
    }
}
}  // namespace
