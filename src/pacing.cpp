// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the frame step (step.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "step.h"
#include "probe.h"
// ---- the frame step's pacing callback: called by pacing_stub (truestep_state.cpp) from assembly, by its C name ----
namespace {
constexpr float kHitchFactor = 3.0f;  // a frame three times the estimate or more, or a third or less, is a hitch
constexpr float kFramesPerEventBelowTicks = 0.75f;  // a mean under this many ticks a frame: one event every n frames
constexpr float kCadenceFitShare = 0.05f;  // a cadence fits a multiple within 5% of it
constexpr float kCadenceHoldShare = 0.07f;  // a locked cadence holds within 7% of it
constexpr float kCadenceSlack = 0.02f;  // a fit and a hold: within their share of the multiple, plus this
constexpr double kDriftLimitTicks = kTicksPerSecond / 2.0;  // half a second of ticks
constexpr double kStallTicks = kTicksPerSecond;  // a second of ticks
constexpr int kCaretDrawCountOffset = 0x20;  // the chat caret's draw count in its window (smoothing.cpp, caret_window_)
constexpr int kCaretPeriodDraws = 26;  // the draws of one blink
constexpr int kSleepAboveMilliseconds = 2;  // more than this left before the cap's instant: Sleep(1), else Sleep(0)

// Seconds from `earlier` to `now` by the performance counter (the client's own timer is 1 ms).
double counter_seconds(const LARGE_INTEGER& earlier, const LARGE_INTEGER& now) {
    double counts_per_second = counter_frequency_.QuadPart > 0 ? static_cast<double>(counter_frequency_.QuadPart) : 1.0;
    return static_cast<double>(now.QuadPart - earlier.QuadPart) / counts_per_second;
}

// The frame's ticks as the step: never below min_step_, never above the client's cap.
float step_within_limits(float frame_ticks) {
    if (!(frame_ticks >= min_step_)) {
        frame_ticks = min_step_;
    }
    if (frame_ticks > kStepCapTicks) {
        frame_ticks = kStepCapTicks;
    }
    return frame_ticks;
}

// The ring's frames, in ticks, summed.
float ring_ticks_sum() {
    float sum = 0.0f;
    for (int frame = 0; frame < ring_count_; ++frame) {
        sum += ring_[frame];
    }
    return sum;
}

// Rate estimate over 16 frames; a hitch (three times the estimate or
// more) is clamped for the estimate, so it neither smears nor catches up.
// Returns the mean of the ring with this frame in it.
float rate_estimate(float frame_ticks) {
    float estimate = 0.0f;
    if (ring_count_ > 0) {
        estimate = ring_ticks_sum() / static_cast<float>(ring_count_);
    }
    float clamped = ring_count_ ? (
        frame_ticks > estimate * kHitchFactor ? estimate * kHitchFactor : frame_ticks < estimate / kHitchFactor ?
            estimate / kHitchFactor : frame_ticks) : frame_ticks;
    ring_[ring_index_] = clamped;
    ring_index_ = (ring_index_ + 1) & (kRateRingFrames - 1);
    if (ring_count_ < kRateRingFrames) {
        ++ring_count_;
    }
    return ring_ticks_sum() / static_cast<float>(ring_count_);
}

// The whole number nearest to `value`, at least 1.
int nearest_whole_at_least_one(float value) {
    int nearest = static_cast<int>(value + 0.5f);
    if (nearest < 1) {
        nearest = 1;
    }
    return nearest;
}

// The cadence's test: `value` lies within `share` of the whole number `multiple`, plus the slack.
bool near_multiple(float value, int multiple, float share) {
    return (value > multiple ? value - multiple : multiple - value) <= share * multiple + kCadenceSlack;
}

// Cadence: at a multiple of 60 fps (within 5%) the ticks go out on a fixed
// pattern, one event every n frames, and time is allowed to drift a little,
// as the client's truncated step always did. Off a multiple, the accumulator
// keeps real time at the cost of an uneven pattern.
// Returns the ticks one event carries.
float update_cadence(float mean) {
    float ticks_per_event = quantum_;
    if (mean < kFramesPerEventBelowTicks) {
        float frames_per_tick = 1.0f / mean;
        int nearest_cadence = nearest_whole_at_least_one(frames_per_tick);
        bool fits = near_multiple(frames_per_tick, nearest_cadence, kCadenceFitShare);
        bool holds = locked_ && near_multiple(frames_per_tick, cadence_frames_, kCadenceHoldShare);
        if (fits && !holds) {
            cadence_frames_ = nearest_cadence;
            cycle_ = 0;
        }
        locked_ = fits || holds;
        ticks_per_frame_ = 1;
    } else {
        int nearest_ticks = nearest_whole_at_least_one(mean);
        bool fits = near_multiple(mean, nearest_ticks, kCadenceFitShare);
        bool holds = locked_ && near_multiple(mean, ticks_per_frame_, kCadenceHoldShare);
        if (fits) {
            ticks_per_frame_ = nearest_ticks;
        }
        locked_ = fits || holds;
        cadence_frames_ = 1;
        ticks_per_event = quantum_ * static_cast<float>(ticks_per_frame_);
    }
    return ticks_per_event;
}

// The client's rule: the whole part of the smoothed step, the same for every routine, every frame. Slightly slow off a
// multiple of 60, never uneven. At a cap that lands on a whole number of ticks (30 fps: 2, 20: 3) the mean sits within
// a few thousandths of it and the whole part flips between k-1 and k; the client's configured minimum hid that, and we
// hold it at 0. Round when the mean fits a whole number within the cadence tolerance, floor otherwise as the client
// does.
float stock_whole_ticks(float mean, bool fast) {
    int nearest_whole = nearest_whole_at_least_one(mean);
    bool fits_whole = near_multiple(mean, nearest_whole, kCadenceFitShare);
    stock_step_ = static_cast<float>(fits_whole ? nearest_whole : static_cast<int>(mean));
    if (stock_step_ > kStepCapTicks) {
        stock_step_ = kStepCapTicks;
    }
    if (fast && stock_step_ < 1.0f) {
        stock_step_ = 1.0f;
    }
    float whole_ticks = stock_step_;
    fraction_step_ = stock_step_;
    accumulator_ = 0.0f;
    locked_ = false;
    return whole_ticks;
}

// A locked cadence: an event's ticks every period frames, nothing on the others.
float locked_whole_ticks(float ticks_per_event) {
    float whole_ticks = 0.0f;
    ++cycle_;
    // frames per event: with logic 30 an event carries two ticks, so one every other cadence
    int period = cadence_frames_ * (quantum_ >= kNativeFrameTicks ? kNativeFrameTicks : 1);
    if (cycle_ >= period) {
        cycle_ = 0;
        whole_ticks = ticks_per_event;
    }
    // half a second behind the clock: one catch-up tick
    if (real_ticks_ - delivered_ticks_ > kDriftLimitTicks) {
        whole_ticks += quantum_;
    } else if (delivered_ticks_ - real_ticks_ > kDriftLimitTicks && whole_ticks > 0.0f) {
        whole_ticks -= quantum_;
    }
    // the ticks a frame carries on average (ticks_per_event / cadence_frames_ would be double with logic 30)
    fraction_step_ = ticks_per_event / static_cast<float>(period);
    accumulator_ = 0.0f;
    return whole_ticks;
}

// Off a cadence: the accumulator hands out the whole quanta it holds and keeps the rest.
float accumulated_whole_ticks(float mean) {
    float whole_ticks = 0.0f;
    accumulator_ += mean;
    if (accumulator_ > kStepCapTicks) {
        accumulator_ = kStepCapTicks;
    }
    while (accumulator_ - whole_ticks >= quantum_) {
        whole_ticks += quantum_;
    }
    accumulator_ -= whole_ticks;
    fraction_step_ = mean;
    return whole_ticks;
}

// no drift bookkeeping in the client's own mode
float bound_drift(float whole_ticks) {
    if (stock_mode_) {
        delivered_ticks_ = real_ticks_;
    } else {
        // in either branch: the ticks never run more than half a second ahead of the clock (a loop faster than the
        // floor would deliver the floor's ticks every frame)
        while (whole_ticks > 0.0f && delivered_ticks_ + whole_ticks - real_ticks_ > kDriftLimitTicks) {
            whole_ticks -= quantum_;
        }
    }
    return whole_ticks;
}

// The frame's whole ticks counted as handed out.
void count_delivered_ticks(float whole_ticks) {
    delivered_ticks_ += whole_ticks;
    // a stall: forget it rather than chase it
    if (real_ticks_ - delivered_ticks_ > kStallTicks || delivered_ticks_ - real_ticks_ > kStallTicks) {
        real_ticks_ = delivered_ticks_;
    }
}

// lagb_pulse (smoothing.cpp): the frame carries a 30 Hz pulse when its ticks move the count of native 30 fps frames
void update_pulse(float whole_ticks) {
    static std::uint32_t last_pulse_count = 0;
    std::uint32_t pulse_count = (tick_counter_ + static_cast<std::uint32_t>(whole_ticks)) / kNativeFrameTicks;
    lagb_pulse = pulse_count != last_pulse_count ? 1 : 0;
    last_pulse_count = pulse_count;
}

// the chat caret's blink at the same pace
void pace_caret_blink() {
    if (caret_window_ && *caret_window_) {
        *reinterpret_cast<int*>(*caret_window_ + kCaretDrawCountOffset) = static_cast<int>(
            (tick_counter_ / kNativeFrameTicks) % kCaretPeriodDraws);
    }
}

// The frame's step written into the game object: the fraction where the client's hand-out read the step, this
// frame's ticks where the client keeps its mean, the minimum held at 0, and the frame's whole ticks and the
// accumulator in the two fields pacing_signatures.cpp names for them.
void hand_step_to_game(std::uint8_t* game, float frame_ticks, float whole_ticks) {
    float* game_step = reinterpret_cast<float*>(game + kGameStepOffset);
    *game_step = fraction_step_;
    *reinterpret_cast<float*>(game + kGameMeanStepOffset) = frame_ticks;
    *reinterpret_cast<int*>(game + kGameMinimumTicksOffset) = 0;  // the client's floor stays off while we run
    *reinterpret_cast<int*>(game + kGameWholeTicksOffset) = static_cast<int>(whole_ticks);
    *reinterpret_cast<float*>(game + kGameAccumulatorOffset) = accumulator_;
}

// The cap in force (the cutscene's while one plays fast): the frame ends a cap's interval after the last Present; `now`
// comes back as the instant the wait ended.
void wait_for_frame_cap(LARGE_INTEGER& now, bool fast) {
    int cap_fps = fast && cutscene_active_ ? cutscene_fps_ : frame_cap_fps_;
    if (cap_fps > 0) {
        const long long cap_interval = counter_frequency_.QuadPart / cap_fps;
        long long wake_at = last_present_.QuadPart + cap_interval;
        if (now.QuadPart < last_present_.QuadPart) {
            wake_at = now.QuadPart;
        }
        while (now.QuadPart < wake_at) {
            long long counts_left = wake_at - now.QuadPart;
            if (counts_left * kMillisecondsPerSecond > kSleepAboveMilliseconds * counter_frequency_.QuadPart) {
                Sleep(1);
            } else {
                Sleep(0);
            }
            QueryPerformanceCounter(&now);
        }
    }
}
}  // namespace

