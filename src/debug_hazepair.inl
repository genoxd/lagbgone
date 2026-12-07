// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- hazepair: the run drawn by the haze pass as well ----
// What `debug hazepair` compared since it was armed: for each recorded run, END (the frame after the game's own steps
// drew the run) against the pass's one draw of the run onto the same START (with `nodraw`, START itself), over the
// run's crop, colour only. [0] runs compared, [1] pixels compared, [2] of them with a channel more than 2 apart, [3]
// the largest channel difference, [4] the worst run's share of such pixels per million, [5] runs recorded and not
// compared (the pass declined the run, the layer painted inside it, END or START could not be read or put back, the
// pass's equation refused), [6] the sum of every compared pixel's largest channel difference.
extern "C" {
unsigned int lagb_haze_pair[7] = {};
}
namespace {
enum HazePairCount {
    kHazePairRuns = 0,
    kHazePairPixels = 1,
    kHazePairDiffering = 2,
    kHazePairLargest = 3,
    kHazePairWorstPerMillion = 4,
    kHazePairNotCompared = 5,
    kHazePairDifferenceSum = 6
};
constexpr int kHazePairColourTolerance = 2;  // steps of 255, as the other comparisons
constexpr int kHazePairColourChannels = 3;  // the frame's alpha is not shown
constexpr double kHazePairPerMillion = 1000000.0;
constexpr unsigned int kHazePairCountCap = 0xf0000000u;
inline void haze_pair_add(unsigned int position, unsigned int amount) {
    unsigned int& count = lagb_haze_pair[position];
    count = count < kHazePairCountCap - amount ? count + amount : kHazePairCountCap;
}
// one pixel's largest channel difference
inline int haze_pair_difference(std::uint32_t a, std::uint32_t b) {
    int largest = 0;
    for (int channel = 0; channel < kHazePairColourChannels; ++channel) {
        int difference = static_cast<int>((a >> (8 * channel)) & 255) - static_cast<int>((b >> (8 * channel)) & 255);
        if (difference < 0) {
            difference = -difference;
        }
        if (difference > largest) {
            largest = difference;
        }
    }
    return largest;
}
}  // namespace
// END against the pass's drawing, two read-back copies of the run's crop of one format, pixel by pixel; false when a
// copy cannot be read
bool debug_pair_compare(IDirect3DSurface8* end, IDirect3DSurface8* ours) {
    D3DSURFACE_DESC end_description, ours_description;
    if (
        FAILED(end->GetDesc(&end_description))
            || FAILED(ours->GetDesc(&ours_description))
            || end_description.Width != ours_description.Width
            || end_description.Height != ours_description.Height
            || end_description.Format != ours_description.Format) {
        return false;
    }
    D3DLOCKED_RECT locked_end, locked_ours;
    if (FAILED(end->LockRect(&locked_end, nullptr, D3DLOCK_READONLY))) {
        return false;
    }
    if (FAILED(ours->LockRect(&locked_ours, nullptr, D3DLOCK_READONLY))) {
        end->UnlockRect();
        return false;
    }
    unsigned int differing = 0, difference_sum = 0;
    int largest = static_cast<int>(lagb_haze_pair[kHazePairLargest]);
    for (UINT y = 0; y < end_description.Height; ++y) {
        const std::uint32_t* row_end = reinterpret_cast<const std::uint32_t*>(
            static_cast<const std::uint8_t*>(locked_end.pBits) + y * locked_end.Pitch);
        const std::uint32_t* row_ours = reinterpret_cast<const std::uint32_t*>(
            static_cast<const std::uint8_t*>(locked_ours.pBits) + y * locked_ours.Pitch);
        for (UINT x = 0; x < end_description.Width; ++x) {
            const int difference = haze_pair_difference(row_end[x], row_ours[x]);
            difference_sum += static_cast<unsigned int>(difference);
            if (difference > kHazePairColourTolerance) {
                ++differing;
            }
            if (difference > largest) {
                largest = difference;
            }
        }
    }
    ours->UnlockRect();
    end->UnlockRect();
    const unsigned int pixels = end_description.Width * end_description.Height;
    ++lagb_haze_pair[kHazePairRuns];
    haze_pair_add(kHazePairPixels, pixels);
    haze_pair_add(kHazePairDiffering, differing);
    haze_pair_add(kHazePairDifferenceSum, difference_sum);
    lagb_haze_pair[kHazePairLargest] = static_cast<unsigned int>(largest);
    const unsigned int per_million = pixels ? static_cast<unsigned int>(differing * kHazePairPerMillion / pixels) : 0;
    if (per_million > lagb_haze_pair[kHazePairWorstPerMillion]) {
        lagb_haze_pair[kHazePairWorstPerMillion] = per_million;
    }
    return true;
}

