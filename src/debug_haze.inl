// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.

void debug_lock(const void* data, UINT size) {
    if (debug_armed_ && data && size == 112) {
        std::memcpy(debug_lock_quad_, data, 112);
        debug_lock_quad_ok_ = true;
    }
}

// `debug oldmap`: on, the sharing maps what samples a capture by the quad's frame coordinates end to end, for a
// comparison.
bool debug_old_region_ = false;
bool debug_old_region() {
    return debug_old_region_;
}
// Beside the quarter-size frame dump (`debug grab`, `fx frame`): the whole frame at its own size, four bytes a pixel,
// as C:\\lagb_haze\\frame_full.raw. With `debug grabseq` running: every other pixel of every other row instead, as
// C:\\lagb_haze\\seq_<n>.raw (n counts the haze frames since the command).
int debug_sequence_every_ = 0, debug_sequence_left_ = 0, debug_sequence_frame_ = 0;
// `debug ringfreeze K [same]`: ONE frame drawn three ways. After the K-th frame with a haze or ring capture from now
// the client's clock is held for three frames (debug_freeze: the frame step handed to the client is next to nothing, so
// the scene stands still), and those three are drawn 1 the client's own way (the sharing off), 2 the build's way, 3 the
// build's way with `onecopy` (one copy of the frame for a whole run), each written at full size to
// C:\lagb_haze\freeze_<way>.raw. With `same` all three are drawn the build's way: the files must then be equal, which
// shows that the scene stood still.
int debug_freeze_frames_to_wait_ = 0, debug_freeze_way_ = 0, debug_freeze_way_to_write_ = 0;
bool debug_freeze_same_ = false;
// `debug pair2 N`: the Nth frame with a haze from now is kept as the engine draws it (pair_a), and the frame right
// after it is drawn with every particle left to the client and kept too (pair_b). Both are read into memory first and
// written to C:\lagb_haze afterwards; the first frame is held in a surface on the card until then, so the two frames
// are one frame apart and no read or file write sits between them.
// orig (`debug pair2 N original`): the second frame is the ORIGINAL GAME'S: the screen-copy sharing and the haze pass
// are off for it too. state 1: the frame being drawn now is the client's side; 2: its read is due
namespace {
int debug_pair2_in_ = 0, debug_pair2_state_ = 0, debug_pair2_keep_[2] = {};
bool debug_pair2_original_ = false;
IDirect3DSurface8* debug_pair2_a_ = nullptr;
}
bool debug_layer_none() {
    return debug_pair2_state_ == 1;
}
void debug_frame_write(IDirect3DSurface8* sys, const char* path, UINT w, UINT h, UINT step) {
    D3DLOCKED_RECT lr;
    if (SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
        if (FILE* f = fopen(path, "wb")) {
            for (UINT y = 0; y < h; y += step) {
                const std::uint8_t* row = static_cast<const std::uint8_t*>(lr.pBits) + y * lr.Pitch;
                if (step == 1) {
                    fwrite(row, 4, w, f);
                } else for (UINT x = 0; x < w; x += 2) {
                    fwrite(row + x * 4, 4, 1, f);
                }
            }
            fclose(f);
        }
        sys->UnlockRect();
    }
}
void debug_frame_full(IDirect3DDevice8* d) {
    D3DSURFACE_DESC fd;
    if (FAILED(capture_frame_target_->GetDesc(&fd))) {
        return;
    }
    const RECT all = { 0, 0, static_cast<LONG>(fd.Width), static_cast<LONG>(fd.Height) };
    // the engine's side: copied on the card, read when the client's side is
    if (debug_pair2_state_ == 1 && !debug_pair2_a_) {
        POINT at = { 0, 0 };
        if (
            FAILED(d->CreateRenderTarget(fd.Width, fd.Height, fd.Format, D3DMULTISAMPLE_NONE, FALSE, &debug_pair2_a_))
                || !debug_pair2_a_
                || FAILED(
                    LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(
                        d, capture_frame_target_, &all, 1, debug_pair2_a_, &at))) {
            if (debug_pair2_a_) {
                debug_pair2_a_->Release();
            }
            debug_pair2_a_ = nullptr;
            debug_pair2_state_ = 0;
        }
        return;
    }
    IDirect3DSurface8* sys = debug_read(d, capture_frame_target_, all);
    if (!sys) {
        return;
    }
    if (debug_pair2_state_ == 2) {
        IDirect3DSurface8* a = debug_read(d, debug_pair2_a_, all);
        if (a) {
            debug_frame_write(a, "C:/lagb_haze/pair_a.raw", fd.Width, fd.Height, 1);
            a->Release();
            debug_frame_write(sys, "C:/lagb_haze/pair_b.raw", fd.Width, fd.Height, 1);
        }
        debug_pair2_a_->Release();
        debug_pair2_a_ = nullptr;
        sys->Release();
        debug_pair2_state_ = 0;
        return;
    }
    const UINT step = (debug_sequence_left_ > 0 && !debug_freeze_way_to_write_) ? 2 : 1;
    char path[80];
    if (debug_freeze_way_to_write_) {
        snprintf(path, sizeof(path), "C:/lagb_haze/freeze_%d.raw", debug_freeze_way_to_write_);
        debug_freeze_way_to_write_ = 0;
    } else if (step == 2) {
        snprintf(path, sizeof(path), "C:/lagb_haze/seq_%03d.raw", debug_sequence_frame_);
    } else {
        snprintf(path, sizeof(path), "C:/lagb_haze/frame_full.raw");
    }
    debug_frame_write(sys, path, fd.Width, fd.Height, step);
    sys->Release();
    if (debug_sequence_left_ > 0) {
        --debug_sequence_left_;
    }
}