// Once a frame, from the pacing stub (truestep_state.cpp), where the client's code had truncated its mean: the
// frame's length measured, its whole ticks and its fraction worked out by the mode the rate is in (the client's own
// at or below 60 fps, a locked cadence at a multiple of 60, the accumulator otherwise), everything paced by them
// brought up to this frame, the step written into the game object, and the wait for the cap.
extern "C" void on_pacing(std::uint8_t* game) {
    HookGuard guard;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    pacing_at_ = now;
    // pacing instant to pacing instant, cap sleep included
    double frame_seconds = counter_seconds(last_top_, now);
    // the frame's own work, the sleep excluded
    double frame_work_seconds = counter_seconds(last_present_, now);
    last_top_ = now;
    // the clock's own ticks, kept before the floor: the drift bookkeeping below must see real time
    float measured_ticks = static_cast<float>(frame_seconds * kTicksPerSecond);
    float clock_ticks = measured_ticks > kStepCapTicks ? kStepCapTicks : measured_ticks < 0.0f ? 0.0f : measured_ticks;
    float frame_ticks = step_within_limits(measured_ticks);
    float mean = rate_estimate(frame_ticks);
    // A fast cutscene runs on the normal clock and cap while the game has a choice window open. Without the window's
    // flag (truestep_install did not find it) nothing pauses a fast cutscene.
    const bool choice_wait = cutscene_fast_ && choice_window_flag_ && *choice_window_flag_ != 0;
    const bool fast = cutscene_fast_ && !choice_wait;
    // not the floored step: the zone change's loading loop runs thousands of frames a second, and the floor would make
    // the clock run fast there
    real_ticks_ += clock_ticks;
    float ticks_per_event = update_cadence(mean);
    stock_mode_ = mean >= 1.0f || fast;
    float whole_ticks = 0.0f;
    if (stock_mode_) {
        whole_ticks = stock_whole_ticks(mean, fast);
    } else if (locked_) {
        whole_ticks = locked_whole_ticks(ticks_per_event);
    } else {
        whole_ticks = accumulated_whole_ticks(mean);
    }
    whole_ticks = bound_drift(whole_ticks);
    // `debug ringfreeze`: the scene stands still for this frame
    LAGB_DEBUG_ONLY(
        if (debug_freeze()) { whole_ticks = 0.0f; fraction_step_ = kFrozenStep; frame_ticks = kFrozenStep; });
    if (whole_ticks < 0.0f) {
        whole_ticks = 0.0f;
    }
    // per-call amounts (smoothing kinds 'M' and the linear slots): a native 30 fps frame is two ticks, so above 30 fps
    // the amount is step/2 of itself
    lagb_scale_factor = fraction_step_ < kNativeFrameTicks ? fraction_step_ / kNativeFrameTicks : 1.0f;
    count_delivered_ticks(whole_ticks);
    update_pulse(whole_ticks);
    whole_step_ = whole_ticks;
    tick_counter_ += static_cast<std::uint32_t>(whole_ticks);
    smooth_update(fraction_step_);
    tick_bytes_update();
    pace_caret_blink();
    hand_step_to_game(game, frame_ticks, whole_ticks);
    probe_ring_depth_set(mean);
    ++truestep_stats_.frames;
    auto_frame_cap_after_frame(static_cast<float>(frame_work_seconds));
    wait_for_frame_cap(now, fast);
    last_present_ = now;
}
