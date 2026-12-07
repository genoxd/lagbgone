// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone, shadow mask batching (the client's per-part switches to its shadow mask answered without switching, the
// silhouettes drawn in one pass when the mask is read), as the other parts may use it.
#ifndef LAGB_SHADOW_H
#define LAGB_SHADOW_H
#include "core.h"
#include "skin.h"

namespace {
// the client's pointers to its shadow mask texture and to the effect capture holder, read at install from the code
// that creates or uses them
bool shadow_mask_pointer_install();
// is surface the client's shadow mask? The client's global names the texture; surface is the mask when it is that
// texture's level 0
bool shadow_mask_is(IDirect3DSurface8* surface);
// the mask's notes and the recording dropped, the recording's memory given back (a device reset, the unload)
void shadow_mask_release();
// the recording dropped, its index buffers released (the frame's end, the device hooks' install and release); its
// memory given back when nothing was recorded since the last reset
void shadow_batch_reset();
// what is recorded drawn onto the mask now and the client's state put back; why: the position of
// lagb_shadow_batch_stats that counts the cause
void shadow_batch_replay(IDirect3DDevice8* device, int why);
// The device hooks' moments of a session (the client's round trip to its shadow mask, answered without switching).
// True from these three: the hook answers D3D_OK and makes no call. The client's switch (into the mask: recorded from
// here; back to the target the device never left: nothing to do; anything else completes the mask first)
bool shadow_batch_switch(IDirect3DDevice8* device, IDirect3DSurface8* target, IDirect3DSurface8* depth_stencil);
// the mask's clear, taken; its viewport, swallowed
bool shadow_batch_clear(DWORD flags, D3DCOLOR color);
bool shadow_batch_viewport();
// a skinned draw while a session is open: recorded (true), or the session falls back (false)
bool shadow_batch_take(
    IDirect3DDevice8* device,
    SkinMesh& skin_mesh,
    int variant,
    D3DPRIMITIVETYPE primitive_type,
    UINT min_index,
    UINT vertex_count,
    UINT start_index,
    UINT primitive_count);
// any other draw while a session is open: the session falls back (what is recorded goes onto the mask now, then the
// switch the client asked for is made for real)
void shadow_batch_fallback_if_open(IDirect3DDevice8* device);
// a copy that reads or writes the mask, and the decal's bind of it: what is recorded is drawn onto the mask first
void shadow_batch_copy(IDirect3DDevice8* device, IDirect3DSurface8* source, IDirect3DSurface8* destination);
void shadow_batch_texture(IDirect3DDevice8* device, IDirect3DBaseTexture8* texture);
// EndScene: outside a session what is recorded is drawn; true when no session is open, so the scene's end is the
// frame's (the client ends and begins the scene around its mask clear)
bool shadow_batch_scene_end(IDirect3DDevice8* device);
// the records made with this mesh forgotten before its buffers go (the skinning's skin_mesh_drop)
void shadow_mask_forget(const SkinMesh& mesh);

// settings and counters of the Lua interface
constexpr LONG kShadowBatchNotAsked = -1;  // lagb_shadow_batch_asked: nothing asked
constexpr int kShadowStats = 10;  // lagb_shadow_batch_stats's positions
extern "C" {
// 1 while the shadow mask is batched (the default; the device hooks read it)
extern int lagb_shadow_batch;
// -1: nothing asked; 0 or 1: `shadowbatch off|on` as the Lua asked, taken at the frame's end (shadow_batch_reset)
extern volatile LONG lagb_shadow_batch_asked;
// [0] sessions (mask clears taken), [1] draws recorded, [2] replays, [3] draws replayed, [4] fallbacks, [5] records
// refused (the draw not prepared, or no memory), [6] replays at scene end, [7] replays at a foreign switch, [8] records
// whose mesh was gone, [9] replays before a copy
extern unsigned int lagb_shadow_batch_stats[kShadowStats];
}
}  // namespace
#endif
