// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone, the sprite cut (a sprite rectangle drawn only where its texture can show), as the other parts may use it.
#ifndef LAGB_TRIM_H
#define LAGB_TRIM_H
#include "core.h"

namespace {
// The client's draw (primitive_type, start_vertex, primitive_count) made from cut rectangles. False: nothing was drawn,
// the draw is the client's as it is.
bool trim_draw(IDirect3DDevice8* device, D3DPRIMITIVETYPE primitive_type, UINT start_vertex, UINT primitive_count);
// the frame's end: the next frame may again read a texture's alpha for the cut
void trim_frame_end();
// the unload: the texture table back
void trim_unhook();
// after trim_unhook: the maps freed
void trim_release();
// `fx cut on|off`: off leaves every sprite draw of the client whole
extern int trim_on_;
}  // namespace

#if LAGB_DEBUG
namespace {
// read by the debug files: debug_checks.inl checks the cut's read-back and its output; it also names trim_maps_,
// TrimLock and trim_build, of the cut's own types TrimMap, TrimCut and TrimLock
struct TrimVertex;
extern GrowingArray<TrimVertex> trim_vertices_;  // the cut vertices of the draw being made
}  // namespace
#endif
#endif