void debug_pair_drop() {  // what hazepair holds for a run: START, and haze_'s hold on the frame's surfaces
    if (debug_start_) {
        debug_start_->Release();
        debug_start_ = nullptr;
    }
    if (debug_held_) {
        haze_drop();
        debug_held_ = false;
    }
    debug_why_ = nullptr;
}

// At a run's first capture: what haze_open keeps of the capture, and the effects layer's composite count
void debug_pair_open(IDirect3DDevice8* d) {
    // haze_.sample's order
    static const D3DTEXTURESTAGESTATETYPE kSample[4] = {
        D3DTSS_ADDRESSU, D3DTSS_ADDRESSV, D3DTSS_MINFILTER, D3DTSS_MAGFILTER
    };
    debug_pair_drop();
    for (int i = 0; i < 4; ++i) {
        debug_sample_[i] = capture_stage_state_now(d, 0, kSample[i]);
    }
    debug_capture_fvf_ = cache_.vertex_shader_known && cache_.vertex_shader == 0x144;
    debug_composites_ = lagb_fx3[kLayerCountPaints];
}

// The crop joined to the frame pixels the recorded fan will cover (its six vertices through its matrices and the
// viewport; the whole viewport when one lies behind the camera), with the margin, within the frame
void debug_crop_fan(IDirect3DDevice8* d) {
    D3DSURFACE_DESC fd;
    if (FAILED(capture_frame_target_->GetDesc(&fd))) {
        return;
    }
    D3DVIEWPORT8 vp = {};
    LAGB_ORIGINAL(GetViewportFn, kDeviceSlotGetViewport)(d, &vp);
    const DebugFan& f = debug_fan_;
    float wv[16], m[16];
    skin_matrix_multiply(f.world, f.view, wv);
    skin_matrix_multiply(wv, f.projection, m);
    float lo[2] = { 1e6f, 1e6f }, hi[2] = { -1e6f, -1e6f };
    for (int i = 0; i < 6; ++i) {
        float p[3];
        std::memcpy(p, f.fan_bytes + i * 24, 12);
        const float cx =
            p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12], cy =
                p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13], cw = p[0] * m[3] + p[1] * m[7] + p[2] * m[11] + m[15];
        if (cw < 1e-6f) {
            lo[0] = static_cast<float>(vp.X);
            lo[1] = static_cast<float>(vp.Y);
            hi[0] = lo[0] + static_cast<float>(vp.Width);
            hi[1] = lo[1] + static_cast<float>(vp.Height);
            break;
        }
        const float s[2] = {
            static_cast<float>(vp.X) + (1.0f + cx / cw) * 0.5f * static_cast<float>(vp.Width),
            static_cast<float>(vp.Y) + (1.0f - cy / cw) * 0.5f * static_cast<float>(vp.Height)
        };
        for (int a = 0; a < 2; ++a) {
            lo[a] = std::min(lo[a], std::max(s[a], -1e6f));
            hi[a] = std::max(hi[a], std::min(s[a], 1e6f));
        }
    }
    RECT& c = debug_crop_;
    const long w = static_cast<long>(fd.Width), h = static_cast<long>(fd.Height);
    c.left = std::max(0L, std::min(c.left, static_cast<long>(std::floor(lo[0])) - kDebugMargin));
    c.right = std::min(w, std::max(c.right, static_cast<long>(std::ceil(hi[0])) + kDebugMargin));
    c.top = std::max(0L, std::min(c.top, static_cast<long>(std::floor(lo[1])) - kDebugMargin));
    c.bottom = std::min(h, std::max(c.bottom, static_cast<long>(std::ceil(hi[1])) + kDebugMargin));
}

// The test that made haze_commit decline the run, named: its own tests in their order, then of haze_constants' the
// blending, the depth test and the fan's shape; a run that passes all of these failed on how a hop grows the capture
// (or a fan whose points do not spread).
const char* debug_declined() {
    const HazeRun& r = haze_.run;
    if (lagb_layer_mode != 3) {
        return "layer off";
    }
    if (!layer_depth_texture_) {
        return "no depth texture";
    }
    if (!haze_map()) {
        return "capture not a pixel across";
    }
    if (haze_failed_) {
        return "no pass shaders or targets";
    }
    CaptureFanVertex fan[6];
    if (!haze_fan_coordinates(fan)) {
        return "fan behind the camera";
    }
    if (
        !r.alphablendenable
            || r.srcblend != D3DBLEND_SRCALPHA
            || r.destblend != D3DBLEND_INVSRCALPHA
            || (r.blendop && r.blendop != D3DBLENDOP_ADD)) {
        return "blending";
    }
    if (r.zenable && r.zfunc != D3DCMP_LESSEQUAL) {
        return "depth test";
    }
    {
        float fc[2], fa[2], fb[2];
        if (!haze_fan_shape(r, fc, fa, fb)) {
            return "fan not a diamond";
        }
    }
    float c[kHazeConstantRows][4];
    int count = 0;
    if (!haze_constants(r, c, &count)) {
        return "hop growth";
    }
    return "target";
}

