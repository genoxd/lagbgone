// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of frame-copy sharing and the haze pass (share.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "share.h"
#include "probe.h"
#include "layer.h"
namespace {
// ---- the client's capture quad, answered from the shared frame copy (frame-copy sharing) ----------------------------
// the client's capture is 256 x 256; a coordinate u into it stands for the position 256 u - 0.5, a texel's centre
constexpr float kCaptureSize = 256.0f;
constexpr float kCaptureTexelCentre = 0.5f;
// Which part of the frame a coordinate into the client's 256 x 256 capture shows: the capture quad's own map from
// capture position to frame coordinates, a coordinate u standing for capture position 256 u - 0.5. (A patch under
// 256 pixels is copied 1:1 into a corner of the capture and the coordinates of what samples it span only that
// corner; a flipped capture has a falling map.) A quad without a map: its frame coordinates end to end.
void capture_region_from_quad() {
    // the map's two lines: [0] for u, [1] for v
    float slope[2];
    float intercept[2];
    bool fit = capture_quad_fit(capture_quad_bytes_, &slope[0], &intercept[0], &slope[1], &intercept[1]);
    LAGB_DEBUG_ONLY(if (debug_old_region()) fit = false);
    if (fit) {
        capture_region_[kRegionU] = intercept[0] - kCaptureTexelCentre * slope[0];
        capture_region_[kRegionV] = intercept[1] - kCaptureTexelCentre * slope[1];
        capture_region_[kRegionWidth] = kCaptureSize * slope[0];
        capture_region_[kRegionHeight] = kCaptureSize * slope[1];
    } else {
        capture_region_[kRegionU] = capture_lock_uv_[kQuadRangeUMin];
        capture_region_[kRegionV] = capture_lock_uv_[kQuadRangeVMin];
        capture_region_[kRegionWidth] = capture_lock_uv_[kQuadRangeUMax] - capture_lock_uv_[kQuadRangeUMin];
        capture_region_[kRegionHeight] = capture_lock_uv_[kQuadRangeVMax] - capture_lock_uv_[kQuadRangeVMin];
        // a flipped capture: its v runs from the bottom of the frame up, so the mapping into the copy runs the same
        // way
        if (capture_lock_flipped_) {
            capture_region_[kRegionV] = capture_lock_uv_[kQuadRangeVMax];
            capture_region_[kRegionHeight] = capture_lock_uv_[kQuadRangeVMin] - capture_lock_uv_[kQuadRangeVMax];
        }
    }
}
// The first draw inside the client's round trip to its capture target is the capture's copy quad or something
// else's. Only three client functions push that target: CaptureWorldTexture and DrawScreenDistortion sample the
// frame texture into it, and BeginEffectOffscreenPass clears it and has an effect model drawn into it under a
// look-down camera, with the model's own textures, for XiZone::ProjectTextureOnCollision to project onto the
// ground around the element. A first draw that samples the frame texture is a capture the copy stands for: it is
// skipped, and the band draws that follow sample the copy through the region the quad named. Any other first
// draw is the model pass and draws as it is. The switch, the viewports, the Clear and the pop around either kind
// are the client's and go through untouched; without a draw they cost the device nothing. Returns true when the
// draw is to be skipped.
bool capture_quad_draw(IDirect3DDevice8* device) {
    if (!capture_round_trip_open_ || capture_quad_seen_ || layer_internal_ || probe_pass_drawing_) {
        return false;
    }
    capture_quad_seen_ = true;
    capture_redirect_ = false;
    capture_whole_frame_ = false;
    if (!(capture_frame_texture_ && cache_.texture_known[0] && cache_.textures[0] == capture_frame_texture_)) {
        ++lagb_capshare_stats[kCaptureModelPasses];
        return false;
    }
    LAGB_DEBUG_ONLY(debug_quad(device));
    if (!lagb_capshare || capture_lock_size_ != kQuadLockBytes || capture_copy_failed_) {
        ++lagb_capshare_stats[kCaptureQuadsNotShared];
        return false;
    }
    if (!capture_valid_) {
        capture_valid_ = capture_copy(device);
    }
    if (!capture_valid_) {
        ++lagb_capshare_stats[kCaptureQuadsNotShared];
        return false;
    }
    capture_frame_shared_ = true;
    ++lagb_capshare_stats[kCapturesShared];
    if (!capture_quad_whole_) {
        ++lagb_capshare_stats[kCaptureRegionQuads];
    }
    // the whole-frame capture writes its copy upside down: that is how it is told from a fan's region capture
    capture_whole_frame_ = capture_lock_flipped_;
    capture_region_from_quad();
    // the copy whose texel size is nearer the client's 256 over the region: the small one for wide regions, the big one
    // for narrow
    {
        float frame_width = static_cast<float>(capture_copy_width_ * (lagb_capshare_div < 1 ? 1 : lagb_capshare_div));
        capture_region_wide_ = capture_region_[kRegionWidth] * capture_region_[kRegionWidth] * frame_width
            > kCaptureSize * static_cast<float>(lagb_capshare_div < 1 ? 1 : lagb_capshare_div);
    }
    // the haze pass: this capture may open a run (nothing is drawn for it yet), or it is the open run's next capture
    haze_quad(device);
    capture_redirect_ = true;
    return true;
}
}  // namespace