// The effects layer is about to paint what it holds onto the client's target (layer_paint, the layer unbound, its
// quad not yet drawn). With hazepair a run open on the frame ends here, so that its END holds START and the run's own
// fans alone; a paint onto another target leaves the run open and is taken out of the count debug_pair checks.
void debug_composite(IDirect3DDevice8* d) {
    if (!debug_pair_ || !debug_run_open_) {
        return;
    }
    if (layer_client_target() != capture_frame_target_) {
        ++debug_composites_;
        return;
    }
    debug_close(d);
    fprintf(debug_log_, "pair ended by composite\n");
}

// `debug hazemiss`: for the calls the hook did not skip while a run was open for skipping, what differed from the run's
// first step. [0..5] the inputs: matrix, shift, view, half viewport, target size, colour; [6..21] render states in
// kCaptureRenderStates order;
// [22..37] stage 0 states in kCaptureStage0States order; [38..41] stage 1 states in kCaptureStage1States order; [42]
// the copy's texture; [43] the device's world matrix; [44] view; [45] projection; [46] viewport; [47] target; [48] the
// frame changed; [49] calls compared; [50] calls not skipped
unsigned debug_miss_[51] = {};
void debug_haze_step(IDirect3DDevice8* d, bool same, const void* inputs, const void* states) {
    ++debug_miss_[49];
    if (same) {
        return;
    }
    ++debug_miss_[50];
    const HazeInputs& in = *static_cast<const HazeInputs*>(inputs);
    const CaptureBatchState& st = *static_cast<const CaptureBatchState*>(states);
    const HazeInputs& f = haze_.inputs;
    const HazeRun& r = haze_.run;
    if (std::memcmp(in.matrix, f.matrix, 64)) {
        ++debug_miss_[0];
    }
    if (in.shift != f.shift) {
        ++debug_miss_[1];
    }
    if (std::memcmp(in.view, f.view, 64)) {
        ++debug_miss_[2];
    }
    if (std::memcmp(in.half, f.half, 8)) {
        ++debug_miss_[3];
    }
    if (std::memcmp(in.target, f.target, 8)) {
        ++debug_miss_[4];
    }
    if (in.rgb != f.rgb) {
        ++debug_miss_[5];
    }
    for (int i = 0; i < 16; ++i) {
        if (st.render_states[i] != haze_.first_fan_states.render_states[i]) {
            ++debug_miss_[6 + i];
        }
    }
    for (int i = 0; i < 16; ++i) {
        if (st.stage0_states[i] != haze_.first_fan_states.stage0_states[i]) {
            ++debug_miss_[22 + i];
        }
    }
    for (int i = 0; i < 4; ++i) {
        if (st.stage1_states[i] != haze_.first_fan_states.stage1_states[i]) {
            ++debug_miss_[38 + i];
        }
    }
    if (st.texture != haze_.first_fan_states.texture) {
        ++debug_miss_[42];
    }
    D3DVIEWPORT8 vp;
    float view[16], proj[16];
    haze_view_now(d, vp, view, proj);
    if (!cache_.transform_known[256] || std::memcmp(cache_.transforms[256], r.world, 64)) {
        ++debug_miss_[43];
    }
    if (std::memcmp(view, r.view, 64)) {
        ++debug_miss_[44];
    }
    if (std::memcmp(proj, r.projection, 64)) {
        ++debug_miss_[45];
    }
    if (std::memcmp(&vp, &r.viewport, sizeof(vp))) {
        ++debug_miss_[46];
    }
    if (layer_client_target() != haze_.frame) {
        ++debug_miss_[47];
    }
    if (!capture_valid_) {
        ++debug_miss_[48];
    }
}
// `debug hazeneed`: for every run the pass drew, the coarsest smaller copy of the capture its shader can ask for,
// worked out from the run's own constants the way src/haze.psa picks a copy: a start pixel m hops up the line is read
// at level 0.5 x log2(m) + c28.z (m up to the run's steps, 72 at most), and the line's end at log2(its spread in hops)
// + c28.w, where the spread is at most the root of K (1 - K / N) for K up to 70 hops (nothing for one step). Level 0 is
// the capture itself, 1 its half-size copy, 2 the quarter-size one, and so on; a read at level 1.4 uses copies 1 and 2.
// [k]: runs whose coarsest copy is k (k = 0: the capture alone).
unsigned debug_need_[12] = {};
double debug_need_sum_ = 0;
unsigned debug_need_count_ = 0;
// with it: where the corners of the fan the pass draws point into its result image R (0 to 1 is inside R): the lowest
// and highest coordinate over all drawn runs, the runs with a corner outside, and the mean share of the fan's width
// that lies outside
float debug_uv_low_ = 1e9f, debug_uv_high_ = -1e9f;
unsigned debug_uv_out_ = 0;
double debug_uv_share_ = 0;
void debug_haze_need(int steps, float per_hop, float line_end) {
    const float n =
        static_cast<float>(steps < 1 ? 1 : steps), half =
            n * 0.5f < 1.0f ? 1.0f : n * 0.5f < 70.0f ? n * 0.5f : 70.0f, spread = std::sqrt(half * (1.0f - half / n));
    const float deep = 0.5f * std::log2(n > 72.0f ? 72.0f : n) + per_hop, end = spread > 0.0f
        ? std::log2(spread) + line_end
        : -100.0f;
    float level = deep > end ? deep : end;
    if (level < 0) {
        level = 0;
    }
    int k = static_cast<int>(std::ceil(level));
    if (k > 11) {
        k = 11;
    }
    ++debug_need_[k];
    debug_need_sum_ += level;
    ++debug_need_count_;
    float lo = 1e9f, hi = -1e9f, ulo = 1e9f, uhi = -1e9f;
    for (int i = 1; i < 5; ++i) {
        const float u = haze_.pass_fan[i].u, v = haze_.pass_fan[i].v;
        lo = std::min(lo, std::min(u, v));
        hi = std::max(hi, std::max(u, v));
        ulo = std::min(ulo, u);
        uhi = std::max(uhi, u);
    }
    debug_uv_low_ = std::min(debug_uv_low_, lo);
    debug_uv_high_ = std::max(debug_uv_high_, hi);
    if (lo < 0.0f || hi > 1.0f) {
        ++debug_uv_out_;
    }
    if (uhi > ulo) {
        debug_uv_share_ += (std::max(0.0f, -ulo) + std::max(0.0f, uhi - 1.0f)) / (uhi - ulo);
    }
}
// With `debug grab N [every]`: for every `every`-th run (1 unless given; 12 at most) the pass draws on the grabbed
// frame, what it drew it from, into C:\lagb_haze: run<i>_R.raw (R as the fan sampled it, 256 x 256, bytes B G R A),
// run<i>_C0.raw (the capture's top level, 512 x 256) and run<i>.txt (the target's size, the run's steps, the six fan
// vertices as drawn: their coordinates into R, where they land on the target in pixels and their depth, the client's
// colours for them; the capture's map; the shaders' constants).
int debug_run_dumps_ = 0, debug_run_sequence_ = 0, debug_run_every_ = 1;
void debug_surface_raw(IDirect3DDevice8* d, IDirect3DSurface8* src, UINT w, UINT h, const char* path) {
    IDirect3DSurface8* sys = nullptr;
    if (!src || FAILED(d->CreateImageSurface(w, h, D3DFMT_A8R8G8B8, &sys)) || !sys) {
        return;
    }
    D3DLOCKED_RECT lr;
    if (
        SUCCEEDED(LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(d, src, nullptr, 0, sys, nullptr))
            && SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
        if (FILE* f = fopen(path, "wb")) {
            for (UINT y = 0; y < h; ++y) {
                fwrite(static_cast<const std::uint8_t*>(lr.pBits) + y * lr.Pitch, 4, w, f);
            }
            fclose(f);
        }
        sys->UnlockRect();
    }
    sys->Release();
}
void debug_haze_drawn(IDirect3DDevice8* d, const float (*c)[4], int count) {
    // the frame whose Present takes the grab
    if (debug_grab_in_ != 1) {
        return;
    }
    if (debug_run_sequence_++ % debug_run_every_ || debug_run_dumps_ >= 12) {
        return;
    }
    const HazeRun& r = haze_.run;
    char path[200];
    const int i = debug_run_dumps_++;
    snprintf(path, sizeof(path), "C:/lagb_haze/run%d_R.raw", i);
    debug_surface_raw(d, haze_r_surface_, 256, 256, path);
    snprintf(path, sizeof(path), "C:/lagb_haze/run%d_C0.raw", i);
    debug_surface_raw(d, haze_c0_surface_, 512, 256, path);
    snprintf(path, sizeof(path), "C:/lagb_haze/run%d.txt", i);
    FILE* f = fopen(path, "w");
    if (!f) {
        return;
    }
    fprintf(
        f,
        "target %u %u\nsteps %d s1 %.6g op_max %.6g\nrun_of_frame %d\n",
        r.frame_width,
        r.frame_height,
        r.steps,
        r.opacity_sum,
        r.opacity_max,
        debug_run_sequence_ - 1);
    for (int k = 0; k < 6; ++k) {
        fprintf(
            f,
            "vertex %d uv_into_R %.6f %.6f on_target %.3f %.3f depth %.6f client_color %08lx client_uv %.6f %.6f\n",
            k,
            haze_.pass_fan[k].u,
            haze_.pass_fan[k].v,
            r.fan_screen[k][0],
            r.fan_screen[k][1],
            r.fan_screen[k][2],
            static_cast<unsigned long>(r.fan_color[k]),
            r.fan_uv[k][0],
            r.fan_uv[k][1]);
    }
    for (int k = 0; k < 4; ++k) {
        fprintf(
            f,
            "capture_quad %d on_capture %.3f %.3f frame_uv %.6f %.6f\n",
            k,
            r.quad[k][0],
            r.quad[k][1],
            r.quad[k][2],
            r.quad[k][3]);
    }
    fprintf(
        f,
        "capture_map u = %.9g x + %.9g, v = %.9g y + %.9g\n",
        r.capture_u_scale,
        r.capture_u_offset,
        r.capture_v_scale,
        r.capture_v_offset);
    for (int k = 0; k < count; ++k) {
        fprintf(f, "c%d %.9g %.9g %.9g %.9g\n", 20 + k, c[k][0], c[k][1], c[k][2], c[k][3]);
    }
    fclose(f);
}
void debug_haze_run(bool taken, int steps, int ran) {
    ++(taken ? debug_runs_taken_ : debug_runs_left_);
    debug_run_steps_ += static_cast<unsigned>(steps);
    debug_run_steps_ran_ += static_cast<unsigned>(ran);
}