// At the run's first fan: haze_ set up for the run as haze_open (from what debug_pair_open kept), haze_first_step,
// haze_count and haze_commit leave it in normal running, except that the run is not opened, so neither the
// capture-sharing code nor the pass's own hooks see it. Null when haze_commit takes the run; otherwise why not.
const char* debug_pair_setup(IDirect3DDevice8* d) {
    // the captures were shared: the client did not draw the run
    if (lagb_capshare) {
        return "share on";
    }
    if (haze_.open) {
        return "pass busy";
    }
    // haze_open's test
    if (!debug_capture_fvf_) {
        return "capture format";
    }
    // haze_fan's for a first step
    if (layer_client_target() != capture_frame_target_) {
        return "fan not on the frame";
    }
    // capture_fan_take's
    if (!cache_.transform_known[256]) {
        return "world unknown";
    }
    // the pass reads the texture; START goes back into the target
    if (texture_level0(capture_frame_texture_) != capture_frame_target_) {
        return "frame not the captured texture";
    }
    HazeRun& r = haze_.run;
    std::memcpy(haze_.quad, debug_quad_, 112);
    std::memcpy(haze_.sample, debug_sample_, sizeof(haze_.sample));
    haze_.next = haze_.taken = haze_.declined = haze_.skip = false;
    haze_.fans = haze_.copies = 0;
    r.steps = 0;
    r.opacity_sum =
        r.opacity_square_sum =
            r.opacity_cube_sum = r.opacity_fourth_power_sum = r.clamped_opacity_sum = r.opacity_max = 0;
    haze_first_step(d, capture_batch_state_now(d));
    // the client's function hook keeps a first step's inputs to skip the steps after it: nothing is skipped here
    haze_.first = false;
    haze_count(capture_fan_bytes_[15]);
    haze_.fans = 1;
    debug_held_ = haze_commit(d);
    return debug_held_ ? nullptr : debug_declined();
}

// A later fan is the run's next step: it repeats the first but for its opacity, on a device standing as the first left
// it. haze_fan's test (haze_same_fan, haze_same_device) without haze_same_device's shared copy, which the sharing off
// never makes.
bool debug_same_step(IDirect3DDevice8* d) {
    const HazeRun& r = haze_.run;
    const CaptureBatchState st = capture_batch_state_now(d);
    D3DVIEWPORT8 vp;
    float view[16], proj[16];
    haze_view_now(d, vp, view, proj);
    return haze_same_fan(haze_.fan, capture_fan_bytes_)
        && layer_client_target() == haze_.frame
        && cache_.transform_known[256]
        && !std::memcmp(&st, &haze_.first_fan_states, sizeof(st))
        && !std::memcmp(cache_.transforms[256], r.world, 64)
        && !std::memcmp(view, r.view, 64)
        && !std::memcmp(proj, r.projection, 64)
        && !std::memcmp(&vp, &r.viewport, sizeof(vp));
}

// A fan of a run with pictures, recorded, before it is drawn. At the first: the crop grows to cover the fan, START is
// read with it (the frame stands as at the run's first capture: anything drawn on it in between would have ended the
// run), and the pass is set up for the run. At each later one: its opacity is counted when it is the run's next step.
void debug_pair_fan(IDirect3DDevice8* d, bool first) {
    if (first) {
        debug_crop_fan(d);
        fprintf(
            debug_log_,
            "pair crop %ld %ld %ld %ld\n",
            debug_crop_.left,
            debug_crop_.top,
            debug_crop_.right,
            debug_crop_.bottom);
        debug_start_ = debug_read(d, capture_frame_target_, debug_crop_);
        if (debug_start_) {
            debug_write(debug_start_, "start");
        }
        debug_why_ = !debug_start_ ? "no start" : debug_no_draw_ ? nullptr : debug_pair_setup(d);
        return;
    }
    if (!debug_held_ || debug_why_) {
        return;
    }
    if (!debug_same_step(d)) {
        debug_why_ = "fans differ";
        return;
    }
    // byte 15: the centre's alpha
    haze_count(capture_fan_bytes_[15]);
    ++haze_.fans;
}

