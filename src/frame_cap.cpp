// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the frame step (step.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "step.h"
namespace {
// ---- The frame cap ---------------------------------------------------------------------------------------------
//
// The player picks a cap in frames per second, no cap, or "auto". In auto the add-on picks the cap itself: every
// kAutoCapWindowFrames frames it looks at how long those frames took to draw (the wait for the cap not counted) and
// chooses the highest multiple of 60 fps that the slower frames still fit into with some time to spare.

constexpr int kFrameCapOff = 0;  // frame_cap_setting_: no cap (any value above 0 is a cap in fps)

constexpr int kAutoCapStartFps = 120;  // the cap auto starts from, before it has measured anything
constexpr int kAutoCapWindowFrames = 120;  // frames measured before each decision
constexpr float kAutoCapPercentile = 0.90f;  // the frame time 90% of those frames stay under
constexpr float kAutoCapBudgetShare = 0.90f;  // a frame may use this much of the cap's frame time (10% spare)
constexpr int kCapStepFps = 60;  // caps are multiples of the game's 60 Hz tick
constexpr int kAutoCapMaxSteps = 8;  // never above 480 fps
constexpr int kWindowsBeforeRaising = 2;  // windows in a row that must ask for a higher cap

int frame_cap_setting_ = kFrameCapOff;  // what the player chose: kFrameCapAuto, kFrameCapOff or a cap in fps
int frame_cap_fps_ = 0;  // the cap in force now, in fps; 0 means no cap

float frame_work_seconds_[kAutoCapWindowFrames];  // how long each of the last frames took to draw
int frame_work_count_ = 0;  // how many of those are filled in
int frame_work_next_ = 0;  // where the next frame's time goes
int windows_asking_for_higher_cap_ = 0;  // windows in a row whose frames would have fitted a higher cap

void forget_frame_work_times() {
    frame_work_count_ = 0;
    frame_work_next_ = 0;
}

void remember_frame_work_time(float seconds) {
    frame_work_seconds_[frame_work_next_] = seconds;
    frame_work_next_ = (frame_work_next_ + 1) % kAutoCapWindowFrames;
    if (frame_work_count_ < kAutoCapWindowFrames) {
        ++frame_work_count_;
    }
}

// True once per window: each time kAutoCapWindowFrames new frame times have been collected.
bool frame_work_window_is_complete() {
    return frame_work_count_ >= kAutoCapWindowFrames && frame_work_next_ == 0;
}

// The frame time, in seconds, that `percentile` of the given frames stay under.
float frame_time_percentile(const float* frame_seconds, int count, float percentile) {
    float sorted[kAutoCapWindowFrames];
    std::copy(frame_seconds, frame_seconds + count, sorted);
    std::sort(sorted, sorted + count);
    const int position = static_cast<int>(percentile * (count - 1));
    return sorted[position];
}

// The highest cap at which a frame of this length still fits, with the spare time.
int highest_cap_that_fits(float frame_seconds) {
    if (frame_seconds <= 0.0f) {
        return kCapStepFps * kAutoCapMaxSteps;
    }
    const int steps = static_cast<int>(kAutoCapBudgetShare / (kCapStepFps * frame_seconds));
    return kCapStepFps * std::clamp(steps, 1, kAutoCapMaxSteps);
}

// Lowers the cap as soon as frames stop fitting. Raises it only after two windows in a row could go higher.
void update_auto_frame_cap(int cap_that_fits) {
    if (cap_that_fits < frame_cap_fps_) {
        frame_cap_fps_ = cap_that_fits;
        windows_asking_for_higher_cap_ = 0;
    } else if (cap_that_fits > frame_cap_fps_) {
        ++windows_asking_for_higher_cap_;
        if (windows_asking_for_higher_cap_ >= kWindowsBeforeRaising) {
            frame_cap_fps_ = cap_that_fits;
            windows_asking_for_higher_cap_ = 0;
        }
    } else {
        windows_asking_for_higher_cap_ = 0;
    }
}

// Called once per frame with the time the frame took to draw. In auto, re-decides the cap once per window.
void auto_frame_cap_after_frame(float frame_work_seconds) {
    remember_frame_work_time(frame_work_seconds);
    if (frame_cap_setting_ != kFrameCapAuto || !frame_work_window_is_complete()) {
        return;
    }
    const float slow_frame_seconds = frame_time_percentile(
        frame_work_seconds_, kAutoCapWindowFrames, kAutoCapPercentile);
    update_auto_frame_cap(highest_cap_that_fits(slow_frame_seconds));
}

// Puts the cap the player's setting asks for in force (auto starts from kAutoCapStartFps and adjusts).
void apply_frame_cap_setting() {
    if (frame_cap_setting_ > 0) {
        frame_cap_fps_ = frame_cap_setting_;
    } else if (frame_cap_setting_ == kFrameCapOff) {
        frame_cap_fps_ = 0;
    } else {
        frame_cap_fps_ = kAutoCapStartFps;
    }
}
volatile LONG frame_cap_asked_ = kFrameCapNotAsked;
// `fps N` as the Lua asked it (frame_cap_asked_), at the frame's end on the render thread, where the auto cap counts
// its windows and sets the cap in force
void frame_cap_frame_request() {
    const LONG asked = InterlockedExchange(&frame_cap_asked_, kFrameCapNotAsked);
    if (asked == kFrameCapNotAsked) {
        return;
    }
    frame_cap_setting_ = static_cast<int>(asked);
    if (asked == kFrameCapAuto) {
        windows_asking_for_higher_cap_ = 0;
    }
    apply_frame_cap_setting();
}
}  // namespace
