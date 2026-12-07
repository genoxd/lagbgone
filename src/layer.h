// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone, the depth-tested effects layer (`fx lowres`): the client's effect draws drawn into a buffer at a fraction
// of the frame's size and painted onto the frame, as the other parts may use it.
#ifndef LAGB_LAYER_H
#define LAGB_LAYER_H
#include "core.h"

namespace {
// lagb_layer_mode's value for the depth-tested effects layer (`fx lowres on`); 0 is off
constexpr int kLayerModeDepthTested = 3;
// the layer's vertex declaration: the sprite cut builds its vertices in the same layout
#include "fx_vs.h"

// ---- for the device hooks -------------------------------------------------------------------------------------------
// whether the draw comes from one of the client's effect paths (the draw wrapper's caller)
inline bool layer_caller_is_effect();
// the blend the layer reproduces and an add operation: the draw is one the layer may take
inline bool layer_takes_blend(IDirect3DDevice8* device);
// an effect path's DrawPrimitive taken into the layer; false: the client draws it
bool layer_draw(IDirect3DDevice8* device, D3DPRIMITIVETYPE primitive, UINT start, UINT count);
// a draw of the client's about to land on the frame that writes depth or does not blend: what the layer holds is
// painted first
inline void layer_paint_before_draw(IDirect3DDevice8* device);
// the layer painted onto the frame: ONE / INVSRCALPHA with the buffer's coverage, no depth
void layer_paint(IDirect3DDevice8* device);
// the layer's buffer unbound before a call of the client's that must reach the client's own target; what it holds is
// painted later (layer_paint)
void layer_close(IDirect3DDevice8* device);
// a render-target switch of the client's while the layer holds draws: the layer goes onto the frame first
void layer_paint_before_switch(IDirect3DDevice8* device, IDirect3DSurface8* target);
// the frame's end (EndScene, Present): the layer's last paint, and a size asked for put in force
void layer_frame_end(IDirect3DDevice8* device);
// a CopyRects copy of the frame while the layer holds draws: the layer goes onto the frame first
void layer_paint_before_copy(IDirect3DDevice8* device);
// the client's vertex and pixel shader constant uploads, also into the layer's saved copy while it is bound
void layer_vertex_constants_set(DWORD first, const void* values, DWORD count);
void layer_pixel_constants_set(DWORD first, const void* values, DWORD count);
// the swap chain's back buffer, learned at BeginScene and forgotten at a device reset
void layer_back_buffer_learn(IDirect3DDevice8* device);
void layer_back_buffer_forget();
// Every SetRenderTarget that names the client's frame depth gets the texture's surface instead (called from the hook).
inline IDirect3DSurface8* layer_depth_surface_map(IDirect3DSurface8* depth);
// At BeginScene: if the device still holds the client's own depth, swap ours in so the frame's depth lands in the
// texture.
void layer_depth_texture_begin_scene(IDirect3DDevice8* device);
// The client's frame depth surface, learned from the game object the probe pass reads it from; the texture made to
// match it.
bool layer_depth_texture_make(IDirect3DDevice8* device);
// the frame's end (h_Present): a depth texture the haze pass asked for is made, and the layer's tables grow ahead
void layer_depth_texture_frame_end(IDirect3DDevice8* device);
// the layer's target, depth texture and shaders given up (a device reset, the unload)
void layer_target_release();
void layer_depth_texture_release();
void layer_shaders_release(IDirect3DDevice8* device);

// ---- for the other parts --------------------------------------------------------------------------------------------
// the hook on the client's draw wrapper put in (with the tick hooks): it tells which effect path a draw comes from
void layer_caller_hook_install();
// and taken out (with the tick hooks: tick_hooks_remove)
void layer_caller_hook_remove();
// The vertices of a draw about to go into the layer, as the engine holds them on the CPU side (the buffer's mirror, or
// a one-time copy of a buffer the client never locks again). nullptr when they cannot be had; *why then says which
// case.
const std::uint8_t* layer_draw_vertices(
    IDirect3DDevice8* device,
    D3DPRIMITIVETYPE primitive,
    UINT count,
    UINT start,
    UINT* vertex_count_out,
    UINT* stride_out,
    int* why);
// a buffer gone: the one-time copy of its vertices dropped; and every such copy freed at the unload
void layer_static_vertices_drop(void* buffer);
void layer_static_vertices_free();
// Whether the device makes a depth texture of that format at all (haze_layer_check): a small one, given back at once.
bool depth_format_accepted(IDirect3DDevice8* device);
// the layer's own draws are being made: the device hooks pass them straight to the device
extern bool layer_internal_;
// the layer's buffer is bound in the client's target's place; the client's own target and depth surface behind it (the
// current ones when it is not bound)
inline bool layer_is_bound();
inline IDirect3DSurface8* layer_client_target();
// the haze pass needs the depth texture: it is made at the frame's end; and the texture, null until made
void layer_depth_texture_request();
inline IDirect3DTexture8* layer_depth_texture();

// ---- settings and counters of the Lua interface ---------------------------------------------------------------------
constexpr int kLayerRectangleCounts = 12;  // lagb_layer_rectangle_counts's positions
extern "C" {
extern int lagb_layer_mode;  // 0 off, 3 the depth-tested effects layer (`fx lowres on`)
// `fx lowres div N`: the effects layer is made at the frame's size over this (1 to 8)
extern float lagb_layer_divisor;
extern int lagb_layer_rectangle;  // 1: paint the rectangle (Lua turns it on at load)
// [0] paints as a rectangle, [1] whole paints with the rectangle on, [2] draws whose vertices could not be read, [3]
// with a vertex on or behind the camera plane, [4] of another primitive type, [5] read-once copies that failed (the
// buffer's description, its read-only lock or the memory for the copy), [6] draws bounded, [7] stride under 12 bytes,
// [8] whole paints with the layer dirty but nothing bounded, [9] whole paints forced by an unbounded draw, [10] draws
// with every vertex on or behind the camera plane (clipped whole: skipped), [11] paints skipped because the layer held
// only such draws (its buffer is still clear)
extern unsigned int lagb_layer_rectangle_counts[kLayerRectangleCounts];
// the rectangles' area summed, in viewports: the mean fraction is this over [0]
extern float lagb_layer_rectangle_area;
}
// the divisor has changed: the layer is given back at the frame's end (layer_frame_end), where nothing draws into it,
// and made again at its next use
extern volatile LONG layer_divisor_changed_;
}  // namespace

