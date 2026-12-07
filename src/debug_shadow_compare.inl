// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- the shadow mask batcher's comparison (`shadowbatch compare on|off`): in one mask session a frame, the mask as
// the client's own switching fills it against the mask as the batcher's replay fills it, read back and compared ----
// The compared session is picked at its first switch into the mask (one a frame, a different one each frame). Its
// switches, clear, viewports and draws reach the device as they do with the batching off, and are recorded as the
// batcher records them. Where the batcher would replay (shadow_batch_replay: the decal's bind of the mask, a copy from
// or to it, the scene's end), the mask as the client drew it is copied (B), the recording is replayed onto the mask as
// the batcher replays it (A: the clear, the records, the client's state put back) and copied, and the two are compared;
// the mask then holds the replay's drawing. A session with a draw in the mask the recorder cannot take is left out
// (with the batching on, such a draw makes the session fall back to the client's own switching).
extern "C" {
// 1 on; 2 on with the replay leaving out each compared session's last record (`shadowbatch compare drop`: a test of
// the comparison itself, whose masks must then differ)
int lagb_shadow_compare = 0;
// [0] sessions compared, [1] pixels the replay covered (A), [2] pixels the client's drawing covered (B), [3] pixels
// both covered, [4] pixels one side covered and the other did not, [5] pixels both covered with a channel more than 2
// apart, [6] the largest channel difference of a pixel both covered, [7] sessions that could not be compared (a copy
// of the mask failed, or the frame ended inside the session), [8] sessions left out (a draw the recorder could not
// take, or no clear recorded), [9] sessions with any pixel different, [10] the worst session's pixels one side only,
// per million pixels both covered, [11] the worst session's colour mismatches per million pixels both covered, [12] the
// mask's width, [13] its height, [14] its format, [15] the sessions started in the frames the comparison ran.
// A covered pixel is one that is not the session's clear colour; the pixel counts stop at 0xf0000000.
unsigned int lagb_shadow_cmp[16] = {};
}

