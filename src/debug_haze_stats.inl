// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.

void debug_draw_primitive(IDirect3DDevice8* d, D3DPRIMITIVETYPE t, UINT n) {
    if (
        !debug_run_open_
            || t != D3DPT_TRIANGLEFAN
            || n != 4
            || !cache_.vertex_shader_known
            || cache_.vertex_shader != 0x142
            || !capture_texture_bound()) {
        return;
    }
    const bool first = !debug_fan_ok_;
    // a fan of the open run: its vertices and the state it is drawn under
    debug_fan_draw_ = true;
    DebugFan& f = debug_fan_;
    std::memcpy(f.fan_bytes, capture_fan_bytes_, 144);
    debug_matrix(d, 256, f.world);
    debug_matrix(d, 2, f.view);
    debug_matrix(d, 3, f.projection);
    for (int i = 0; i < 16; ++i) {
        f.render_states[i] = render_state_now(d, kCaptureRenderStates[i]);
    }
    for (int i = 0; i < 16; ++i) {
        f.stage0_states[i] = capture_stage_state_now(d, 0, kCaptureStage0States[i]);
    }
    for (int i = 0; i < 4; ++i) {
        f.stage1_states[i] = capture_stage_state_now(d, 1, kCaptureStage1States[i]);
    }
    f.zbias = render_state_now(d, D3DRS_ZBIAS);
    if (!debug_depth_) {
        d->GetDepthStencilSurface(&debug_depth_);
    }
    debug_fan_ok_ = true;
    fprintf(debug_log_, "fan %d ", debug_steps_);
    debug_hexadecimal(f.fan_bytes, 144);
    debug_floats("world", f.world, 16);
    debug_floats("view", f.view, 16);
    debug_floats("proj", f.projection, 16);
    debug_words("rs", f.render_states, 16);
    debug_words("tss0", f.stage0_states, 16);
    debug_words("tss1", f.stage1_states, 4);
    fprintf(debug_log_, " zbias %lx", static_cast<unsigned long>(f.zbias));
    if (client_viewport_known_) {
        fprintf(
            debug_log_,
            " vp %lu %lu %lu %lu %.9g %.9g",
            static_cast<unsigned long>(client_viewport_.X),
            static_cast<unsigned long>(client_viewport_.Y),
            static_cast<unsigned long>(client_viewport_.Width),
            static_cast<unsigned long>(client_viewport_.Height),
            static_cast<double>(client_viewport_.MinZ),
            static_cast<double>(client_viewport_.MaxZ));
    }
    fprintf(debug_log_, "\n");
    if (debug_pair_ && debug_run_ < kDebugImages) {
        debug_pair_fan(d, first);
    }
}

