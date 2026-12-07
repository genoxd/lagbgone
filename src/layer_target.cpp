// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the effects layer (layer.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "layer.h"
#include "zone.h"
#include "share.h"
namespace {
// ---- the effects layer's buffer (`fx lowres`) ----------------------------------------------------------------------
// A render target of the frame's size over the divisor (`fx lowres div N`), bound in the client's target's place while
// the layer draws into it and painted onto the frame by layer_paint (layer_draw.cpp). Its draws are the effect paths'.
// It is made on the render thread at its first use and made again after the divisor changes (given back at the frame's
// end, where nothing draws into it); Reset and unload release it.
extern "C" {
int lagb_layer_mode = 0;  // 0 off, 3 the depth-tested effects layer (`fx lowres on`)
// `fx lowres div N`: the effects layer is made at the frame's size over this (1 to 8)
float lagb_layer_divisor = 1.0f;
}
// the divisor has changed: the layer is given back at the frame's end (layer_frame_end), where nothing draws into it,
// and made again at its next use
volatile LONG layer_divisor_changed_ = 0;
// the layer's buffer: its texture, the texture's top level and its size in texels
IDirect3DTexture8* layer_texture_ = nullptr;
IDirect3DSurface8* layer_surface_ = nullptr;
unsigned layer_width_ = 0;
unsigned layer_height_ = 0;
bool layer_target_failed_ = false;  // the buffer could not be made: not tried again until it is released
// the target holds nothing since its last paint: the next bind clears it
bool layer_target_clean_ = true;
bool layer_bound_ = false;  // the buffer is bound in the client's target's place
bool layer_internal_ = false;  // the layer's own draws are being made: the device hooks pass them straight through
bool layer_dirty_ = false;  // the buffer holds draws not yet painted onto the frame
// what the client had when the buffer was bound, put back at the unbind: its target and depth surface (each held by
// a reference), its depth test and its viewport
IDirect3DSurface8* layer_client_target_ = nullptr;
IDirect3DSurface8* layer_client_depth_ = nullptr;
DWORD layer_client_zenable_ = 1;
D3DVIEWPORT8 layer_client_viewport_ = {};
// the layer's buffer is bound in the client's target's place
inline bool layer_is_bound() {
    return layer_bound_;
}
// the client's own target: while the layer's buffer is bound, the one the layer took over from
inline IDirect3DSurface8* layer_client_target() {
    return layer_bound_ ? layer_client_target_ : client_target_;
}
// the client's own depth surface: while the layer's buffer is bound, the one the layer took over from
inline IDirect3DSurface8* layer_client_depth() {
    return layer_bound_ ? layer_client_depth_ : client_depth_stencil_;
}
void layer_rectangle_reset();
// the layer's buffer and what it holds of the client's given back (a device reset, a new divisor, the unload)
void layer_target_release() {
    if (layer_surface_) {
        layer_surface_->Release();
    }
    if (layer_texture_) {
        layer_texture_->Release();
    }
    layer_surface_ = nullptr;
    layer_texture_ = nullptr;
    if (layer_client_target_) {
        layer_client_target_->Release();
    }
    if (layer_client_depth_) {
        layer_client_depth_->Release();
    }
    layer_client_target_ = layer_client_depth_ = nullptr;
    layer_bound_ = false;
    layer_dirty_ = false;
    layer_target_failed_ = false;
    layer_target_clean_ = true;
    layer_rectangle_reset();
}
constexpr float kLayerRoundToNearest = 0.5f;  // added before a size is cut to a whole number of texels
constexpr unsigned kLayerMinimumSize = 16;  // texels: a layer narrower or lower than this is not made
// The layer's buffer made at the current target's size over the divisor; false when it is too small to make or the
// device refused it (kept as failed until the buffer is released).
bool layer_target_make(IDirect3DDevice8* device) {
    if (layer_texture_) {
        return true;
    }
    if (layer_target_failed_) {
        return false;
    }
    IDirect3DSurface8* target = nullptr;
    D3DSURFACE_DESC description = {};
    layer_internal_ = true;
    if (FAILED(device->GetRenderTarget(&target)) || !target) {
        layer_internal_ = false;
        layer_target_failed_ = true;
        return false;
    }
    // the frame's size over the divisor (`fx lowres div N`; 1, the frame's own size, by default)
    target->GetDesc(&description);
    target->Release();
    layer_width_ = static_cast<unsigned>(
        static_cast<float>(description.Width) / lagb_layer_divisor + kLayerRoundToNearest);
    layer_height_ = static_cast<unsigned>(
        static_cast<float>(description.Height) / lagb_layer_divisor + kLayerRoundToNearest);
    if (
        layer_width_ < kLayerMinimumSize
            || layer_height_ < kLayerMinimumSize
            || FAILED(
                device->CreateTexture(
                    layer_width_,
                    layer_height_,
                    1,
                    D3DUSAGE_RENDERTARGET,
                    D3DFMT_A8R8G8B8,
                    D3DPOOL_DEFAULT,
                    &layer_texture_))
            || !layer_texture_
            || FAILED(layer_texture_->GetSurfaceLevel(0, &layer_surface_))
            || !layer_surface_) {
        if (layer_texture_) {
            layer_texture_->Release();
        }
        layer_texture_ = nullptr;
        layer_surface_ = nullptr;
        layer_target_failed_ = true;
        layer_internal_ = false;
        engine_failure(kFailureGraphics, "effects layer texture");
        return false;
    }
    layer_internal_ = false;
    return true;
}
// the client's shader constants saved at the bind: Direct3D 8's 96 vertex and 8 pixel shader constant registers, four
// floats each (core.h's kKeptVertexConstants, kKeptPixelConstants and kFloatsPerConstant)
float layer_saved_vertex_constants_[kKeptVertexConstants * kFloatsPerConstant];
float layer_saved_pixel_constants_[kKeptPixelConstants * kFloatsPerConstant];
bool layer_constants_saved_ = false;
// The client's vertex shader constants, uploaded while the layer is bound: its unbind restores the constants saved at
// bind, so a client upload in between must land in that copy too, or the next zone draw runs with a stale transform.
void layer_vertex_constants_set(DWORD first, const void* values, DWORD count) {
    if (layer_bound_ && layer_constants_saved_ && values && first < kKeptVertexConstants) {
        DWORD rows = count;
        if (first + rows > kKeptVertexConstants) {
            rows = kKeptVertexConstants - first;
        }
        std::memcpy(
            layer_saved_vertex_constants_ + first * kFloatsPerConstant,
            values,
            rows * kFloatsPerConstant * sizeof(float));
    }
}
// the same for the client's pixel shader constants
void layer_pixel_constants_set(DWORD first, const void* values, DWORD count) {
    if (layer_bound_ && layer_constants_saved_ && values && first < kKeptPixelConstants) {
        DWORD rows = count;
        if (first + rows > kKeptPixelConstants) {
            rows = kKeptPixelConstants - first;
        }
        std::memcpy(
            layer_saved_pixel_constants_ + first * kFloatsPerConstant, values, rows * kFloatsPerConstant * sizeof(float)
        );
    }
}
// The layer's buffer bound in the client's target's place, with no depth buffer: the client's target, depth surface,
// viewport, depth test and shader constants are kept for the unbind, an open zone run goes onto the frame first, and
// a buffer that holds nothing is cleared. False when the buffer cannot be had or bound.
bool layer_bind(IDirect3DDevice8* device) {
    if (layer_bound_) {
        return true;
    }
    if (!layer_target_make(device)) {
        return false;
    }
    layer_internal_ = true;
    layer_client_target_ = nullptr;
    layer_client_depth_ = nullptr;
    device->GetRenderTarget(&layer_client_target_);
    device->GetDepthStencilSurface(&layer_client_depth_);
    device->GetViewport(&layer_client_viewport_);
    // from the device, not the cache: a state block may have set it
    {
        layer_client_zenable_ = 0;
        LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(device, D3DRS_ZENABLE, &layer_client_zenable_);
    }
    // batched draws still pending go onto the frame now, not into the layer's target (the Clear below would flush
    // them there and wipe them)
    zone_batch_flush(device, kZoneBatchFlushDeviceChange);
    {
        // the client's shader constants as the device holds them: put back at the unbind
        layer_constants_saved_ = SUCCEEDED(
            LAGB_ORIGINAL(GetConstantsFn, kDeviceSlotGetVertexShaderConstant)(
                device, 0, layer_saved_vertex_constants_, kKeptVertexConstants))
            && SUCCEEDED(
                LAGB_ORIGINAL(GetConstantsFn, kDeviceSlotGetPixelShaderConstant)(
                    device, 0, layer_saved_pixel_constants_, kKeptPixelConstants));
    }
    if (FAILED(device->SetRenderTarget(layer_surface_, nullptr))) {
        if (layer_client_target_) {
            layer_client_target_->Release();
        }
        if (layer_client_depth_) {
            layer_client_depth_->Release();
        }
        layer_client_target_ = layer_client_depth_ = nullptr;
        layer_internal_ = false;
        return false;
    }
    if (layer_target_clean_) {
        device->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
        layer_target_clean_ = false;
    }
    // raw: the cache keeps the client's view of the state
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(device, D3DRS_ZENABLE, FALSE);
    layer_internal_ = false;
    layer_bound_ = true;
    return true;
}
// the client's target, depth surface, viewport, depth test and shader constants back as the bind kept them
void layer_unbind(IDirect3DDevice8* device) {
    if (!layer_bound_) {
        return;
    }
    layer_internal_ = true;
    device->SetRenderTarget(layer_client_target_, layer_client_depth_);
    device->SetViewport(&layer_client_viewport_);
    // the client's current value: it may have set ZENABLE through the hook while the layer was bound, and the filter
    // would drop its next identical call
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
        device,
        D3DRS_ZENABLE,
        cache_.render_state_known[D3DRS_ZENABLE] ? cache_.render_states[D3DRS_ZENABLE] : layer_client_zenable_);
    if (layer_constants_saved_) {
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(
            device, 0, layer_saved_vertex_constants_, kKeptVertexConstants);
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetPixelShaderConstant)(
            device, 0, layer_saved_pixel_constants_, kKeptPixelConstants);
        layer_constants_saved_ = false;
    }
    if (layer_client_target_) {
        layer_client_target_->Release();
    }
    if (layer_client_depth_) {
        layer_client_depth_->Release();
    }
    layer_client_target_ = layer_client_depth_ = nullptr;
    layer_internal_ = false;
    layer_bound_ = false;
}
// The layer's buffer unbound before a call of the client's that must reach the client's own target: the target, its
// depth, the viewport, the depth test and the shader constants come back (layer_unbind). What the buffer holds stays in
// it until layer_paint paints it.
void layer_close(IDirect3DDevice8* device) {
    if (layer_internal_) {
        return;
    }
    if (layer_bound_) {
        layer_unbind(device);
    }
}
// The client reads its frame back during the frame (a 256 x 256 copy that a distortion ring samples), so the layer
// goes onto the frame before a switch to a narrower target or to the back buffer while it holds draws, not only at
// the frame's end (layer_paint_before_switch).
// the swap chain's back buffer, learned each frame at BeginScene: the client draws the HUD after switching to it, so
// the layer composites before that switch (a window wider than the scene is not "narrower", so the width test alone
// would put the effects over the HUD)
IDirect3DSurface8* back_buffer_ = nullptr;
// BeginScene: the back buffer learned, once a device
void layer_back_buffer_learn(IDirect3DDevice8* device) {
    if (!back_buffer_) {
        IDirect3DSurface8* back_buffer = nullptr;
        if (SUCCEEDED(device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back_buffer)) && back_buffer) {
            back_buffer_ = back_buffer;
            back_buffer->Release();
        }
    }
}
// a device reset: the back buffer is learned again
void layer_back_buffer_forget() {
    back_buffer_ = nullptr;
}
// h_SetRenderTarget, while the layer holds draws: painted onto the frame before a switch to a target narrower than
// the client's viewport or to the back buffer
void layer_paint_before_switch(IDirect3DDevice8* device, IDirect3DSurface8* target) {
    if (lagb_layer_mode != kLayerModeDepthTested || !layer_dirty_ || layer_internal_) {
        return;
    }
    bool narrower = false;
    D3DSURFACE_DESC description = {};
    {
        narrower = target
            && SUCCEEDED(target->GetDesc(&description))
            && client_viewport_known_
            && description.Width < client_viewport_.Width;
    }
    // a switch to the back buffer composites as well (the client draws the HUD after it)
    bool to_back_buffer = target && target == back_buffer_ && target != client_target_;
    // recorded draws go onto the layer before a frame copy they may sample, composite or not
    if (!narrower && !to_back_buffer) {
        return;
    }
    // a debug build's call census counts the early composites
    LAGB_DEBUG_ONLY(++lagb_fx3b[kLayerEarlyPaints]);
    layer_paint(device);
    LAGB_DEBUG_ONLY(debug_census_early_composite());
}
// The frame's end (EndScene, Present): the batched fans go onto the frame, the buffer is unbound and, after a change
// of divisor, given back; what the layer holds is painted.
void layer_frame_end(IDirect3DDevice8* device) {
    if (layer_internal_) {
        return;
    }
    capture_flush_held_fans(device);
    layer_close(device);
    if (layer_divisor_changed_) {
        InterlockedExchange(&layer_divisor_changed_, 0);
        layer_target_release();
    }
    LAGB_DEBUG_ONLY(debug_census_layer_end());
    if (lagb_layer_mode == kLayerModeDepthTested) {
        layer_paint(device);
    }
    // a debug build's `fx range` and `fx abrr` number the layer's draws from 0 again
    LAGB_DEBUG_ONLY(debug_effect_range_frame_end());
    LAGB_DEBUG_ONLY(debug_layer_comparison_frame_end());
}
}  // namespace
