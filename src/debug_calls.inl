// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// the effects layer's counts (layer.h describes them; the layer's parts write them in a debug build only), read by name
extern "C" {
unsigned int lagb_fx3[2] = {};
unsigned int lagb_fx3b[3] = {};
}

namespace {
// this frame's particle draws (effect site, the layer's blend test, vertex format 0x152): count, triangles, how many
// the layer boxed, the boxes' summed area in screens; `debug particles off` leaves the draws out
bool debug_particle_drop_ = false;
unsigned debug_particle_draws_ = 0, debug_particle_triangles_ = 0, debug_particle_boxed_ = 0;
double debug_particle_area_ = 0;
// ---- the client's state calls: how many a frame, how many set the value already held, how many belong to particle
// draws ---- A state call belongs to the draw that follows it: at each draw the calls made since the previous draw are
// set aside, and when the draw turns out to be a particle draw they are added to the frame's particle share. (The three
// reset calls the client makes after a sprite land on the next draw: right within a run of sprites, off by three at its
// end.)
enum { kDebugCallCount = 10, kDebugPendingRenderStates = 96 };
const unsigned char kDebugCallIds[kDebugCallCount] = { 37, 42, 44, 46, 50, 54, 61, 63, 76, 83 };
const char* const kDebugCallName[kDebugCallCount] = {
    "SetTransform", "SetMaterial", "SetLight", "LightEnable", "SetRenderState", "ApplyStateBlock", "SetTexture",
    "SetTextureStageState", "SetVertexShader", "SetStreamSource"
};
int debug_call_index(unsigned short id) {
    for (int i = 0; i < kDebugCallCount; ++i) {
        if (kDebugCallIds[i] == id) {
            return i;
        }
    }
    return -1;
}
struct DebugPending {
    unsigned calls[kDebugCallCount], repeats[kDebugCallCount];
    double ms[kDebugCallCount];
    unsigned short render_states[kDebugPendingRenderStates];
    unsigned char render_state_same[kDebugPendingRenderStates];
    unsigned render_state_count, render_states_lost;
};
// the frame's calls by kind (count, repeats, time in our hooks); the particle share of each; the particle share of
// SetRenderState by state
struct DebugCallFrame {
    double calls[kDebugCallCount], repeats[kDebugCallCount], ms[kDebugCallCount], pending_calls[kDebugCallCount],
        pending_repeats[kDebugCallCount], pending_ms[kDebugCallCount], render_state_calls[256], render_state_repeats[256
        ];
    // sprite lists and their runs of equal texture and blend; saved state tables known / not known to the engine; the
    // driver's own time for state calls, ApplyStateBlock, the record refresh after an unknown table, DrawPrimitive
    double render_states_lost, cuts, trim_why[14], trim_quads, trim_area, trim_gone, layer_draws, layer_paints,
        paint_switch, paint_draw, paint_copy, box, triangles, triangles_behind, magnification_bins[6], box_trim,
        list_triangles, list_alpha_zero, list_trim, list_draws, strip_draws, box_unread, box_alpha_zero, box_nothing,
        box_alpha_from_texture, box_additive, lists, runs, state_blocks_known, state_blocks_unknown, original_ms,
        original_calls, apply_state_block_ms, refresh_ms, refresh_calls, draw_primitive_ms, draw_primitive_calls,
        trim_draws, probe_tests;
};
DebugPending debug_pending_ = {}, debug_pending_draw_ = {};
unsigned long long debug_pending_cycles_[kDebugCallCount] =
    {}, debug_call_frame_cycles_[kDebugCallCount] = {}, debug_call_frame_cpu_[6] = {};
DebugCallFrame debug_call_frame_ = {}, debug_call_frame_max_ = {}, debug_call_frame_sum_ = {};
unsigned debug_call_frame_frames_ = 0;
unsigned debug_draw_sequence_ = 0, debug_sprite_sequence_ = 0;
IDirect3DBaseTexture8* debug_sprite_texture_ = nullptr;
DWORD debug_sprite_key_[5] = {};
// scale: `debug alphacut scale S`, a measurement: each particle draw is shrunk by S about its own origin (its pixels by
// S * S)
bool debug_drop_repeated_state_calls_ = false, debug_cut_off_ = true;
DWORD debug_cut_alpharef_ = 0, debug_cut_alphafunc_ = 0;
float debug_cut_scale_ = 0;
bool debug_cut_scaled_ = false, debug_cut_zfunc_never_ = false;
// `debug alt alphacut|particles|off`: a paired measurement inside one cast. Frames alternate: on the even ones the
// thing is on (alpha cut on, particles drawn), on the odd ones off (the client's alpha test, particle draws left out);
// the wait for the card and the frame time are summed for each side over the haze frames.
int debug_alternate_ = 0, debug_alternate_parity_ = 0;
double debug_alternate_wait_[2] = {}, debug_alternate_ms_[2] = {}, debug_alternate_max_[2] = {};
unsigned debug_alternate_frames_[2] = {};
// the frame's totals from the running counters (the particle share was added draw by draw)
void debug_calls_frame(double hz) {
    static const int kCpu[6] = {
        kDebugCpuStateSetOriginals,
        kDebugCpuStateSetCalls,
        kDebugCpuApplyStateBlockOriginal,
        kDebugCpuRecordRefresh,
        kDebugCpuRecordRefreshCalls,
        kDebugCpuDrawPrimitiveOriginals
    };
    {
        static unsigned prev[5] = {};
        const unsigned now[5] = {
            lagb_fx3[kLayerCountDraws],
            lagb_fx3[kLayerCountPaints],
            lagb_fx3b[kLayerEarlyPaints],
            lagb_fx3b[kLayerPaintsBeforeBlendedDraw],
            lagb_fx3b[kLayerCopyRectsPaints]
        };
        debug_call_frame_.layer_draws = now[0] - prev[0];
        debug_call_frame_.layer_paints = now[1] - prev[1];
        debug_call_frame_.paint_switch = now[2] - prev[2];
        debug_call_frame_.paint_draw = now[3] - prev[3];
        debug_call_frame_.paint_copy = now[4] - prev[4];
        std::memcpy(prev, now, sizeof(prev));
    }
    for (int i = 0; i < kDebugCallCount; ++i) {
        const unsigned long long c = lagb_hook_cyc[kDebugCallIds[i]];
        debug_call_frame_.ms[i] = hz > 0 ? static_cast<double>(c - debug_call_frame_cycles_[i]) / hz * 1e3 : 0.0;
        debug_call_frame_cycles_[i] = c;
    }
    double v[6];
    for (int i = 0; i < 6; ++i) {
        v[i] = static_cast<double>(lagb_cpu[kCpu[i]] - debug_call_frame_cpu_[i]);
        debug_call_frame_cpu_[i] = lagb_cpu[kCpu[i]];
    }
    const double k = hz > 0 ? 1e3 / hz : 0.0;
    debug_call_frame_.original_ms = v[0] * k;
    debug_call_frame_.original_calls = v[1];
    debug_call_frame_.apply_state_block_ms = v[2] * k;
    debug_call_frame_.refresh_ms = v[3] * k;
    debug_call_frame_.refresh_calls = v[4];
    debug_call_frame_.draw_primitive_ms = v[5] * k;
}
void debug_calls_add(DebugCallFrame& t, const DebugCallFrame& f) {
    const double* a = reinterpret_cast<const double*>(&f);
    double* b = reinterpret_cast<double*>(&t);
    for (size_t i = 0; i < sizeof(DebugCallFrame) / sizeof(double); ++i) {
        b[i] += a[i];
    }
}
}
void debug_draw_mark() {
    // a draw the engine makes itself inside another hook is not the client's
    if (lagb_in_hook != 1) {
        return;
    }
    // `debug releases`: a draw with stage 0 as a ring of the glow left it
    debug_glow_watch_draw();
    ++debug_draw_sequence_;
    debug_pending_draw_ = debug_pending_;
    // cycles here; scaled at the frame's end
    for (int i = 0; i < kDebugCallCount; ++i) {
        const unsigned long long c = lagb_hook_cyc[kDebugCallIds[i]];
        debug_pending_draw_.ms[i] = static_cast<double>(c - debug_pending_cycles_[i]);
        debug_pending_cycles_[i] = c;
    }
    std::memset(&debug_pending_, 0, sizeof(debug_pending_));
}
bool debug_repeat(unsigned short id, unsigned key, bool same) {
    if (lagb_in_hook != 1) {
        return false;
    }
    const int ix = debug_call_index(id);
    if (ix < 0) {
        return false;
    }
    if (same) {
        ++debug_pending_.repeats[ix];
        debug_call_frame_.repeats[ix] += 1;
    }
    if (id == 50) {
        if (debug_pending_.render_state_count < kDebugPendingRenderStates) {
            debug_pending_.render_states[debug_pending_.render_state_count] = static_cast<unsigned short>(key);
            debug_pending_.render_state_same[debug_pending_.render_state_count++] = same ? 1 : 0;
        } else {
            ++debug_pending_.render_states_lost;
        }
    }
    return same && debug_drop_repeated_state_calls_ && (id == 50 || id == 63 || id == 37);
}
void debug_apply_state_block(bool known) {
    if (lagb_in_hook != 1) {
        return;
    }
    if (known) {
        debug_call_frame_.state_blocks_known += 1;
    } else {
        debug_call_frame_.state_blocks_unknown += 1;
    }
}
bool debug_alpha_cut_off() {
    return debug_cut_off_ || (debug_alternate_ == 1 && debug_alternate_parity_);
}
// The measurements on the client's own particle draws (`debug alphacut on [func F] [ref N] [scale S] [znever]`): the
// draw is made with another alpha test (default: reject alpha 0, which leaves the picture as it is), shrunk about its
// own origin, or with a depth test nothing passes. The client's values go back after the draw. (An alpha test gains
// nothing: the card has shaded the pixel by then; only pixels that are not covered at all cost nothing.)
bool debug_particle_test_on(IDirect3DDevice8* d) {
    if (
        debug_alpha_cut_off()
            || !layer_caller_is_effect()
            || !layer_takes_blend(d)
            || !render_state_now(d, 15)
            || render_state_now(d, 25) != D3DCMP_ALWAYS
            || render_state_now(d, 52)) {
        return false;
    }
    debug_call_frame_.cuts += 1;
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
        d, D3DRS_ALPHAFUNC, debug_cut_alphafunc_ ? debug_cut_alphafunc_ : static_cast<DWORD>(D3DCMP_GREATER));
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, D3DRS_ALPHAREF, debug_cut_alpharef_);
    if (debug_cut_scale_ > 0 && cache_.transform_known[256]) {
        float m[16];
        std::memcpy(m, cache_.transforms[256], 64);
        for (int i = 0; i < 12; ++i) {
            m[i] *= debug_cut_scale_;
        }
        LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(
            d, static_cast<D3DTRANSFORMSTATETYPE>(256), reinterpret_cast<const D3DMATRIX*>(m));
        debug_cut_scaled_ = true;
    }
    if (debug_cut_zfunc_never_) {
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, D3DRS_ZFUNC, D3DCMP_NEVER);
    }
    return true;
}
void debug_particle_test_off(IDirect3DDevice8* d) {
    if (debug_cut_scaled_) {
        LAGB_ORIGINAL(SetTransformFn, kDeviceSlotSetTransform)(
            d, static_cast<D3DTRANSFORMSTATETYPE>(256), reinterpret_cast<const D3DMATRIX*>(cache_.transforms[256]));
        debug_cut_scaled_ = false;
    }
    if (debug_cut_zfunc_never_) {
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, D3DRS_ZFUNC, render_state_now(d, 23));
    }
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, D3DRS_ALPHAFUNC, D3DCMP_ALWAYS);
    LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, D3DRS_ALPHAREF, render_state_now(d, 24));
}
