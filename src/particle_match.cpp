// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the effects layer (layer.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "layer.h"
#include "probe.h"
namespace {
// ---- the draws the effects layer takes (`fx lowres`), and the layer painted before a draw that could cover it ----
constexpr DWORD kLayerMinimumViewportWidth = 1024;  // pixels
// the blend the layer reproduces: alpha-blended without a depth write, SRCALPHA over ONE or INVSRCALPHA, on a viewport
// at least 1024 wide
inline bool layer_blend_matches(IDirect3DDevice8* device) {
    return render_state_now(device, D3DRS_ALPHABLENDENABLE)
        && !render_state_now(device, D3DRS_ZWRITEENABLE)
        && render_state_now(device, D3DRS_SRCBLEND) == D3DBLEND_SRCALPHA
        && (
            render_state_now(device, D3DRS_DESTBLEND) == D3DBLEND_ONE
                || render_state_now(device, D3DRS_DESTBLEND) == D3DBLEND_INVSRCALPHA)
        && viewport_now(device)
        && client_viewport_.Width >= kLayerMinimumViewportWidth;
}
// D3DRS_BLENDOP: the layer's buffer starts black and is added onto the frame, so only the add operation can be
// reproduced there (a subtracting blend, dest - src, would leave the buffer black)
inline bool layer_blend_operation_adds(IDirect3DDevice8* device) {
    DWORD operation = render_state_now(device, D3DRS_BLENDOP);
    return operation == 0 || operation == D3DBLENDOP_ADD;
}
// A draw the layer does not take goes onto the frame now, so what the layer holds goes onto the frame first when that
// draw can cover it: one that writes depth or does not blend replaces the pixels, and the layer must not carry a held
// draw past it. A blended, depth-test-only draw only blends over them: the order of two such draws is left to the
// composite (a composite before each of them would be one for every sprite drawn between the particle draws). A
// debug build counts these composites (lagb_fx3b[1]).
inline void layer_paint_before_draw(IDirect3DDevice8* device) {
    if (
        lagb_layer_mode != kLayerModeDepthTested
            || layer_internal_
            || probe_pass_drawing_
            || !layer_dirty_
            || (render_state_now(device, D3DRS_ALPHABLENDENABLE) && !render_state_now(device, D3DRS_ZWRITEENABLE))) {
        return;
    }
    LAGB_DEBUG_ONLY(++lagb_fx3b[kLayerPaintsBeforeBlendedDraw]);
    layer_paint(device);
}
// the blend the layer reproduces and an add operation: the draw is one the layer may take
inline bool layer_takes_blend(IDirect3DDevice8* device) {
    return layer_blend_matches(device) && layer_blend_operation_adds(device);
}
}  // namespace
