// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone, the actor glow drawn through targets of its own, as the other parts may use it.
#ifndef LAGB_GLOW_H
#define LAGB_GLOW_H
#include "core.h"

namespace {
// the glow's textures given up (a device reset, the unload)
void glow_release();
// the glow's two pass hooks found and put in (`glow on`, taken at the frame's end)
void glow_install();
// and taken out (with the tick hooks: tick_hooks_remove)
void glow_hooks_remove();
// `glow on|off` as the Lua asked, taken at the frame's end (the frame step's once-a-frame requests)
void glow_frame_request();
// the divisor the Lua asked for put in force at the frame's end, before the next shrink makes its targets
void glow_divisor_apply();

// settings and counters of the Lua interface
constexpr LONG kGlowNotAsked = -1;  // lagb_glow_req: nothing asked
constexpr int kGlowStats = 8;  // lagb_glow_stats's positions
extern "C" {
// 1 while the glow is on: asked for and both pass hooks in place
extern int lagb_glow;
// -1: nothing asked; 0 or 1: `glow off|on` as the Lua asked, taken at the next frame's end
extern volatile LONG lagb_glow_req;
// the divisor in force: the glow's targets are the offscreen image's size over it (2, 4 or 8)
extern int lagb_glow_div;
// spread 0 is the ring's viewport width x 1.85 / 3840 (1.85 at a 3840-wide viewport, in proportion on other widths;
// glow_ring); a number above 0 is used as it is, at every width
extern float lagb_glow_spread;
// [0] shrinks drawn by the addon, [1] rings, [2] copies, [3] helper width, [4] height, [5] failures, [6] hooks on
// (bits), [7] calls left to the client while on
extern unsigned int lagb_glow_stats[kGlowStats];
}
// the `glow div` asked from Lua and not yet taken (glow_divisor_apply); 0: nothing asked
extern volatile LONG glow_divisor_asked_;
}  // namespace

#if LAGB_DEBUG
namespace {
// read by the debug files: debug_release_checks.inl checks what still names the glow's textures when they go
extern IDirect3DTexture8* glow_textures_[4];
}  // namespace
#endif
#endif