// `debug hazespots`: how the client's haze calls of a frame sit together. A spot is an element matrix and shift: two
// calls at one spot copy the same part of the frame and draw the same fan. Per frame every spot's calls are counted,
// and each repeat call at a spot is sorted by what came since the previous call there: nothing, another draw onto the
// frame, or a haze call at another spot. Totals: [0] calls, [1] calls alone at their spot that frame, [2] calls at
// spots with 2 to 9, [3] with 10 to 149, [4] with 150 or more, [5] the most at one spot, [6] repeats straight after the
// previous call there, [7] repeats after another draw onto the frame, [8] repeats after a haze call at another spot,
// [9] calls dropped (table full).
// sx, sy: where the fan's centre and four corners land on the target, 0 to 1 across and down (the effects layer's
// target is smaller than the frame)
struct DebugSpot {
    float key[17];
    unsigned calls, straight, drawn, other, last;
    float screen_x[5], screen_y[5];
};
DebugSpot debug_spots_[512];
int debug_spot_count_ = 0;
unsigned debug_call_sequence_ = 0, debug_between_ = 0, debug_spot_total_[10] = {};
void debug_spot_call(void* elem) {
    HazeInputs in;
    if (!haze_inputs(elem, in, true)) {
        return;
    }
    float key[17];
    std::memcpy(key, in.matrix, 64);
    key[16] = in.shift;
    ++debug_call_sequence_;
    int i = 0;
    while (i < debug_spot_count_ && std::memcmp(debug_spots_[i].key, key, sizeof(key))) {
        ++i;
    }
    if (i == debug_spot_count_) {
        if (debug_spot_count_ == 512) {
            ++debug_spot_total_[9];
            debug_between_ = 0;
            return;
        }
        debug_spots_[i] = {};
        std::memcpy(debug_spots_[i].key, key, sizeof(key));
        ++debug_spot_count_;
        // the fan's world matrix, as the client's function builds it
        float world[16], view[16], proj[16], wv[16], m[16];
        D3DVIEWPORT8 vp;
        std::memcpy(world, in.matrix, 64);
        world[12] += in.shift;
        world[13] += in.shift;
        haze_view_now(device_, vp, view, proj);
        skin_matrix_multiply(world, view, wv);
        skin_matrix_multiply(wv, proj, m);
        static const float pts[5][2] = { { 0, 0 }, { -1, 0 }, { 0, -1 }, { 1, 0 }, { 0, 1 } };
        for (int k = 0; k < 5; ++k) {
            const float cx =
                pts[k][0] * m[0] + pts[k][1] * m[4] + m[12], cy =
                    pts[k][0] * m[1] + pts[k][1] * m[5] + m[13], cw = pts[k][0] * m[3] + pts[k][1] * m[7] + m[15];
            debug_spots_[i].screen_x[k] = cw > 1e-6f ? (1.0f + cx / cw) * 0.5f : -1e9f;
            debug_spots_[i].screen_y[k] = cw > 1e-6f ? (1.0f - cy / cw) * 0.5f : -1e9f;
        }
    } else if (debug_between_) {
        ++debug_spots_[i].drawn;
    } else if (debug_spots_[i].last == debug_call_sequence_ - 1) {
        ++debug_spots_[i].straight;
    } else {
        ++debug_spots_[i].other;
    }
    ++debug_spots_[i].calls;
    debug_spots_[i].last = debug_call_sequence_;
    debug_between_ = 0;
}

