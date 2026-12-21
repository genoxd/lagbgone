// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the frame step (step.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "step.h"
namespace {
// ---- truestep state ----------------------------------------------------------------------------------------------
bool truestep_on_ = false;
constexpr int kPacingSiteBytes = 16;  // the pacing site: `call _ftol` and the 11 bytes after it
std::uint8_t* pacing_site_ = nullptr;  // those bytes in the client
std::uint8_t pacing_saved_[kPacingSiteBytes];
std::uint8_t* handout_function_ = nullptr;  // the client's step hand-out
std::uint8_t handout_saved_[kRelativeBranchBytes];
// the byte-identical clone of the hand-out that the music load task calls (three truncating sites), found through its
// call sites
std::uint8_t* clone_function_ = nullptr;
std::uint8_t clone_saved_[kRelativeBranchBytes];
bool clone_patched_ = false;
std::uint8_t** game_global_ = nullptr;  // the client's pointer to its game object
int saved_min_ticks_ = kNativeFrameTicks;  // the client's minimum (kGameMinimumTicksOffset) before we zeroed it
float quantum_ = 1.0f;  // whole-tick consumers advance in multiples of this (1 = 60 Hz, 2 = 30 Hz)
float min_step_ = 0.05f;  // never hand out a step below this (1200 fps)
// set by the Lua while a cutscene plays (status 4, outside a zone change): cutscene_active_ puts the cutscene cap
// cutscene_fps_ (0 = none) in force; cutscene_fast_ (the fastcs setting) runs the client's own one-tick-a-frame step
// for the duration
bool cutscene_active_ = false;
bool cutscene_fast_ = false;
int cutscene_fps_ = 0;
// the game's own flag for an event's choice window, found by truestep_install (null when it was not): while it is set
// a fast cutscene runs on the normal clock and cap
const volatile std::uint8_t* choice_window_flag_ = nullptr;
LARGE_INTEGER counter_frequency_;  // the performance counter's counts a second
LARGE_INTEGER last_present_;  // the instant the last frame's pacing pass ended, its wait for the cap over
LARGE_INTEGER last_top_;  // the previous frame's pacing instant, before any cap sleep
LARGE_INTEGER pacing_at_;  // this frame's pacing instant
// 16-frame mean of the frame length, hitches excluded
constexpr int kRateRingFrames = 16;  // a power of two: the index wraps by a mask
float ring_[kRateRingFrames];
int ring_count_ = 0;
int ring_index_ = 0;
// the locked cadence: one event every n frames, k ticks per event
bool locked_ = false;
int cadence_frames_ = 2;
int ticks_per_frame_ = 1;
int cycle_ = 0;
// drift between the clock and the ticks handed out
double real_ticks_ = 0.0;
double delivered_ticks_ = 0.0;
// at or below 60 fps: one truncated whole step for every routine, every frame, as the client does
bool stock_mode_ = true;
// that whole step, in ticks, worked out every frame by the pacing pass (stock_whole_ticks)
float stock_step_ = kNativeFrameTicks;
std::uint8_t* counter_function_ = nullptr;  // the per-frame counter getter
std::uint8_t counter_saved_[kRelativeBranchBytes];
std::uint32_t tick_counter_ = 0;  // what the getter returns: advances per whole tick, not per frame
float fraction_step_ = 1.0f;  // the frame's ticks as a fraction, for the sites that use the step as a float
float whole_step_ = 1.0f;  // the frame's whole ticks
float accumulator_ = 0.0f;  // off a cadence: the ticks not handed out as whole ones yet
TruestepStats truestep_stats_;

// Called from the pacing stub, right after the un-truncated mean was stored,
// with the game object. Holds the minimum at 0 so the original's floor never
// bites, keeps the step away from zero, and applies our own frame cap.
extern "C" void on_pacing(std::uint8_t* game);
constexpr float kFrozenStep = 0.001f;  // `debug ringfreeze`: the step, next to nothing
constexpr float kArrivalTestTicks = 3.0f;  // a scripted walk's arrival test: at least this much travel (site_lists.cpp)

// Whether a call site's return address is among the first `count` of a list of sites (site_lists.cpp).
bool site_listed(const std::uintptr_t* return_addresses, int count, std::uintptr_t return_address) {
    for (int index = 0; index < count; ++index) {
        if (return_addresses[index] == return_address) {
            return true;
        }
    }
    return false;
}

// In place of the client's hand-out: the step its caller gets, by the list the call site is in (site_lists.cpp). The
// lists are asked in this order, so a native, a pulse and an arrival site get their own step at or below 60 fps too.
float __attribute__((noinline)) step_handout() {
    std::uint8_t* game = game_global_ ? *game_global_ : nullptr;
    if (!game) {
        return 1.0f;
    }
    float client_step = *reinterpret_cast<float*>(game + kGameStepOffset);
    // `debug ringfreeze`: every place that asks for the step gets next to nothing
    LAGB_DEBUG_ONLY(if (debug_freeze()) { return kFrozenStep; });
    // the client's own rule
    if (!truestep_on_) {
        return client_step < 1.0f ? 1.0f : client_step;
    }
    std::uintptr_t return_address = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    // spent once per sample, not per frame: the native 30 fps step at every rate above 30
    if (site_listed(native_return_addresses_, native_site_count_, return_address)) {
        return client_step < kNativeFrameTicks ? kNativeFrameTicks : client_step;
    }
    // the pulse stream: the native 30 fps step on pulse frames, nothing on the others
    if (site_listed(pulse_return_addresses_, pulse_site_count_, return_address)) {
        return pulse_frame() ? (client_step < kNativeFrameTicks ? kNativeFrameTicks : client_step) : 0.0f;
    }
    // a scripted walk's arrival test: at least 3 ticks of travel; the walk's own travel reads the real step
    if (site_listed(arrival_return_addresses_, arrival_site_count_, return_address)) {
        return client_step < kArrivalTestTicks ? kArrivalTestTicks : client_step;
    }
    // at or below 60 fps: the client's own rule, everyone the same
    if (stock_mode_) {
        return stock_step_;
    }
    // a loop count: run every frame
    if (site_listed(loop_return_addresses_, loop_site_count_, return_address)) {
        return quantum_;
    }
    // a counter: the 60 Hz stream
    if (site_listed(stream_return_addresses_, stream_site_count_, return_address)) {
        return stream_step();
    }
    return fraction_step_;
}

// Replaces the client's per-frame counter getter, which the nameplate pulse and the probe-group rotation read. The
// getter has two callers. The nameplate pulse wants a counter that advances per tick, so the pulse keeps its pace
// whatever the frame rate. The actor draw uses `counter mod 4` to pick the draws that skip the pose refresh, and must
// see the per-frame count, or actors are refreshed less often at high frame rates and slide with a frozen pose.
std::uint8_t* pulse_start_ = nullptr;
std::uint32_t pulse_size_ = 0;
std::uint32_t __attribute__((noinline)) counter_get() {
    std::uintptr_t return_address = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    std::uintptr_t pulse_begin = reinterpret_cast<std::uintptr_t>(pulse_start_);
    bool from_pulse = pulse_start_ && return_address >= pulse_begin && return_address < pulse_begin + pulse_size_;
    // the pulse's pace at the client's native 30 fps: one count per two ticks
    if (from_pulse) {
        return tick_counter_ / kNativeFrameTicks;
    }
    return (game_global_ && *game_global_) ? *reinterpret_cast<std::uint32_t*>(
        *game_global_ + kGameFrameCounterOffset) : tick_counter_;
}

// The pacing stub replaces `call _ftol; mov [esp+0x18],eax; fild [esp+0x18];
// fst [esi+0x28]`: it stores the mean in st(0) to +0x28 (leaving st(0) as the
// original left it) and calls on_pacing with esi, preserving everything else.
__attribute__((naked)) void pacing_stub() {
    asm volatile(
        ".intel_syntax noprefix\n"
        "fst dword ptr [esi+0x28]\n"
        "pushfd\n"
        "pushad\n"
        "push esi\n"
        "call _on_pacing\n"
        "add esp, 4\n"
        "popad\n"
        "popfd\n"
        "ret\n"
        ".att_syntax\n");
}
}  // namespace
