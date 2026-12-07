// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- the two copies of the frame a pixel comparison reads back ----
namespace {
// At the frame's size: the zone batcher's validation (`zonebatch validate`) makes them, and so does the skinning
// comparison (`skin ab`).
IDirect3DSurface8* frame_copy_[2] = { nullptr, nullptr };
UINT frame_copy_width_ = 0, frame_copy_height_ = 0;
D3DFORMAT frame_copy_format_ = D3DFMT_UNKNOWN;
}  // namespace

void debug_frame_copies_release() {
    for (int k = 0; k < 2; ++k) {
        if (frame_copy_[k]) {
            frame_copy_[k]->Release();
            frame_copy_[k] = nullptr;
        }
    }
    frame_copy_width_ = frame_copy_height_ = 0;
    // and the shadow mask comparison's two copies of the mask
    debug_shadow_compare_release();
}
