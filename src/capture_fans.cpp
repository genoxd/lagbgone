// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of frame-copy sharing and the haze pass (share.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "share.h"
#include "layer.h"
namespace {
// The last fan's six vertices (capture_fan_bytes_) through the world matrix the cache holds, with the shared capture's
// region in their texture coordinates
void capture_fan_to_world(CaptureFanVertex* vertices) {
    const float* world = cache_.transforms[D3DTS_WORLD];
    for (int vertex = 0; vertex < kFanVertices; ++vertex) {
        float position[3];
        std::memcpy(position, capture_fan_bytes_ + vertex * kFanVertexBytes, sizeof(position));
        DWORD colour;
        std::memcpy(&colour, capture_fan_bytes_ + vertex * kFanVertexBytes + kFanVertexColour, sizeof(colour));
        float uv[2];
        std::memcpy(uv, capture_fan_bytes_ + vertex * kFanVertexBytes + kFanVertexUv, sizeof(uv));
        // the position (x, y, z, 1) through the world matrix: x, y and z are its first three columns
        vertices[vertex].x = position[0] * world[0 * kMatrixSide + 0]
            + position[1] * world[1 * kMatrixSide + 0]
            + position[2] * world[2 * kMatrixSide + 0]
            + world[3 * kMatrixSide + 0];
        vertices[vertex].y = position[0] * world[0 * kMatrixSide + 1]
            + position[1] * world[1 * kMatrixSide + 1]
            + position[2] * world[2 * kMatrixSide + 1]
            + world[3 * kMatrixSide + 1];
        vertices[vertex].z = position[0] * world[0 * kMatrixSide + 2]
            + position[1] * world[1 * kMatrixSide + 2]
            + position[2] * world[2 * kMatrixSide + 2]
            + world[3 * kMatrixSide + 2];
        vertices[vertex].colour = colour;
        vertices[vertex].u = capture_region_[kRegionU] + uv[0] * capture_region_[kRegionWidth];
        vertices[vertex].v = capture_region_[kRegionV] + uv[1] * capture_region_[kRegionHeight];
    }
}
// a screen-distortion fan sampling the shared copy: into the batch instead of the device
bool capture_fan_take(IDirect3DDevice8* device, D3DPRIMITIVETYPE primitive, UINT count) {
    if (
        !lagb_capshare_batch
            || !capture_fan_kept_
            || primitive != D3DPT_TRIANGLEFAN
            || count != kFanTriangles
            || !cache_.vertex_shader_known
            || cache_.vertex_shader != kFanVertexFormat
            || !cache_.transform_known[D3DTS_WORLD]) {
        return false;
    }
    capture_fan_kept_ = false;
    const CaptureBatchState state = capture_batch_state_now(device);
    // a different texture or state: the fans so far go first
    if (capture_batch_.count() && std::memcmp(&state, &capture_batch_state_, sizeof(state)) != 0) {
        capture_batch_flush(device);
    }
    if (!capture_batch_.count()) {
        capture_batch_state_ = state;
    }
    // the haze pass: the fan is its run's next step, or its run ends here, before the fan is added
    haze_fan(device, state);
    CaptureBatchFan* fan = capture_batch_.push();
    if (!fan) {
        // no memory for one more fan: the batch is drawn now (a haze run in it ends first), and this fan after it, as
        // the client draws it
        capture_batch_flush(device);
        return false;
    }
    CaptureFanVertex vertices[kFanVertices];
    capture_fan_to_world(vertices);
    // the fan as a triangle list: the centre and each pair of neighbouring rim vertices
    static const int kFanTriangleCorners[kFanBatchVertices] = { 0, 1, 2, 0, 2, 3, 0, 3, 4, 0, 4, 5 };
    for (int corner = 0; corner < kFanBatchVertices; ++corner) {
        fan->vertices[corner] = vertices[kFanTriangleCorners[corner]];
    }
    capture_batch_used_ = true;
    ++lagb_capshare_stats[kCaptureFansBatched];
    LAGB_DEBUG_ONLY(debug_haze_fan_added());
    return true;
}
// before a draw that samples the copy
void capture_fresh(IDirect3DDevice8* device) {
    if (capture_stale_ && capture_valid_) {
        capture_copy(device);
    }
}
// the batch flushed when it holds fans (capture_batch_flush ends a haze run in it first, held fans or not)
void capture_flush_held_fans(IDirect3DDevice8* device) {
    if (capture_batch_.count()) {
        capture_batch_flush(device);
    }
}
// The batch's first `fans` fans drawn (any after them are a haze run the pass draws instead), under the state the first
// was drawn with, in world space with the region baked into the coordinates, in as few draws as the device takes; only
// the states it touches are set and put back (capture_keep: from the cache, asking the device for the pixel shader, the
// viewport and what the cache does not know). The batch is emptied before the device calls, so that whatever they set
// off finds no batch to draw, and drawn from its memory, which clear keeps and nothing fills before the draw.
void capture_batch_draw(IDirect3DDevice8* device, std::size_t fans) {
    if (!device) {
        return;
    }
    capture_batch_.clear();
    if (!fans) {
        return;
    }
    ++lagb_capshare_stats[kCaptureBatchDraws];
    layer_close(device);
    capture_fresh(device);
    layer_internal_ = true;
    CaptureKeptState kept;
    capture_keep(device, kept);
    const CaptureBatchState& batch = capture_batch_state_;
    for (int state = 0; state < kCaptureRenderStateCount; ++state) {
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
            device, kCaptureRenderStates[state], batch.render_states[state]);
    }
    for (int state = 0; state < kCaptureStage0StateCount; ++state) {
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
            device, 0, kCaptureStage0States[state], batch.stage0_states[state]);
    }
    for (int state = 0; state < kCaptureStage1StateCount; ++state) {
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
            device, 1, kCaptureStage1States[state], batch.stage1_states[state]);
    }
    LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
        device, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, 0, batch.texture);
    LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, 1, nullptr);
    LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(device, D3DTS_WORLD, capture_identity());
    LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(device, kFanVertexFormat);
    if (kept.pixel_shader) {
        LAGB_ORIGINAL(TokenFn, kDeviceSlotSetPixelShader)(device, 0);
    }
    // the fans one DrawPrimitiveUP may draw: the device's most primitives a call over a fan's four triangles; a device
    // that has not told its limit draws the batch in one call
    const std::size_t limit = device_most_primitives(device) / kFanTriangles;
    const std::size_t fans_per_draw = limit ? limit : fans;
    for (std::size_t first = 0; first < fans; first += fans_per_draw) {
        const std::size_t drawn = fans - first < fans_per_draw ? fans - first : fans_per_draw;
        LAGB_ORIGINAL(DrawPrimitiveUPFn, kDeviceSlotDrawPrimitiveUP)(
            device,
            D3DPT_TRIANGLELIST,
            static_cast<UINT>(drawn * kFanTriangles),
            capture_batch_[first].vertices,
            sizeof(CaptureFanVertex));
    }
    capture_unkeep(device, kept);
    layer_internal_ = false;
}
// the batched fans drawn and the batch emptied
void capture_batch_flush(IDirect3DDevice8* device) {
    haze_flush(device);  // a haze run in the batch ends first: the pass may draw it instead
    capture_batch_draw(device, capture_batch_.count());
}
// the region mapping R (region) takes the client's coordinates (region-relative, 0..1 over its 256 x 256 capture of
// the box) to the frame copy: u' = u0 + u w, v' = v0 + v h. Row-vector convention: the offset sits in the row of the
// component that is 1 after the client's transform (the third of a 2-D coordinate), or of the projective divisor so
// it survives the division (u' = (x w + u0 q) / q).
// transform: the texture transform for the stage, whose flags give count coordinates (projected or not).
void capture_region_transform(int stage, unsigned count, bool projected, float* transform) {
    constexpr int kThirdComponentRow = 2;  // where a 2-D coordinate's 1 sits
    // a projected transform of this many coordinates or more: the offset goes into the row of the last, the divisor
    constexpr unsigned kProjectedCountLeast = 3;
    float region[kMatrixFloats] = {
        capture_region_[kRegionWidth], 0, 0, 0, 0, capture_region_[kRegionHeight], 0, 0, 0, 0, 1, 0, 0, 0, 0, 1
    };
    int offset_row = (projected && count >= kProjectedCountLeast) ? static_cast<int>(count) - 1 : kThirdComponentRow;
    region[offset_row * kMatrixSide + 0] = capture_region_[kRegionU];
    region[offset_row * kMatrixSide + 1] = capture_region_[kRegionV];
    if (count == 0 || !cache_.transform_known[D3DTS_TEXTURE0 + stage]) {
        // no transform of the client's own: R alone, as a 2-D mapping
        std::memcpy(transform, region, sizeof(region));
    } else {
        // the client's transform first, then R: the whole-frame bands scroll their coordinates through a matrix of
        // their own (R in its place would smear the frame; the matrix without R would squeeze the whole frame into
        // the band)
        const float* client = cache_.transforms[D3DTS_TEXTURE0 + stage];
        for (int row = 0; row < kMatrixSide; ++row) {
            for (int column = 0; column < kMatrixSide; ++column) {
                float sum = 0;
                for (int term = 0; term < kMatrixSide; ++term) {
                    sum += client[row * kMatrixSide + term] * region[term * kMatrixSide + column];
                }
                transform[row * kMatrixSide + column] = sum;
            }
        }
        ++lagb_capshare_stats[kCaptureBandsTransformComposed];
    }
}
constexpr float kWholeRegionTolerance = 1e-6f;  // a region this close to 0, 0, 1, 1 is the whole frame
// for one band draw: a whole-viewport element gets the 256 x 256 copy as it is (the client's own resolution); a region
// element gets the big copy and a texture transform mapping its 0..1 onto its region of the frame
void capture_redirect_on(IDirect3DDevice8* device, int stage) {
    ++lagb_capshare_stats[kCaptureBandsRedirected];
    capture_fresh(device);
    LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(
        device, static_cast<DWORD>(stage), capture_region_wide_ ? capture_small_texture_ : capture_copy_texture_);
    bool whole = std::fabs(capture_region_[kRegionU]) < kWholeRegionTolerance
        && std::fabs(capture_region_[kRegionV]) < kWholeRegionTolerance
        && std::fabs(capture_region_[kRegionWidth] - 1.0f) < kWholeRegionTolerance
        && std::fabs(capture_region_[kRegionHeight] - 1.0f) < kWholeRegionTolerance;
    // the copy stands for the whole frame: the client's coordinates, matrix and flags map into it as they are
    if (whole) {
        return;
    }
    DWORD flags = cache_.stage_state_known[stage][D3DTSS_TEXTURETRANSFORMFLAGS]
        ? cache_.stage_states[stage][D3DTSS_TEXTURETRANSFORMFLAGS]
        : 0;
    unsigned count = flags & kTransformCountMask;
    bool projected = (flags & D3DTTFF_PROJECTED) != 0;
    D3DMATRIX matrix;
    float* transform = &matrix._11;
    capture_region_transform(stage, count, projected, transform);
    LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(
        device, static_cast<D3DTRANSFORMSTATETYPE>(D3DTS_TEXTURE0 + stage), &matrix);
    if (count == 0) {
        LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
            device, static_cast<DWORD>(stage), D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
    }
}
// the client's view back: its texture, its matrix and flags as the cache holds them
void capture_redirect_off(IDirect3DDevice8* device, int stage) {
    int transform_index = D3DTS_TEXTURE0 + stage;
    LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
        device,
        static_cast<DWORD>(stage),
        D3DTSS_TEXTURETRANSFORMFLAGS,
        cache_.stage_state_known[stage][D3DTSS_TEXTURETRANSFORMFLAGS]
            ? cache_.stage_states[stage][D3DTSS_TEXTURETRANSFORMFLAGS]
            : static_cast<DWORD>(D3DTTFF_DISABLE));
    LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(
        device,
        static_cast<D3DTRANSFORMSTATETYPE>(D3DTS_TEXTURE0 + stage),
        cache_.transform_known[transform_index] ? reinterpret_cast<const D3DMATRIX*>(
            cache_.transforms[transform_index]) : capture_identity());
    LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, static_cast<DWORD>(stage), capture_texture_);
}
}  // namespace