// `debug hazecost [N]`: the processor time of the client's haze calls, per frame, on frames at full strength (N or more
// haze calls, or capture quads when the hook is off; 800 unless given) beside frames with no haze at all. A call's time
// runs from the hook's entry to its return (for a call that runs in the client: the client's function and every device
// call it makes); the pass's own draws are timed apart and taken out of the call they fall in.
int debug_haze_mode_ = 0;  // which of the two the hook feeds: 1 hazespots, 2 hazecost (each command switches to itself)
unsigned debug_cost_min_ = 800;
bool debug_in_call_ = false;
unsigned long long debug_call_start_ = 0, debug_call_pass_ = 0, debug_pass_start_ = 0;
// this frame
unsigned long long debug_frame_skip_cycles_ = 0, debug_frame_run_cycles_ = 0, debug_frame_pass_cycles_ = 0;
unsigned debug_frame_skip_count_ = 0, debug_frame_run_count_ = 0;
// The frames with a haze since the last `debug frames`, broken down (cycle counters under `//lagbgone cpu on`): the
// frame's length; the time inside all of our hooks, and of that inside the driver's draw and state calls and inside the
// real Present; the time in the client's haze calls that ran and in the ones the hook skipped; the pass's own draws;
// the counts. Kept: the sums over all such frames, and the one slowest frame.
// part: the engine's own timed steps in that frame (the probe flush, the zone record and flush, the probe read)
// top: the six hooks (trace ids) with the most time in the slowest frame
struct DebugBreakdown {
    double ms, hooks, driver, present, run_ms, skip_ms, pass_ms;
    double run_count, skip_count, quads, taken, left;
    unsigned at;
    // the haze frame's initializer in debug_present gives only the members above: these start at zero there and are set
    // on the copy kept as the slowest frame
    int top_id[6] = {};
    double top_ms[6] = {};
    double part[4] = {};
    double parts = 0, part_triangles = 0, part_boxed = 0, part_area = 0;
};
unsigned long long debug_hook_previous_[256] = {}, debug_step_previous_[4] = {};
// dbg_all_*: the slowest frame of every frame since the last `debug frames` (haze or not), when it came and whether a
// haze was drawn in it
DebugBreakdown debug_breakdown_sum_ = {}, debug_breakdown_max_ = {}, debug_all_max_ = {};
double debug_all_slowest_at_seconds_ = 0, debug_all_clock_ = 0;
int debug_all_haze_ = 0;
unsigned debug_all_frame_ = 0, debug_all_count_ = 0;
unsigned debug_breakdown_count_ = 0, debug_breakdown_runs_previous_[2] = {};
unsigned long long debug_last_frame_costs_[6] = {};
// [0] frames with no haze, [1] frames at full strength
struct DebugCost {
    unsigned frames;
    double seconds;
    unsigned long long skip_cycles, run_cycles, pass_cycles, skip_count, run_count;
} debug_cost_[2] = {};
unsigned long long debug_time_stamp_counter_last_ = 0, debug_time_stamp_counter_sum_ = 0;
double debug_time_stamp_counter_seconds_ = 0;
// `debug hazekinds`: what the pieces that call the client's haze function are, read from the pieces themselves. Per
// frame every distinct piece (its address) and its calls are counted; a piece's class is told by its own name record
// (its table's first slot returns {name, object size, base}) and its size word +0x176. `alpha checks` counts the pieces
// whose draw color alpha is NOT what color +0xf8 with the factor +0x138 x +0x134 gives (a mode word can replace it; a
// large count would mean wrong offsets).
struct DebugPiece {
    void* element;
    unsigned calls;
};
DebugPiece debug_pieces_[4096];
int debug_piece_count_ = 0;
struct DebugKind {
    void* table;
    char name[24];
    unsigned size, pieces, calls, least, most;
} debug_kinds_[4] = {};
int debug_kind_count_ = 0;
struct DebugKindTotals {
    unsigned frames, most_calls, most_pieces, count_low, count_high, flags, alpha_low, alpha_high, alpha_off, modes[6],
        status[6], colors[6];
    int mode_count, status_count, colour_count;
    float shift_low, shift_high, element_0x128_low, element_0x128_high, element_0x134_low, element_0x134_high,
        element_0x138_low, element_0x138_high, element_0xe0_range[3][2], scale[3][2];
} debug_kind_totals_;
void debug_kind_totals_reset() {
    std::memset(&debug_kind_totals_, 0, sizeof(debug_kind_totals_));
    debug_kind_totals_.count_low = 0xffffffff;
    debug_kind_totals_.alpha_low = 255;
    debug_kind_totals_.shift_low =
        debug_kind_totals_.element_0x128_low =
            debug_kind_totals_.element_0x134_low = debug_kind_totals_.element_0x138_low = 1e30f;
    debug_kind_totals_.shift_high =
        debug_kind_totals_.element_0x128_high =
            debug_kind_totals_.element_0x134_high = debug_kind_totals_.element_0x138_high = -1e30f;
    for (DebugKind& k : debug_kinds_) {
        k.pieces = k.calls = k.most = 0, k.least = 0xffffffff;
    }
    for (int i = 0; i < 3; ++i) {
        debug_kind_totals_.element_0xe0_range[i][0] = debug_kind_totals_.scale[i][0] = 1e30f;
        debug_kind_totals_.element_0xe0_range[i][1] = debug_kind_totals_.scale[i][1] = -1e30f;
    }
}
void debug_set_add(unsigned* set, int& n, unsigned v) {
    for (int i = 0; i < n; ++i) {
        if (set[i] == v) {
            return;
        }
    }
    if (n < 6) {
        set[n++] = v;
    }
}
void debug_kind_call(void* elem) {
    int i = 0;
    while (i < debug_piece_count_ && debug_pieces_[i].element != elem) {
        ++i;
    }
    if (i < debug_piece_count_) {
        ++debug_pieces_[i].calls;
        return;
    }
    if (debug_piece_count_ == 4096) {
        return;
    }
    debug_pieces_[debug_piece_count_++] = { elem, 1 };
    const std::uint8_t* e = static_cast<const std::uint8_t*>(elem);
    void** table = *static_cast<void***>(elem);
    int k = 0;
    while (k < debug_kind_count_ && debug_kinds_[k].table != table) {
        ++k;
    }
    if (k == debug_kind_count_ && debug_kind_count_ < 4) {
        DebugKind& n = debug_kinds_[debug_kind_count_++];
        n = {};
        n.table = table;
        n.least = 0xffffffff;
        typedef void* (__attribute__((thiscall))* NameFn)(void*);
        const void* const* rec = static_cast<const void* const*>(reinterpret_cast<NameFn>(table[0])(elem));
        const char* nm = rec ? static_cast<const char*>(rec[0]) : nullptr;
        if (nm) {
            std::strncpy(n.name, nm, 23);
            n.name[23] = 0;
        }
        std::uint16_t sz;
        std::memcpy(&sz, e + 0x176, 2);
        n.size = sz;
    }
    DebugKindTotals& t = debug_kind_totals_;
    float f;
    std::uint32_t u;
    std::uint16_t w;
    std::int16_t c;
    std::memcpy(&f, e + 0x194, 4);
    t.shift_low = std::min(t.shift_low, f);
    t.shift_high = std::max(t.shift_high, f);
    std::memcpy(&f, e + 0x128, 4);
    t.element_0x128_low = std::min(t.element_0x128_low, f);
    t.element_0x128_high = std::max(t.element_0x128_high, f);
    float f134, f138;
    std::memcpy(&f134, e + 0x134, 4);
    std::memcpy(&f138, e + 0x138, 4);
    t.element_0x134_low = std::min(t.element_0x134_low, f134);
    t.element_0x134_high = std::max(t.element_0x134_high, f134);
    t.element_0x138_low = std::min(t.element_0x138_low, f138);
    t.element_0x138_high = std::max(t.element_0x138_high, f138);
    // +0xe0: the three rotation angles; +0xec: the three scales
    for (int i = 0; i < 3; ++i) {
        std::memcpy(&f, e + 0xe0 + 4 * i, 4);
        t.element_0xe0_range[i][0] = std::min(t.element_0xe0_range[i][0], f);
        t.element_0xe0_range[i][1] = std::max(t.element_0xe0_range[i][1], f);
        std::memcpy(&f, e + 0xec + 4 * i, 4);
        t.scale[i][0] = std::min(t.scale[i][0], f);
        t.scale[i][1] = std::max(t.scale[i][1], f);
    }
    std::memcpy(&w, e + 0x16c, 2);
    debug_set_add(t.modes, t.mode_count, w);
    std::memcpy(&u, e + 0x10c, 4);
    debug_set_add(t.status, t.status_count, u);
    std::uint32_t color;
    std::memcpy(&color, e + 0xf8, 4);
    debug_set_add(t.colors, t.colour_count, color & 0xffffff);
    const std::uint32_t drawn = *haze_client_.color, a = drawn >> 24;
    t.alpha_low = std::min(t.alpha_low, a);
    t.alpha_high = std::max(t.alpha_high, a);
    const float factor = f138 * f134;
    const unsigned want = factor < 1.0f ? static_cast<unsigned>(static_cast<float>(color >> 24) * factor) : color >> 24;
    if (want + 1 < a || a + 1 < want) {
        ++t.alpha_off;
    }
    if (k < 4 && debug_kinds_[k].size == 0x1e0) {
        std::memcpy(&c, e + 0x1dc, 2);
        t.count_low = std::min(t.count_low, static_cast<unsigned>(c));
        t.count_high = std::max(t.count_high, static_cast<unsigned>(c));
        t.flags |= e[0x1de];
    }
}
void debug_kinds_frame() {
    if (!debug_piece_count_) {
        return;
    }
    DebugKindTotals& t = debug_kind_totals_;
    ++t.frames;
    unsigned calls = 0;
    for (int i = 0; i < debug_piece_count_; ++i) {
        const unsigned c = debug_pieces_[i].calls;
        calls += c;
        void** table = *static_cast<void***>(debug_pieces_[i].element);
        for (int k = 0; k < debug_kind_count_; ++k) {
            if (debug_kinds_[k].table == table) {
                ++debug_kinds_[k].pieces;
                debug_kinds_[k].calls += c;
                debug_kinds_[k].least = std::min(debug_kinds_[k].least, c);
                debug_kinds_[k].most = std::max(debug_kinds_[k].most, c);
            }
        }
    }
    t.most_calls = std::max(t.most_calls, calls);
    t.most_pieces = std::max(t.most_pieces, static_cast<unsigned>(debug_piece_count_));
    debug_piece_count_ = 0;
}
// With `debug hazecost`: the time between one haze call's return and the next one's entry, in three bins: the next call
// is the same piece's (the repeat loop), another piece's with no other draw onto the frame in between (the previous
// piece's state reset, the queue's step and the next piece's color and device setup), or anything else.
unsigned long long debug_gap_end_ = 0, debug_gap_cycles_[3] = {};
unsigned debug_gap_count_[3] = {};
void* debug_gap_element_ = nullptr;
void* debug_call_element_ = nullptr;
// The same three bins for one frame (f: the frame being drawn, l: the frame that has just ended), and those of the
// slowest haze frame since the last `debug frames`, which `debug pieces` prints with that frame's haze calls.
unsigned long long debug_frame_gap_cycles_[3] = {}, debug_last_frame_gap_cycles_[3] = {};
unsigned debug_frame_gap_count_[3] = {}, debug_last_frame_gap_count_[3] = {};
double debug_breakdown_gap_ms_[3] = {};
unsigned debug_breakdown_gap_count_[3] = {};
// `debug hazeverify`: the fan the hook would have added for a step it was about to skip, kept until the client's own
// fan for that step has gone into the batch (the batch's last fan).
// equal, different, no fan came
bool debug_verify_ = false, debug_verify_wait_ = false;
unsigned debug_verify_count_[3] = {};
CaptureFanVertex debug_verify_fan_[12];
bool debug_haze_verify(unsigned char alpha) {
    if (!debug_verify_) {
        return false;
    }
    if (debug_verify_wait_) {
        ++debug_verify_count_[2];
    }
    haze_fan_again(debug_verify_fan_, alpha);
    debug_verify_wait_ = true;
    return true;
}
void debug_haze_fan_added() {
    if (!debug_verify_wait_) {
        return;
    }
    debug_verify_wait_ = false;
    ++debug_verify_count_[
        capture_batch_.count()
            && !std::memcmp(
                debug_verify_fan_, capture_batch_[capture_batch_.count() - 1].vertices, sizeof(debug_verify_fan_)
            ) ? 0 : 1];
}
void debug_haze_made() {
    ++debug_made_count_;
    debug_made_now_ = true;
}
void debug_haze_call(void* elem) {
    if (debug_gap_end_) {
        const int bin = elem == debug_gap_element_ ? 0 : !debug_between_ ? 1 : 2;
        const unsigned long long gap = __rdtsc() - debug_gap_end_;
        debug_gap_cycles_[bin] += gap;
        ++debug_gap_count_[bin];
        debug_frame_gap_cycles_[bin] += gap;
        ++debug_frame_gap_count_[bin];
    }
    debug_call_element_ = elem;
    if (debug_haze_mode_ == 1) {
        debug_spot_call(elem);
    }
    if (debug_haze_mode_ == 3) {
        debug_kind_call(elem);
    }
    debug_in_call_ = true;
    debug_call_pass_ = 0;
    debug_call_start_ = __rdtsc();
}
void debug_haze_call_end(bool skipped) {
    const unsigned long long c = __rdtsc() - debug_call_start_ - debug_call_pass_;
    debug_in_call_ = false;
    if (skipped) {
        debug_frame_skip_cycles_ += c;
        ++debug_frame_skip_count_;
    } else {
        debug_frame_run_cycles_ += c;
        ++debug_frame_run_count_;
    }
    debug_between_ = 0;  // the call's own fan is not "another draw"
    debug_gap_element_ = debug_call_element_;
    debug_gap_end_ = __rdtsc();
}
void debug_pass_time(bool begin) {
    if (begin) {
        debug_pass_start_ = __rdtsc();
        return;
    }
    const unsigned long long c = __rdtsc() - debug_pass_start_;
    debug_frame_pass_cycles_ += c;
    if (debug_in_call_) {
        debug_call_pass_ += c;
    }
}
void debug_cost_frame(double secs, bool timed) {
    const unsigned long long now = __rdtsc();
    if (timed) {
        debug_time_stamp_counter_sum_ += now - debug_time_stamp_counter_last_;
        debug_time_stamp_counter_seconds_ += secs;
    }
    debug_time_stamp_counter_last_ = now;
    const unsigned calls = debug_frame_skip_count_ + debug_frame_run_count_;
    const int b = (
        calls >= debug_cost_min_ || debug_frame_quads_ >= debug_cost_min_
    ) ? 1 : (!calls && !debug_frame_quads_) ? 0 : -1;
    if (b >= 0 && timed) {
        DebugCost& k = debug_cost_[b];
        ++k.frames;
        k.seconds += secs;
        k.skip_cycles += debug_frame_skip_cycles_;
        k.run_cycles += debug_frame_run_cycles_;
        k.pass_cycles += debug_frame_pass_cycles_;
        k.skip_count += debug_frame_skip_count_;
        k.run_count += debug_frame_run_count_;
    }
    // the frame that has just ended, for debug_present's breakdown
    debug_last_frame_costs_[0] = debug_frame_skip_cycles_;
    debug_last_frame_costs_[1] = debug_frame_run_cycles_;
    debug_last_frame_costs_[2] = debug_frame_pass_cycles_;
    debug_last_frame_costs_[3] = debug_frame_skip_count_;
    debug_last_frame_costs_[4] = debug_frame_run_count_;
    debug_last_frame_costs_[5] = debug_frame_quads_;
    // no gap across a frame's end
    debug_frame_skip_cycles_ = debug_frame_run_cycles_ = debug_frame_pass_cycles_ = 0;
    debug_frame_skip_count_ = debug_frame_run_count_ = debug_frame_quads_ = 0;
    debug_gap_end_ = 0;
    for (int k = 0; k < 3; ++k) {
        debug_last_frame_gap_cycles_[k] = debug_frame_gap_cycles_[k];
        debug_last_frame_gap_count_[k] = debug_frame_gap_count_[k];
        debug_frame_gap_cycles_[k] = 0;
        debug_frame_gap_count_[k] = 0;
    }
}
// `debug hazelog`: per second of the clock, the haze calls alone at their spot and the ones sharing a spot, and the
// most on one spot, written to C:\lagb_haze\hazelog.txt.
struct DebugSecond {
    unsigned hour, minute, second, alone, shared, most;
} debug_seconds_[600];
int debug_second_count_ = 0;
// with `debug grab N`: the grabbed frame's spots, one a line (calls, then the five points' x y as fractions of the
// target), to C:\lagb_haze\spots.txt
void debug_spots_write() {
    FILE* f = fopen("C:/lagb_haze/spots.txt", "w");
    if (!f) {
        return;
    }
    for (int i = 0; i < debug_spot_count_; ++i) {
        const DebugSpot& p = debug_spots_[i];
        fprintf(f, "%u", p.calls);
        for (int k = 0; k < 5; ++k) {
            fprintf(f, " %.5f %.5f", p.screen_x[k], p.screen_y[k]);
        }
        fprintf(f, "\n");
    }
    fclose(f);
}
void debug_spots_frame() {
    unsigned alone = 0, shared = 0, most = 0;
    for (int i = 0; i < debug_spot_count_; ++i) {
        const unsigned c = debug_spots_[i].calls;
        if (c == 1) {
            ++alone;
        } else {
            shared += c;
        }
        if (c > most) {
            most = c;
        }
    }
    if (alone || shared) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        DebugSecond* e = debug_second_count_ ? &debug_seconds_[debug_second_count_ - 1] : nullptr;
        if (!e || e->hour != t.wHour || e->minute != t.wMinute || e->second != t.wSecond) {
            e = debug_second_count_ < 600 ? &debug_seconds_[debug_second_count_++] : nullptr;
            if (e) {
                *e = { t.wHour, t.wMinute, t.wSecond, 0, 0, 0 };
            }
        }
        if (e) {
            e->alone += alone;
            e->shared += shared;
            if (most > e->most) {
                e->most = most;
            }
        }
    }
    for (int i = 0; i < debug_spot_count_; ++i) {
        const DebugSpot& p = debug_spots_[i];
        debug_spot_total_[0] += p.calls;
        debug_spot_total_[p.calls == 1 ? 1 : p.calls < 10 ? 2 : p.calls < 150 ? 3 : 4] += p.calls;
        if (p.calls > debug_spot_total_[5]) {
            debug_spot_total_[5] = p.calls;
        }
        debug_spot_total_[6] += p.straight;
        debug_spot_total_[7] += p.drawn;
        debug_spot_total_[8] += p.other;
    }
    debug_spot_count_ = 0;
    debug_call_sequence_ = 0;
    debug_between_ = 0;
}

