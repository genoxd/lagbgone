// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone, the probe: the client's occlusion-probe read-back deferred by one to three calls (the ring's depth), and
// the probe pass that draws a frame's probes in one batch, as the other parts may use them.
#ifndef LAGB_PROBE_H
#define LAGB_PROBE_H
#include "core.h"

namespace {
// ---- the read-back --------------------------------------------------------------------------------------------------
// The client's shared probe target.
struct ProbeTarget {
    void* vtable;  // +0x00
    void* holder_vtable;  // +0x04
    std::uint32_t pad8;  // +0x08
    IDirect3DTexture8* texture;  // +0x0c  the 16 x 16 render-target texture the probe draws into
    std::uint32_t second;  // +0x10
    std::uint32_t pad14;  // +0x14
    IDirect3DSurface8* shared;  // +0x18  the one lockable surface every state shares
};
// A probe state, embedded in an actor, a door or an effect element: the halfword at +0 and the surface at +4.
struct ProbeState {
    std::uint16_t hysteresis;
    std::uint16_t counter;
    IDirect3DSurface8* surface;
};
// the read-back's counts, for the Lua interface. states counts the records made since the load; surfaces is the
// system-memory surfaces the records hold now (made less given back)
struct ProbeReadbackStats {
    std::uint32_t calls;
    std::uint32_t deferred;
    std::uint32_t synchronous;
    std::uint32_t lock_failures;
    std::uint32_t copy_failures;
    std::uint32_t states;
    std::uint32_t surfaces;
};
extern ProbeReadbackStats probe_readback_stats_;
// false = behave exactly like the client
extern bool probe_readback_deferred_;
// The read-back function patched at the engine's start (its signature found, the shared probe target and the client's
// device taken from its prologue and checked, the jump to the deferred read-back written): kStartSucceeded or why
// not; whether it is patched (also read by the Lua interface); its bytes put back (the teardown's first half)
StartResult probe_readback_install();
inline bool readback_hooked();
extern bool probe_readback_hooked_;
void probe_readback_remove();
// every record's surfaces released (the teardown's second half)
void probe_records_release();
// the probe-state release hook is in: what a part keeps per actor leaves through it, so without it nothing is kept
extern bool probe_release_hooked_;
// the frame step's pacing: the copies a probe state keeps in flight follow the mean frame step, in ticks; the depth in
// use (also read by the Lua interface)
void probe_ring_depth_set(float mean);
extern int probe_ring_depth_;

// ---- the probe pass -------------------------------------------------------------------------------------------------
// the probes queued this frame drawn in one pass into the atlas at Present, their answers read probe_lag_ flushes later
void probe_pass_flush();
// The rounds whose pass ran at an earlier flush, copied out to system memory (the frame's first BeginScene).
void probe_copy_pending();
// the probe pass's hook on the client's visibility test put in at install
bool probe_install();
// the probe pass's patch out (the teardown's first half; its objects go in teardown_release)
void probe_pass_remove();
// the probe pass's atlases and staging surfaces, and its queue's memory, given up (a device reset, the unload)
void probe_pass_release();
// a device reset (h_Reset): the queue emptied, the atlases given up and a failed batch allowed again; and the frame's
// first BeginScene (h_BeginScene): the copies due made
void probe_device_reset();
void probe_scene_begin();
// the batch has failed (it stays off until a device reset; read by the Lua interface)
extern bool probe_pass_failed_;
// the visibility test is hooked (read by the Lua interface)
extern bool probe_pass_hooked_;
// the batched probe pass is drawing: its scene bracket and its quads are the addon's own, not the client's frame
extern bool probe_pass_drawing_;
// The device state the batched pass changes, saved and restored by hand: a D3DSBT_ALL state block kept across frames
// crashes the client at zone changes. The effects layer and the frame-copy sharing save and restore around their own
// passes with it.
// the render states, and as many stage states, the pass saves (probe_pass.cpp lists them)
constexpr int kPassStateCount = 12;
struct DeviceState {
    DWORD render_states[kPassStateCount];
    DWORD stage_states[kPassStateCount];
    DWORD pixel_shader;
    DWORD vertex_shader;
    IDirect3DBaseTexture8* texture0;
    D3DVIEWPORT8 viewport;
    IDirect3DVertexBuffer8* stream0_buffer;
    UINT stride0;
};
void device_state_save(DeviceState& saved);
void device_state_restore(DeviceState& saved);
// FVF 0x104: XYZRHW | TEX1
struct TexturedVertex {
    float x, y, z, rhw, u, v;
};
// the client's game object, read from the visibility test's prologue; the layer and the sharing read it too
extern std::uint8_t** probe_game_global_;
// false = the client's probe runs where it always did
extern bool probe_pass_on_;
// the probe pass's sets of rounds: a copy is read at most kProbePassSets - 1 flushes after it was made
const int kProbePassSets = 4;
// flushes between a copy and its read (3: at 2 the read's lock is where the frame waits for the card)
extern int probe_lag_;
// the probe pass's counts, for the Lua interface
struct ProbeStats {
    std::uint32_t last_frame;
};
extern ProbeStats probe_stats_;
struct ProbePassStats {
    std::uint32_t read_failures;
    std::uint32_t last_rounds;
    std::uint32_t last_batched;
    std::uint32_t last_fallback;
};
extern ProbePassStats probe_pass_stats_;
}  // namespace
#endif