#if LAGB_DEBUG
namespace {
// read by the debug files (debug_fx_*.inl, debug_command.inl, debug_calls.inl, debug_sprites.inl, debug_hazepair.inl):
// the layer's target and its binding, the draw wrapper's caller and the layer's counters; they also call
// layer_draw_setup, layer_draw_teardown, layer_draw_issue and layer_rectangle_add and name SetVertexShaderFn,
// SetConstantsFn, LayerDrawRecord, kLayerDepthTolerance and kLayerDepthToleranceGrowth, which take or are the layer's
// own types and constants
extern IDirect3DTexture8* layer_texture_;
extern IDirect3DSurface8* layer_surface_;
extern unsigned layer_width_, layer_height_;
extern bool layer_target_failed_;
bool layer_bind(IDirect3DDevice8* device);
void layer_unbind(IDirect3DDevice8* device);
extern unsigned layer_caller_;  // the return address the wrapper was called from, while one of its draws runs
// the layer holds draws not yet painted onto the frame (also read by h_SetRenderTarget's census in a debug build)
extern bool layer_dirty_;
// the layer's counts, which only the debug build keeps (defined in debug_calls.inl, read by name): lagb_fx3 [0] layer
// draws made, [1] composites (the layer painted onto the frame); lagb_fx3b [0] early composites (at a switch to a
// narrower target or to the back buffer), [1] composites before a draw of the client's that could cover the layer
// (layer_paint_before_draw), [2] CopyRects calls made while the layer held draws (composited first)
extern "C" {
extern unsigned int lagb_fx3[2];
extern unsigned int lagb_fx3b[3];
}
// their positions
enum LayerCount { kLayerCountDraws = 0, kLayerCountPaints = 1 };
enum LayerEventCount {
    kLayerEarlyPaints = 0,
    kLayerPaintsBeforeBlendedDraw = 1,  // layer_paint_before_draw
    kLayerCopyRectsPaints = 2
};
}  // namespace
#endif
#endif
