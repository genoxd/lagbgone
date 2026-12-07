// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone, frame-copy sharing (one copy of the frame for a run of distortion bands, the fans of a run batched) and the
// haze pass that draws a run in one go, as the other parts may use them.
#ifndef LAGB_SHARE_H
#define LAGB_SHARE_H
#include "core.h"

namespace {
// ---- for the device hooks -------------------------------------------------------------------------------------------
// The first draw inside the client's round trip to its capture target: true when it is a capture the copy stands for
// and is skipped (the band draws that follow sample the copy)
bool capture_quad_draw(IDirect3DDevice8* device);
// a draw the device is about to make on the current target: a draw onto the frame retires the copy
void capture_note_draw(IDirect3DDevice8* device);
// the stage the client bound its capture texture on, for a band drawn now; -1: none
int capture_redirect_stage();
// for one band draw: the copy whose texels are nearer the client's 256 over the region, and, unless the region is the
// whole frame, a texture transform mapping the element's 0..1 onto its region; and put back
void capture_redirect_on(IDirect3DDevice8* device, int stage);
void capture_redirect_off(IDirect3DDevice8* device, int stage);
// a screen-distortion fan sampling the shared copy: into the batch instead of the device
bool capture_fan_take(IDirect3DDevice8* device, D3DPRIMITIVETYPE primitive, UINT count);
// the batched fans drawn and the batch emptied: under the state the first was drawn with, in world space with the
// region baked into the coordinates, in as few draws as the device takes; only the states it touches are set and put
// back
void capture_batch_flush(IDirect3DDevice8* device);
// the batch flushed when it holds fans (capture_batch_flush ends a haze run in it first, held fans or not)
void capture_flush_held_fans(IDirect3DDevice8* device);
// The client's switch of target (h_SetRenderTarget): before the effects layer's close, whether it is the switch to the
// capture target (the batched fans go onto the frame first when the capture reads it; any other switch leaves the round
// trip); after the close, the round trip opened
bool capture_switch_begin(IDirect3DDevice8* device, IDirect3DSurface8* target);
void capture_switch_end(bool to_capture);
// a clear of the frame (h_Clear) and a copy from or onto it (h_CopyRects): the batched fans go onto it first, and a
// colour clear or a copy onto it retires the copy
void capture_clear(IDirect3DDevice8* device, DWORD flags);
void capture_copy_rects(IDirect3DDevice8* device, IDirect3DSurface8* source, IDirect3DSurface8* destination);
// the effects layer's or the haze pass's own draw onto the frame (h_DrawPrimitiveUP): it retires the copy
void capture_own_draw();
// The vertex buffer lock hooks keep the client's last lock for the sharing: the two capture quads are four 28-byte
// vertices locked just before the target switch, a fan is six 24-byte vertices in a 144-byte lock. The lock (its
// pointer, null when it failed); whether the unlock has not taken it yet; the unlock, which keeps a fan or a quad.
void capture_lock_note(void* pointer, UINT size);
inline bool capture_lock_open();
void capture_unlock_note();
// Present: the copy no longer holds the frame, the capture target and the frame texture are looked up again
void capture_frame_begin();
// the copy no longer holds the frame; why: the position of lagb_capshare_stats that counts the cause
void capture_retire(int why);
// from h_Present, after the frame's last draw: the copy is given back and the next capture makes it at the new size
void capture_resize_apply();
// the copies and the fan batch's memory given up (a device reset, the unload)
void capture_release();
// Once a load, at the first frame after the start (h_Present): does the Direct3D layer make the pass's two shaders and
// a depth texture of the effects layer's format? DXVK 2.5.2 and newer refuse a Direct3D 8 game a pixel shader above
// 1.4, and 2.7 and newer that format as well. A layer that refuses either has its hazes drawn by the fan batch.
// Shaders that were made are kept: the pass draws with them.
void haze_layer_check(IDirect3DDevice8* device);
// The client's switch to its capture target, with the frame still bound (h_SetRenderTarget). A capture that cannot be
// the run's next step (another quad, or the frame has changed since P1) ends the run here, where its fan can go
// straight onto the frame.
void haze_switch(IDirect3DDevice8* device);
// The frame's end (h_Present, after the batch's last draw): no run crosses it; the pass's targets and the fan batch's
// memory go back after a frame that did not use them.
void haze_frame_end(IDirect3DDevice8* device);

// ---- for the other parts --------------------------------------------------------------------------------------------
// the frame step's once-a-frame requests: the haze hook put in or taken out as `fx haze` asks
void haze_hook_frame();
// the haze hook taken out (with the tick hooks: tick_hooks_remove)
void haze_hook_remove();
// the client's pointer to its effect capture holder, read at the engine's start (the shadow batcher's
// shadow_mask_pointer_install)
bool capture_holder_install();
// a texture's level-0 surface, the pointer only, for identity (the shadow batcher's mask test)
IDirect3DSurface8* texture_level0(IDirect3DBaseTexture8* texture);

// ---- settings and counters of the Lua interface ---------------------------------------------------------------------
constexpr int kCaptureStats = 12;  // lagb_capshare_stats's positions
extern "C" {
extern int lagb_capshare;  // `fx share on|off`
extern int lagb_capshare_batch;  // `fx share batch on|off`
extern int lagb_capshare_div;  // `fx share div N`
// by position (capture_share.cpp's CaptureStat): [0] copies of the frame made, [1] captures shared, [2] copies retired
// by a draw onto the frame, [3] by a colour clear of the frame or a copy onto it, [4] band draws redirected to the
// copy, [5] frames with a shared capture, [6] capture quads left to the client (the sharing off, the last lock not a
// quad's, no copy), [7] shared captures of a region of the frame, [8] fans batched, [9] batch draws, [10] effect-model
// passes into the capture target (drawn as they are), [11] bands whose own texture transform was composed with the
// region
extern unsigned int lagb_capshare_stats[kCaptureStats];
}
// a size asked from Lua (`fx share div N`, or the saved setting at load, login and logout): taken at the frame's end
// (capture_resize_apply), where nothing samples the copy; 0: nothing asked
extern volatile LONG capture_divisor_wanted_;
// the client's capture target and its texture, as the holder names them (capture_resolve)
extern IDirect3DSurface8* capture_surface_;
extern IDirect3DBaseTexture8* capture_texture_;
// the addon's own copy of the frame is the frame's size over lagb_capshare_div
extern UINT capture_copy_width_;
extern UINT capture_copy_height_;
// the client's frame texture, renderer +0x194, as the renderer names it (capture_resolve)
extern IDirect3DBaseTexture8* capture_frame_texture_;
extern int haze_on_;  // `fx haze on|off`: off takes the hook away, and every step runs
// Whether the Direct3D layer makes what the pass needs, asked once a load (haze_layer_check). Written on the drawing
// thread and read on the Lua's, which tells the player once when it is kHazeLayerRefused.
enum HazeLayerAnswer { kHazeLayerNotAsked = 0, kHazeLayerSupported = 1, kHazeLayerRefused = 2 };
extern volatile LONG haze_layer_answer_;
}  // namespace