namespace {
// the positions of lagb_shadow_cmp
enum ShadowComparePosition {
    kShadowCompareSessions = 0,
    kShadowCompareCoveredA = 1,
    kShadowCompareCoveredB = 2,
    kShadowCompareCoveredBoth = 3,
    kShadowCompareOneSideOnly = 4,
    kShadowCompareColourMismatches = 5,
    kShadowCompareLargestDifference = 6,
    kShadowCompareFailures = 7,
    kShadowCompareLeftOut = 8,
    kShadowCompareSessionsDiffering = 9,
    kShadowCompareWorstOneSidePerMillion = 10,
    kShadowCompareWorstColourPerMillion = 11,
    kShadowCompareWidth = 12,
    kShadowCompareHeight = 13,
    kShadowCompareFormat = 14,
    kShadowCompareSessionsSeen = 15
};
constexpr unsigned int kShadowCompareCountCap = 0xf0000000u;
constexpr int kShadowCompareColourTolerance = 2;  // steps of 255, as the actor and zone comparisons
constexpr double kShadowComparePerMillion = 1000000.0;
// the session being compared: its calls reach the mask and are recorded
bool debug_shadow_compare_session_open_ = false;
bool debug_shadow_compare_left_out_ = false;  // it drew in the mask what the recorder could not take
bool debug_shadow_compare_done_this_frame_ = false;
// sessions started this frame, the one to compare
unsigned int debug_shadow_compare_seen_ = 0, debug_shadow_compare_pick_ = 0, debug_shadow_compare_total_last_ = 1;
// the mask read back, A (the replay) and B (the client's drawing), at the mask's size and format
IDirect3DSurface8* debug_shadow_compare_surfaces_[2] = { nullptr, nullptr };
UINT debug_shadow_compare_width_ = 0, debug_shadow_compare_height_ = 0;
D3DFORMAT debug_shadow_compare_format_ = D3DFMT_UNKNOWN;
inline void debug_shadow_compare_add(unsigned int position, unsigned int amount) {
    unsigned int& count = lagb_shadow_cmp[position];
    count = count < kShadowCompareCountCap - amount ? count + amount : kShadowCompareCountCap;
}
// the session's recording dropped unreplayed (the mask holds the client's own drawing of it)
void debug_shadow_compare_drop_recording() {
    shadow_batch_release_held();
    shadow_batch_records_.clear();
    shadow_batch_clear_pending_ = false;
    shadow_batch_state_.taken = false;
}
// the two copies at the mask's size and format; false when they cannot be had
bool debug_shadow_compare_copies_ready(IDirect3DDevice8* device) {
    D3DSURFACE_DESC description = {};
    if (!shadow_mask_client_surface_ || FAILED(shadow_mask_client_surface_->GetDesc(&description))) {
        return false;
    }
    if (description.Format != D3DFMT_A8R8G8B8 && description.Format != D3DFMT_X8R8G8B8) {
        return false;
    }
    if (
        debug_shadow_compare_surfaces_[0]
            && (
                debug_shadow_compare_width_ != description.Width
                    || debug_shadow_compare_height_ != description.Height
                    || debug_shadow_compare_format_ != description.Format)) {
        debug_shadow_compare_release();
    }
    for (int k = 0; k < 2; ++k) {
        if (
            !debug_shadow_compare_surfaces_[k]
                && FAILED(
                    device->CreateImageSurface(
                        description.Width, description.Height, description.Format, &debug_shadow_compare_surfaces_[k]))
        ) {
            debug_shadow_compare_surfaces_[k] = nullptr;
            debug_shadow_compare_release();
            return false;
        }
    }
    debug_shadow_compare_width_ = description.Width;
    debug_shadow_compare_height_ = description.Height;
    debug_shadow_compare_format_ = description.Format;
    lagb_shadow_cmp[kShadowCompareWidth] = debug_shadow_compare_width_;
    lagb_shadow_cmp[kShadowCompareHeight] = debug_shadow_compare_height_;
    lagb_shadow_cmp[kShadowCompareFormat] = debug_shadow_compare_format_;
    return true;
}
bool debug_shadow_compare_copy_mask(IDirect3DDevice8* device, IDirect3DSurface8* destination) {
    return SUCCEEDED(
        LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(
            device, shadow_mask_client_surface_, nullptr, 0, destination, nullptr));
}
// A against B, pixel by pixel: covered is not the clear colour (alpha included where the mask has it)
__attribute__((noinline)) void debug_shadow_compare_copies(D3DCOLOR clear_colour) {
    D3DLOCKED_RECT locked_a, locked_b;
    if (FAILED(debug_shadow_compare_surfaces_[0]->LockRect(&locked_a, nullptr, D3DLOCK_READONLY))) {
        ++lagb_shadow_cmp[kShadowCompareFailures];
        return;
    }
    if (FAILED(debug_shadow_compare_surfaces_[1]->LockRect(&locked_b, nullptr, D3DLOCK_READONLY))) {
        debug_shadow_compare_surfaces_[0]->UnlockRect();
        ++lagb_shadow_cmp[kShadowCompareFailures];
        return;
    }
    const std::uint32_t mask = debug_shadow_compare_format_ == D3DFMT_A8R8G8B8 ? 0xffffffffu : 0x00ffffffu;
    const int channels = debug_shadow_compare_format_ == D3DFMT_A8R8G8B8 ? 4 : 3;
    const std::uint32_t clear = clear_colour & mask;
    unsigned int covered_a = 0, covered_b = 0, both = 0, one_side = 0, colour = 0, differing = 0;
    int largest = static_cast<int>(lagb_shadow_cmp[kShadowCompareLargestDifference]);
    for (UINT y = 0; y < debug_shadow_compare_height_; ++y) {
        const std::uint32_t* row_a = reinterpret_cast<const std::uint32_t*>(
            static_cast<const std::uint8_t*>(locked_a.pBits) + y * locked_a.Pitch);
        const std::uint32_t* row_b = reinterpret_cast<const std::uint32_t*>(
            static_cast<const std::uint8_t*>(locked_b.pBits) + y * locked_b.Pitch);
        for (UINT x = 0; x < debug_shadow_compare_width_; ++x) {
            const std::uint32_t a = row_a[x] & mask, b = row_b[x] & mask;
            if (a != b) {
                ++differing;
            }
            const bool drawn_a = a != clear, drawn_b = b != clear;
            if (!drawn_a && !drawn_b) {
                continue;
            }
            covered_a += drawn_a ? 1 : 0;
            covered_b += drawn_b ? 1 : 0;
            if (drawn_a != drawn_b) {
                ++one_side;
                continue;
            }
            ++both;
            int difference = 0;
            for (int channel = 0; channel < channels; ++channel) {
                int d = static_cast<int>((a >> (8 * channel)) & 255) - static_cast<int>((b >> (8 * channel)) & 255);
                if (d < 0) {
                    d = -d;
                }
                if (d > difference) {
                    difference = d;
                }
            }
            if (difference > largest) {
                largest = difference;
            }
            if (difference > kShadowCompareColourTolerance) {
                ++colour;
            }
        }
    }
    debug_shadow_compare_surfaces_[1]->UnlockRect();
    debug_shadow_compare_surfaces_[0]->UnlockRect();
    ++lagb_shadow_cmp[kShadowCompareSessions];
    debug_shadow_compare_add(kShadowCompareCoveredA, covered_a);
    debug_shadow_compare_add(kShadowCompareCoveredB, covered_b);
    debug_shadow_compare_add(kShadowCompareCoveredBoth, both);
    debug_shadow_compare_add(kShadowCompareOneSideOnly, one_side);
    debug_shadow_compare_add(kShadowCompareColourMismatches, colour);
    lagb_shadow_cmp[kShadowCompareLargestDifference] = static_cast<unsigned int>(largest);
    if (differing) {
        ++lagb_shadow_cmp[kShadowCompareSessionsDiffering];
    }
    // a session where one side covered pixels and none were covered by both counts a whole million
    const unsigned int one_side_ppm = both ? static_cast<unsigned int>(one_side * kShadowComparePerMillion / both) : (
        one_side ? static_cast<unsigned int>(kShadowComparePerMillion) : 0);
    const unsigned int colour_ppm = both ? static_cast<unsigned int>(colour * kShadowComparePerMillion / both) : 0;
    if (one_side_ppm > lagb_shadow_cmp[kShadowCompareWorstOneSidePerMillion]) {
        lagb_shadow_cmp[kShadowCompareWorstOneSidePerMillion] = one_side_ppm;
    }
    if (colour_ppm > lagb_shadow_cmp[kShadowCompareWorstColourPerMillion]) {
        lagb_shadow_cmp[kShadowCompareWorstColourPerMillion] = colour_ppm;
    }
}
volatile LONG debug_shadow_compare_asked_ = kDebugNotAsked;  // `shadowbatch compare on|off|drop` as the Lua asked it
int lua_api_shadow_compare(lua_State* L) {
    const LONG mode = lua_isnumber(L, 1) ? static_cast<LONG>(lua_tointeger(L, 1)) : lua_toboolean(L, 1) ? 1 : 0;
    InterlockedExchange(&debug_shadow_compare_asked_, mode);
    lua_pushboolean(L, true);
    return 1;
}
// `shadowbatch compare` alone: whether the comparison is on, and what it has compared
int lua_api_shadow_compare_stats(lua_State* L) {
    static const char* names[] = {
        "sessions", "covered_a", "covered_b", "covered_both", "one_side", "colour_mismatches", "largest", "failures",
        "left_out", "differing", "worst_one_side_ppm", "worst_colour_ppm", "width", "height", "format", "seen"
    };
    static_assert(sizeof(names) / sizeof(names[0]) * sizeof(unsigned int) == sizeof(lagb_shadow_cmp), "a name each");
    lua_newtable(L);
    lua_pushboolean(L, lagb_shadow_compare != 0);
    lua_setfield(L, -2, "on");
    for (unsigned int position = 0; position < sizeof(names) / sizeof(names[0]); ++position) {
        // as numbers: the pixel counts pass what a Lua integer of this engine holds
        lua_pushnumber(L, static_cast<lua_Number>(lagb_shadow_cmp[position]));
        lua_setfield(L, -2, names[position]);
    }
    return 1;
}
}  // namespace