// At the run's end, END just read (null when it could not be): START back into the frame, the pass's drawing of the run
// over it as haze_end makes it (none with nodraw), that read back as _ours.raw, and END back into the frame.
void debug_pair(IDirect3DDevice8* d, IDirect3DSurface8* end) {
    if (!debug_start_) {
        return;
    }
    const char* why = debug_why_;
    float c[kHazeConstantRows][4] = {};
    int count = 0;
    if (debug_held_) {
        const HazeRun& r = haze_.run;
        fprintf(
            debug_log_,
            "sums %d n %d s1 %.9g s2 %.9g s3 %.9g s4 %.9g op_max %.9g capped_sum %.9g\n",
            debug_run_,
            r.steps,
            static_cast<double>(r.opacity_sum),
            static_cast<double>(r.opacity_square_sum),
            static_cast<double>(r.opacity_cube_sum),
            static_cast<double>(r.opacity_fourth_power_sum),
            static_cast<double>(r.opacity_max),
            static_cast<double>(r.clamped_opacity_sum));
    }
    // the layer painted on the frame within the run: END is not START and the run's fans alone
    if (lagb_fx3[kLayerCountPaints] != debug_composites_) {
        fprintf(debug_log_, "pair invalid composite\n");
        why = "composite";
    } else if (!why && !end) {
        why = "no end";
        // haze_end's test, with the run's whole sums
    } else if (!why && debug_held_ && !haze_constants(haze_.run, c, &count)) {
        why = "equation";
    }
    if (why) {
        fprintf(debug_log_, "ours none %s\n", why);
        ++lagb_haze_pair[kHazePairNotCompared];
    } else if (!debug_put(d, debug_start_)) {
        fprintf(debug_log_, "ours none start not put back\n");
        ++lagb_haze_pair[kHazePairNotCompared];
    } else {
        // as haze_end: a run whose every step is fully transparent draws nothing
        if (debug_held_ && haze_.run.opacity_max > 0.0f) {
            haze_draw(d, haze_.pass_fan, c, count);
        }
        IDirect3DSurface8* ours = debug_read(d, capture_frame_target_, debug_crop_);
        if (ours) {
            debug_write(ours, "ours");
        }
        if (!ours || !debug_pair_compare(end, ours)) {
            ++lagb_haze_pair[kHazePairNotCompared];
        }
        if (ours) {
            ours->Release();
        }
        const bool back = debug_put(d, end);
        fprintf(debug_log_, "ours %d %s\n", debug_run_, debug_held_ ? "drawn" : "nodraw");
        if (!back) {
            fprintf(debug_log_, "pair end not put back\n");
        }
    }
    debug_pair_drop();
}

void debug_close(IDirect3DDevice8* d) {  // the open run has drawn its last fan
    debug_run_open_ = false;
    // hazepair: a run whose START was read (it drew a fan)
    if (debug_run_ < kDebugImages && (!debug_pair_ || debug_start_)) {
        IDirect3DSurface8* end = debug_read(d, capture_frame_target_, debug_crop_);
        if (end) {
            debug_write(end, "end");
        }
        if (debug_fan_ok_) {
            debug_mask(d);
        }
        if (debug_pair_) {
            debug_pair(d, end);
        }
        if (end) {
            end->Release();
        }
    }
    debug_pair_drop();
    if (debug_depth_) {
        debug_depth_->Release();
        debug_depth_ = nullptr;
    }
    fprintf(debug_log_, "end %d steps %d\n", debug_run_, debug_steps_);
}
// `debug hazedump|hazepair <prefix> [nodraw] [skip [every [count]]]` as the Lua asked it (pending: written, not yet
// taken). Taken at the frame's start: the arming drops what the last run holds on the frame's surfaces.
struct DebugHazeArming {
    bool pair, no_draw;
    char prefix[sizeof(debug_prefix_)];
    int skip, every, count;
};
DebugHazeArming debug_haze_arming_ = {};
volatile LONG debug_haze_arming_pending_ = 0;
void debug_haze_arming_request_take() {
    if (!InterlockedCompareExchange(&debug_haze_arming_pending_, 0, 0)) {
        return;
    }
    debug_pair_drop();
    debug_pair_ = debug_haze_arming_.pair;
    debug_no_draw_ = debug_haze_arming_.no_draw;
    std::memcpy(debug_prefix_, debug_haze_arming_.prefix, sizeof(debug_prefix_));
    debug_skip_ = debug_haze_arming_.skip;
    debug_every_ = debug_haze_arming_.every;
    debug_count_ = debug_haze_arming_.count;
    std::memset(lagb_haze_pair, 0, sizeof(lagb_haze_pair));
    debug_ordinal_ = 0;
    debug_recorded_ = 0;
    debug_frame_haze_ = debug_frame_record_ = false;
    debug_lock_quad_ok_ = false;
    debug_armed_ = true;
    InterlockedExchange(&debug_haze_arming_pending_, 0);
}