void debug_frame_draw(IDirect3DDevice8* d) {
    if (layer_client_target() == capture_frame_target_ && !layer_internal_ && !probe_pass_drawing_) {
        ++debug_between_;
    }
    if (!debug_run_open_) {
        return;
    }
    // the run's own fan
    if (debug_fan_draw_) {
        debug_fan_draw_ = false;
        return;
    }
    // anything else on the frame ends the run
    if (layer_client_target() == capture_frame_target_ && !layer_internal_ && !probe_pass_drawing_) {
        debug_close(d);
        DWORD rs[16], tss0[16];
        D3DSURFACE_DESC td = {};
        IDirect3DBaseTexture8* tx = cache_.texture_known[0] ? cache_.textures[0] : nullptr;
        for (int i = 0; i < 16; ++i) {
            rs[i] = render_state_now(d, kCaptureRenderStates[i]);
        }
        for (int i = 0; i < 16; ++i) {
            tss0[i] = capture_stage_state_now(d, 0, kCaptureStage0States[i]);
        }
        if (tx && tx->GetType() == D3DRTYPE_TEXTURE) {
            static_cast<IDirect3DTexture8*>(tx)->GetLevelDesc(0, &td);
        }
        fprintf(
            debug_log_,
            "other vs %lx texture %ux%u format %u%s",
            static_cast<unsigned long>(cache_.vertex_shader_known ? cache_.vertex_shader : 0),
            td.Width,
            td.Height,
            static_cast<unsigned>(td.Format),
            tx == capture_texture_ ? " (the capture)" : tx == capture_frame_texture_ ? " (the frame)" : "");
        debug_words("rs", rs, 16);
        debug_words("tss0", tss0, 16);
        fprintf(debug_log_, "\n");
    }
}