namespace {
unsigned debug_flip_count_ = 0;
bool debug_ring_frame_ = false;
}
// `debug longlog N`: every frame longer than N ms from now, of any kind, with where its time went: the clock at its
// end, its length, the time inside the real Present, inside the other driver calls, inside all of our hooks (those
// included), in the probe flush and its read-back lock, the longest stretch between two of our hooks (the client's own
// code, Windower, or the thread not running) with the ids of the hooks before and after it and its place among the
// frame's hook calls, the particle draws, whether a haze was drawn, and the three hooks with the most time. Needs `cpu
// on`. `debug longlog` writes them to C:\lagb_haze\longlog.txt and starts over.
namespace {
struct DebugLong {
    double at;
    float ms, present, driver, hooks, probe, lock, gap, top_ms[3];
    unsigned gap_at, gap_sequence;
    unsigned short before, after, parts, top_id[3];
    bool haze;
};
// whole-frame captures since `debug flips`; this frame has had one
DebugLong debug_long_[512];
int debug_long_count_ = 0;
double debug_long_ms_ = 0;
unsigned long long debug_long_frames_ = 0;
}
/* a whole-frame capture (CaptureWorldTexture: ring, model and morph hazes), for `debug flips` and `debug ringfreeze` */
void debug_quad(IDirect3DDevice8* d) {
    if (capture_lock_flipped_) {
        ++debug_flip_count_;
        debug_ring_frame_ = true;
    }
    if (!capture_quad_whole_) {
        debug_haze_frame_ = true;
        ++debug_frame_quads_;
    }
    // a whole-frame capture is another effect's
    if (!debug_armed_ || !debug_lock_quad_ok_ || !capture_frame_target_ || capture_quad_whole_) {
        return;
    }
    D3DSURFACE_DESC fd;
    if (FAILED(capture_frame_target_->GetDesc(&fd))) {
        return;
    }
    if (!debug_frame_haze_) {  // the frame's first haze capture: is this haze frame one to record
        debug_frame_haze_ = true;
        debug_frame_record_ = debug_ordinal_ >= debug_skip_ && (debug_ordinal_ - debug_skip_) % debug_every_ == 0;
        if (debug_frame_record_) {
            snprintf(debug_base_, sizeof(debug_base_), "%s_f%03d", debug_prefix_, debug_ordinal_);
            char path[320];
            snprintf(path, sizeof(path), "%s.txt", debug_base_);
            debug_log_ = fopen(path, "w");
            if (!debug_log_) {
                debug_armed_ = false;
                snprintf(debug_status_, sizeof(debug_status_), "could not open %s", path);
                return;
            }
            debug_run_ = -1;
            debug_run_open_ = false;
            fprintf(
                debug_log_,
                "frame %u %u format %u share %d layer %d\n",
                fd.Width,
                fd.Height,
                static_cast<unsigned>(fd.Format),
                lagb_capshare,
                lagb_layer_mode);
            if (debug_pair_) {
                fprintf(
                    debug_log_,
                    "pair share %d layer %d nodraw %d frame_texture %d\n",
                    lagb_capshare,
                    lagb_layer_mode,
                    debug_no_draw_ ? 1 : 0,
                    texture_level0(capture_frame_texture_) == capture_frame_target_ ? 1 : 0);
            }
        }
    }
    if (!debug_log_) {
        return;
    }
    // the open run's next step: the same four positions and coordinates (the client leaves the quad's color unwritten)
    bool same = debug_run_open_;
    for (int i = 0; i < 4 && same; ++i) {
        same = !std::memcmp(debug_quad_ + i * 28, debug_lock_quad_ + i * 28, 16)
            && !std::memcmp(debug_quad_ + i * 28 + 20, debug_lock_quad_ + i * 28 + 20, 8);
    }
    if (same) {
        ++debug_steps_;
        return;
    }
    if (debug_run_open_) {
        debug_close(d);
    }
    if (debug_run_ + 1 >= kDebugRuns) {
        return;
    }
    ++debug_run_;
    debug_run_open_ = true;
    debug_steps_ = 1;
    debug_fan_ok_ = false;
    debug_fan_draw_ = false;
    std::memcpy(debug_quad_, debug_lock_quad_, 112);
    float lo_u = 1e9f, hi_u = -1e9f, lo_v = 1e9f, hi_v = -1e9f;
    for (int i = 0; i < 4; ++i) {
        float u, v;
        std::memcpy(&u, debug_quad_ + i * 28 + 0x14, 4);
        std::memcpy(&v, debug_quad_ + i * 28 + 0x18, 4);
        lo_u = u < lo_u ? u : lo_u;
        hi_u = u > hi_u ? u : hi_u;
        lo_v = v < lo_v ? v : lo_v;
        hi_v = v > hi_v ? v : hi_v;
    }
    long w = static_cast<long>(fd.Width), h = static_cast<long>(fd.Height);
    long x0 =
        static_cast<long>(std::floor(lo_u * w)) - kDebugMargin, x1 =
            static_cast<long>(std::ceil(hi_u * w)) + kDebugMargin, y0 =
                static_cast<long>(std::floor(lo_v * h)) - kDebugMargin, y1 =
                    static_cast<long>(std::ceil(hi_v * h)) + kDebugMargin;
    debug_crop_.left = x0 < 0 ? 0 : x0;
    debug_crop_.top = y0 < 0 ? 0 : y0;
    debug_crop_.right = x1 > w ? w : x1;
    debug_crop_.bottom = y1 > h ? h : y1;
    if (debug_crop_.right <= debug_crop_.left || debug_crop_.bottom <= debug_crop_.top) {
        debug_run_open_ = false;
        --debug_run_;
        return;
    }
    // hazepair reads START at the run's first fan (debug_pair_fan)
    if (debug_run_ < kDebugImages && !debug_pair_) {
        debug_grab(d, capture_frame_target_, debug_crop_, "start");
    }
    if (debug_pair_) {
        debug_pair_open(d);
    }
    fprintf(
        debug_log_,
        "run %d crop %ld %ld %ld %ld\nquad ",
        debug_run_,
        debug_crop_.left,
        debug_crop_.top,
        debug_crop_.right,
        debug_crop_.bottom);
    debug_hexadecimal(debug_quad_, 112);
    // the state the capture quad is drawn under (its sampler addressing decides what a box past the frame's edge reads)
    DWORD rs[16], tss0[16];
    for (int i = 0; i < 16; ++i) {
        rs[i] = render_state_now(d, kCaptureRenderStates[i]);
    }
    for (int i = 0; i < 16; ++i) {
        tss0[i] = capture_stage_state_now(d, 0, kCaptureStage0States[i]);
    }
    debug_words("rs", rs, 16);
    debug_words("tss0", tss0, 16);
    fprintf(debug_log_, "\n");
}
// `debug hazecopies 0|1` as the Lua asked it: the pass's targets are given up on the render thread, between frames
volatile LONG debug_haze_copies_asked_ = kDebugNotAsked;
void debug_haze_copies_request_take() {
    const LONG asked = InterlockedExchange(&debug_haze_copies_asked_, kDebugNotAsked);
    if (asked != kDebugNotAsked) {
        haze_copies_ = static_cast<int>(asked);
        haze_targets_free();
    }
}