bool debug_shadow_compare_switch(
    IDirect3DDevice8* device, IDirect3DSurface8* target, IDirect3DSurface8* depth_stencil) {
    if (debug_shadow_compare_session_open_) {
        // every switch of the compared session is made; into the mask, what follows is recorded
        shadow_batch_in_mask_ = target && !depth_stencil && shadow_mask_is(target);
        return true;
    }
    // a switch into the mask with no session open starts one, as shadow_batch_switch takes it (the effects layer closed
    // first)
    if (
        !lagb_shadow_compare
            || !target
            || depth_stencil
            || shadow_batch_live_
            || layer_internal_
            || !client_target_
            || shadow_batch_in_mask_
            || shadow_batch_records_.count()
            || shadow_batch_clear_pending_) {
        return false;
    }
    layer_close(device);
    if (layer_is_bound() || !shadow_mask_is(target)) {
        return false;
    }
    const unsigned int session = debug_shadow_compare_seen_++;
    if (
        debug_shadow_compare_done_this_frame_
            || session != debug_shadow_compare_pick_ % debug_shadow_compare_total_last_) {
        return false;
    }
    debug_shadow_compare_done_this_frame_ = true;
    debug_shadow_compare_session_open_ = true;
    debug_shadow_compare_left_out_ = false;
    shadow_batch_in_mask_ = true;
    return true;
}
bool debug_shadow_compare_live() {
    return debug_shadow_compare_session_open_;
}
void debug_shadow_compare_left_out() {
    debug_shadow_compare_left_out_ = true;
}
bool debug_shadow_compare_replay(IDirect3DDevice8* device, int why) {
    if (!debug_shadow_compare_session_open_) {
        return false;
    }
    debug_shadow_compare_session_open_ = false;
    // the device may stand on the mask: the client's round trip is its own until it switches out
    if (shadow_batch_in_mask_) {
        shadow_batch_in_mask_ = false;
        shadow_batch_live_ = true;
    }
    if (!shadow_batch_records_.count() && !shadow_batch_clear_pending_) {
        shadow_batch_state_.taken = false;
        return true;
    }
    if (debug_shadow_compare_left_out_ || !shadow_batch_clear_pending_) {
        ++lagb_shadow_cmp[kShadowCompareLeftOut];
        debug_shadow_compare_drop_recording();
        return true;
    }
    if (
        !debug_shadow_compare_copies_ready(device)
            || !debug_shadow_compare_copy_mask(device, debug_shadow_compare_surfaces_[1])) {
        ++lagb_shadow_cmp[kShadowCompareFailures];
        debug_shadow_compare_drop_recording();
        return true;
    }
    const D3DCOLOR clear_colour = shadow_batch_clear_color_;
    D3DVIEWPORT8 viewport = {};
    const bool viewport_read = SUCCEEDED(LAGB_ORIGINAL(GetViewportFn, kDeviceSlotGetViewport)(device, &viewport));
    // the comparison's own test: the replay skips the last record as it skips one whose mesh is gone
    if (lagb_shadow_compare == 2 && shadow_batch_records_.count()) {
        shadow_batch_records_[shadow_batch_records_.count() - 1].primitive_count = 0;
    }
    shadow_batch_replay(device, why);
    // the device's viewport as the client's own drawing left it (the replay puts back the one the hooks last saw)
    if (viewport_read) {
        LAGB_ORIGINAL(PointerArgumentFn, kDeviceSlotSetViewport)(device, &viewport);
    }
    if (!debug_shadow_compare_copy_mask(device, debug_shadow_compare_surfaces_[0])) {
        ++lagb_shadow_cmp[kShadowCompareFailures];
        return true;
    }
    debug_shadow_compare_copies(clear_colour);
    return true;
}
void debug_shadow_compare_frame_end() {
    if (debug_shadow_compare_session_open_) {
        ++lagb_shadow_cmp[kShadowCompareFailures];
        debug_shadow_compare_session_open_ = false;
    }
    if (lagb_shadow_compare) {
        debug_shadow_compare_add(kShadowCompareSessionsSeen, debug_shadow_compare_seen_);
    }
    debug_shadow_compare_total_last_ = debug_shadow_compare_seen_ ? debug_shadow_compare_seen_ : 1;
    debug_shadow_compare_seen_ = 0;
    debug_shadow_compare_done_this_frame_ = false;
    ++debug_shadow_compare_pick_;
}
void debug_shadow_compare_release() {
    for (int k = 0; k < 2; ++k) {
        if (debug_shadow_compare_surfaces_[k]) {
            debug_shadow_compare_surfaces_[k]->Release();
            debug_shadow_compare_surfaces_[k] = nullptr;
        }
    }
    debug_shadow_compare_width_ = debug_shadow_compare_height_ = 0;
}
void debug_shadow_compare_request_take() {
    const LONG asked = InterlockedExchange(&debug_shadow_compare_asked_, kDebugNotAsked);
    if (asked != kDebugNotAsked) {
        lagb_shadow_compare = static_cast<int>(asked);
        std::memset(lagb_shadow_cmp, 0, sizeof(lagb_shadow_cmp));
    }
}