void debug_sites_remove() {
    debug_receive_set(false);
    for (int i = 0; i < debug_site_entries_; ++i) {
        write_code(debug_site_[i].at, reinterpret_cast<const std::uint8_t*>(&debug_site_[i].original_relative), 4);
    }
    debug_site_entries_ = 0;
    debug_site_foreign_count_ = 0;
}
void debug_entry_in(void* ret) {
    debug_hook_entered();
    if (!debug_gap_on_ || GetCurrentThreadId() != lagb_render_tid) {
        return;
    }
    const int depth = debug_mark_depth_++;
    if (depth < 8) {
        debug_mark_open_[depth] = -1;
    }
    if (debug_gap_sequence_ != 2 || lagb_in_hook != 0 || debug_mark_count_ >= 48) {
        return;
    }
    if (depth < 8) {
        debug_mark_open_[depth] = debug_mark_count_;
    }
    debug_mark_[debug_mark_count_++] = {
        __rdtsc() - debug_gap_out_, 0, static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(ret)), depth
    };
}
void debug_entry_out() {
    if (!debug_gap_on_ || GetCurrentThreadId() != lagb_render_tid || debug_mark_depth_ <= 0) {
        return;
    }
    const int depth = --debug_mark_depth_;
    if (
        depth < 8
            && debug_mark_open_[depth] >= 0
            && debug_mark_open_[depth] < debug_mark_count_
            && debug_gap_sequence_ == 2) {
        debug_mark_[debug_mark_open_[depth]].out = __rdtsc() - debug_gap_out_;
    }
}
void debug_hook_in(void* ret, void* frame) {
    debug_hook_entered();
    if (!debug_gap_on_ || lagb_in_hook != 1 || !debug_gap_out_ || GetCurrentThreadId() != lagb_render_tid) {
        return;
    }
    const unsigned long long g = __rdtsc() - debug_gap_out_;
    ++debug_gap_sequence_;
    if (debug_gap_sequence_ <= 6) {
        debug_first_return_addresses_[debug_gap_sequence_ - 1] = static_cast<unsigned>(
            reinterpret_cast<std::uintptr_t>(ret));
    }
    if (debug_gap_sequence_ == 2) {
        debug_chain_scan(frame, debug_chain_[0]);
        debug_mark_count_ = 0;
    }
    if (debug_gap_sequence_ == 3 && debug_time_stamp_counter_seconds_ > 0) {
        const double ms = static_cast<double>(g) / (
            static_cast<double>(debug_time_stamp_counter_sum_) / debug_time_stamp_counter_seconds_) * 1e3;
        if (ms > 0.4 && debug_stretch_count_ < 256) {
            FILETIME ft;
            GetSystemTimeAsFileTime(&ft);
            debug_stretch_[debug_stretch_count_++] = {
                (static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime, static_cast<float>(ms)
            };
        }
        if (ms > 0.4 && g > debug_mark_slow_gap_) {
            debug_mark_slow_gap_ = g;
            debug_mark_slow_count_ = debug_mark_count_;
            std::memcpy(debug_mark_slow_, debug_mark_, sizeof(debug_mark_));
            debug_site_slow_count_ = debug_site_hit_count_;
            std::memcpy(debug_site_slow_, debug_site_hit_, sizeof(debug_site_hit_));
            std::memcpy(debug_site_count_slow_, debug_site_count_, sizeof(debug_site_count_));
            debug_site_slow_gap_out_ = debug_gap_out_;
        }
    }
    if (debug_gap_sequence_ == 3) {
        debug_chain_scan(frame, debug_chain_[1]);
        if (
            debug_time_stamp_counter_seconds_ > 0
                && static_cast<double>(g) / (
                    static_cast<double>(debug_time_stamp_counter_sum_) / debug_time_stamp_counter_seconds_) > 0.004) {
            std::memcpy(debug_chain_slow_, debug_chain_, sizeof(debug_chain_));
            debug_chain_have_ = true;
        }
    }
    if (g > debug_gap_max_) {
        debug_gap_max_ = g;
        debug_gap_before_ = debug_gap_last_id_;
        debug_gap_pending_ = true;
        debug_gap_at_ = debug_gap_sequence_;
    }
}
void debug_hook_out(unsigned short id) {
    if (lagb_in_hook == 1) {
        const int ix = debug_call_index(id);
        if (ix >= 0) {
            ++debug_pending_.calls[ix];
            debug_call_frame_.calls[ix] += 1;
        }
    }
    if (!debug_gap_on_ || lagb_in_hook != 1 || GetCurrentThreadId() != lagb_render_tid) {
        return;
    }
    if (debug_gap_pending_) {
        debug_gap_after_ = id;
        debug_gap_pending_ = false;
    }
    if (debug_gap_sequence_ >= 1 && debug_gap_sequence_ <= 6) {
        debug_first_id_[debug_gap_sequence_ - 1] = id;
    }
    // the stretch to the third call begins
    if (debug_gap_sequence_ == 2) {
        debug_site_hit_count_ = 0;
        std::memset(debug_site_count_, 0, sizeof(debug_site_count_));
    }
    debug_gap_last_id_ = id;
    debug_gap_out_ = __rdtsc();
}