#if LAGB_DEBUG
namespace {
// read by the debug files (debug_haze.inl, debug_haze_stats.inl, debug_hazepair.inl, debug_command.inl,
// debug_frame.inl, debug_frame_dump.inl): the pass's settings and objects and the sharing's copies
extern int haze_commit_;  // a run of this many steps goes to the pass; a shorter one is drawn by the fan batch
extern int haze_copies_;  // C0 keeps its own smaller copies (0: it has its top level only, and every read is of that)
extern DWORD haze_pixel_shader_, haze_capture_pixel_shader_;
extern bool haze_failed_;
extern IDirect3DSurface8* haze_c0_surface_;
extern IDirect3DSurface8* haze_r_surface_;
extern IDirect3DSurface8* capture_small_surface_;
void haze_targets_free();
void haze_shaders_free();
bool capture_texture_bound();
DWORD capture_stage_state_now(IDirect3DDevice8* device, DWORD stage, D3DTEXTURESTAGESTATETYPE type);
// the last capture quad's and fan's locks, the capture's round trip
extern bool capture_quad_whole_, capture_lock_flipped_;
extern std::uint8_t capture_fan_bytes_[144];
extern IDirect3DSurface8* capture_frame_target_;
extern bool capture_valid_;
// and, of the sharing's and the pass's own types (CaptureBatchState, CaptureFanVertex, CaptureBatchFan, HazeInputs,
// HazeRun, HazeState): kCaptureRenderStates, kCaptureStage0States, kCaptureStage1States, capture_batch_ (the fan batch,
// a GrowingArray<CaptureBatchFan>), capture_batch_state_now, GetViewportFn, haze_, haze_drop, haze_same_fan, haze_map,
// haze_view_now, haze_first_step, haze_count, haze_fan_coordinates, haze_draw, haze_commit, haze_fan_again,
// haze_client_, haze_inputs, haze_fan_shape and haze_constants
}  // namespace
#endif
#endif
