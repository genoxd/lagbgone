// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the frame step (step.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "step.h"
namespace {
// ---- smoothings that run one whole step a frame above 60 fps ------------------------------------------------------
// The client eases turns, chases and camera moves with `v += (target - v) * c` inside `for (t = step; t > 0; t -= 1)`:
// one iteration per tick at or below 60 fps, but the loop runs ceil(t) iterations, so with the fraction (t < 1) it
// still runs one whole step every frame: the player's turn, 1/8 of the remaining angle per tick, would take four such
// steps per tick at 240 fps. The exact factor for a fraction t of a tick is c' = 1 - (1 - c)^t (c itself when t >= 1,
// where the loop is the client's own); the same serves the loop-count class, which runs once a frame above 60 fps. A
// few smoothings run once per call with no step at all, tuned per 30 fps frame (two ticks): those get c' = 1 - (1 -
// c)^(t/2), the 30 fps pace at any rate, as the window sprites and the nameplate pulse do. Three patch shapes: a `push
// imm32` becomes a call to a 14-byte stub that pushes an addon float instead; an x87 operand `[const]` is pointed at
// an addon float; and the two turn loops in the skeleton actor's OnMove, whose factor is set per call (1/8, or a
// speed-scaled one), enter through a stub that replaces `mov ebp, [esp+0x14]` with the corrected factor for the t on
// the stack. Each site is an offset in a uniquely matched function, and the bytes there must be the expected
// instruction with the expected constant before it is patched. The two forced-move loops of the same shape (knockback,
// forced move) are counters, not smoothings, and are in the stream class of site_table.h instead.
// the live factors: [0] 1/8 per tick, [1] 1/4 per tick, [2] 1/32 per tick, [3] 1/20 per tick, [4] 1/4 per call, [5]
// 1/10 per call, [6] 0.7 decay per call, [7] 1/1.8 per call, [8] the complement of [4] (the 0.75 that keeps the old
// value), [9] the 0.01-unit per-frame move floor, [10] the 1e-4 floors, both scaled by the fraction
constexpr int kSmoothSlots = 22;  // SmoothSlot below names them; slot 11 is not in use
extern "C" {
float lagb_smooth[kSmoothSlots] = {
    0.125f, 0.25f, 0.03125f, 0.05f, 0.25f, 0.1f, 0.7f, 0.5555556f, 0.75f, 0.01f, 0.0001f, 0, 1.4f, 0.0523598678f,
    0.104719758f, 1.0f, 0.012f, 0.5f, -0.125f, 1.0f, 0.05f, 0.02f
};
unsigned int lagb_smooth_stats[kSmoothStatCount] = {};  // see SmoothStat
}
// The positions of lagb_smooth, as its comment above and smooth_update's below list them.
enum SmoothSlot {
    kSmoothSlotEighthPerTick = 0,
    kSmoothSlotQuarterPerTick = 1,
    kSmoothSlotThirtySecondPerTick = 2,
    kSmoothSlotTwentiethPerTick = 3,
    kSmoothPerTickSlots = 4,  // the slots above are per tick
    kSmoothSlotQuarterPerCall = 4,
    kSmoothSlotTenthPerCall = 5,
    kSmoothSlotDecayPerCall = 6,  // 0.7
    kSmoothSlotFiveNinthsPerCall = 7,  // 1/1.8
    kSmoothSlotQuarterPerCallKeep = 8,  // the complement of kSmoothSlotQuarterPerCall
    kSmoothSlotMoveFloor = 9,
    kSmoothSlotSmallFloor = 10,
    kSmoothSlotCameraDistanceKey = 12,
    kSmoothSlotFurnitureSpin = 13,
    kSmoothSlotDancerLook = 14,
    kSmoothSlotTickFraction = 15,
    kSmoothSlotCameraEyePull = 16,
    kSmoothSlotCameraEyeHalf = 17,
    kSmoothSlotCameraEyePush = 18,
    kSmoothSlotOnePerCall = 19,
    kSmoothSlotCameraFollowBehind = 20,
    kSmoothSlotMovedFloor = 21  // the 0.02-unit move a frame from which an actor counts as having moved
};
// the client's own factors of the first eight slots
const float smooth_game_factors_[8] = { 0.125f, 0.25f, 0.03125f, 0.05f, 0.25f, 0.1f, 0.7f, 0.5555556f };
// the client's constants smooth_update scales (the sites that read them: smooth_sites_)
constexpr float kSmoothMoveFloorUnits = 0.01f;
constexpr float kSmoothSmallFloorUnits = 0.0001f;
constexpr float kSmoothMovedFloorUnits = 0.02f;
constexpr float kSmoothCameraDistanceKeyStep = 1.4f;
constexpr float kSmoothFurnitureSpinRadians = 0.0523598678f;  // 3 degrees
constexpr float kSmoothDancerLookRadians = 0.104719758f;  // 6 degrees
constexpr float kSmoothCameraEyePullShare = 0.012f;
constexpr float kSmoothCameraEyeHalfShare = 0.5f;
constexpr float kSmoothCameraEyePushShare = 0.125f;
constexpr float kSmoothFollowBehindShare = 0.025f;
constexpr float kSmoothFollowBehindFactor = 0.05f;
// once a frame with the fraction-class step: per-tick slots corrected below one tick, per-call slots at the 30 fps
// pace
void smooth_update(float step) {
    for (int slot = 0; slot < kSmoothPerTickSlots; ++slot) {
        lagb_smooth[slot] =
            step < 1.0f ? 1.0f - powf(1.0f - smooth_game_factors_[slot], step) : smooth_game_factors_[slot];
    }
    float half_step = step / kNativeFrameTicks;
    lagb_smooth[kSmoothSlotQuarterPerCall] =
        1.0f - powf(1.0f - smooth_game_factors_[kSmoothSlotQuarterPerCall], half_step);
    lagb_smooth[kSmoothSlotTenthPerCall] =
        1.0f - powf(1.0f - smooth_game_factors_[kSmoothSlotTenthPerCall], half_step);
    lagb_smooth[kSmoothSlotDecayPerCall] = powf(smooth_game_factors_[kSmoothSlotDecayPerCall], half_step);
    lagb_smooth[kSmoothSlotFiveNinthsPerCall] =
        1.0f - powf(1.0f - smooth_game_factors_[kSmoothSlotFiveNinthsPerCall], half_step);
    lagb_smooth[kSmoothSlotQuarterPerCallKeep] = 1.0f - lagb_smooth[kSmoothSlotQuarterPerCall];
    // [20] the camera's follow-behind ease, 0.025 of the gap per pass of its loop, made per tick and handed back as
    // the 0.05 factor of the 50 x 0.01 x 0.05 product; [15] one per pass of an L loop as the tick fraction, [16]-[18]
    // the camera distance loop's eases per tick, [19] one per call at the 30 fps pace; [14] the dancer's first-person
    // look chase, 6 degrees per call; [9], [10] distance-per-frame floors: a frame of t ticks moves t times less;
    // [12], [13] per-call amounts: the engine camera's distance key, the Mog House furniture spin
    float linear = step < kNativeFrameTicks ? step / kNativeFrameTicks : 1.0f;
    lagb_smooth[kSmoothSlotMoveFloor] = kSmoothMoveFloorUnits * linear;
    lagb_smooth[kSmoothSlotSmallFloor] = kSmoothSmallFloorUnits * linear;
    lagb_smooth[kSmoothSlotMovedFloor] = kSmoothMovedFloorUnits * linear;
    lagb_smooth[kSmoothSlotCameraDistanceKey] = kSmoothCameraDistanceKeyStep * linear;
    lagb_smooth[kSmoothSlotFurnitureSpin] = kSmoothFurnitureSpinRadians * linear;
    lagb_smooth[kSmoothSlotDancerLook] = kSmoothDancerLookRadians * linear;
    lagb_smooth[kSmoothSlotTickFraction] = step < 1.0f ? step : 1.0f;
    lagb_smooth[kSmoothSlotCameraEyePull] =
        step < 1.0f ? 1.0f - powf(1.0f - kSmoothCameraEyePullShare, step) : kSmoothCameraEyePullShare;
    lagb_smooth[kSmoothSlotCameraEyeHalf] =
        step < 1.0f ? 1.0f - powf(kSmoothCameraEyeHalfShare, step) : kSmoothCameraEyeHalfShare;
    lagb_smooth[kSmoothSlotCameraEyePush] = -(
        step < 1.0f ? 1.0f - powf(1.0f - kSmoothCameraEyePushShare, step) : kSmoothCameraEyePushShare);
    lagb_smooth[kSmoothSlotOnePerCall] = linear;
    lagb_smooth[kSmoothSlotCameraFollowBehind] = kSmoothFollowBehindFactor / kSmoothFollowBehindShare * (
        step < 1.0f ? 1.0f - powf(1.0f - kSmoothFollowBehindShare, step) : kSmoothFollowBehindShare);
}
// Per-frame distance floors: the skeleton actor's OnMove zeroes the frame's move vector when it is shorter than 0.01
// units (+0xd30) before the motion dispatch reads it, and tests the same floor to decide whether the actor turned
// toward its travel (+0x7ec/+0x812/+0x838); the motion-speed ratio floors the same length at 1e-4. (The motion
// select's 1e-4 floor is on the ratio itself, which is free of the fraction, and is left alone.) The floors are per
// frame, so with the fraction a slow walker falls under 0.01 on every frame: the dispatch sees no movement, the walk
// speed eases to 0 and the idle motion plays while the position goes on. The floors therefore scale with the frame's
// ticks.
// The chat log's visible box is a menu frame that OnDrawCalc moves toward the line count's height every frame through
// a leaf helper (8 px a call while more than a line away, else 2, 1 or 0 px by a ten-tick phase, clamped at the
// target), one call per open log window, no frame step anywhere in the path: a 60 px/s glide at 30 fps, a staircase of
// line-sized jumps uncapped (the ramp's constants live in registers, so the call site is redirected here). The
// client's own move for the frame is scaled by the frame's ticks at the 30 fps pace (t/2) with a sub-pixel residual
// per window, never past the target.
typedef int (__attribute__((cdecl)) *SmoothRampFn)(int current, int target, short phase);
SmoothRampFn smooth_ramp_original_ = nullptr;
struct SmoothRampWindow {
    void* self;
    float residual;
};
// The ramp's callers are the client's two message windows, so the game's code fixes them at two: OnDrawCalc belongs to
// the message-window base class, which no complete object carries, and is called with `this` by the two derived
// classes; each class is constructed at one site, once, during start-up, and its window is deleted only at the client's
// end.
constexpr int kSmoothRampWindows = 2;
SmoothRampWindow smooth_ramp_windows_[kSmoothRampWindows] = {};
// The window's entry, made at its first call with nothing carried over; null for a window past the two, which the
// client's code does not make: its own move then stands.
SmoothRampWindow* smooth_ramp_window(void* self) {
    for (SmoothRampWindow& entry : smooth_ramp_windows_) {
        if (entry.self == self) {
            return &entry;
        }
    }
    for (SmoothRampWindow& entry : smooth_ramp_windows_) {
        if (!entry.self) {
            entry.self = self;
            entry.residual = 0.0f;
            return &entry;
        }
    }
    return nullptr;
}
// the caller loads the rect's words as dwords and the helper reads only ax/bx/di: the heights are the low 16 bits, the
// rest is whatever sat above them
int __attribute__((cdecl)) smooth_ramp_hook(int current_word, int target_word, int phase, void* self) {
    EntryGuard guard;
    int current = static_cast<short>(current_word);
    int target = static_cast<short>(target_word);
    int client_height = smooth_ramp_original_ ? static_cast<short>(
        smooth_ramp_original_(current_word, target_word, static_cast<short>(phase))) : current;
    SmoothRampWindow* entry = smooth_ramp_window(self);
    if (!entry) {
        return client_height;
    }
    // arrived: nothing carried over
    if (current == target) {
        entry->residual = 0.0f;
        return current;
    }
    // a zero-step phase of the helper's own cadence (3 ticks in 10 near the target): keep the residual, it cannot move
    // anything alone
    if (client_height == current) {
        return current;
    }
    // a reversal: the leftover of the other direction is dropped
    if ((client_height > current && entry->residual < 0.0f) || (client_height < current && entry->residual > 0.0f)) {
        entry->residual = 0.0f;
    }
    float wanted = static_cast<float>(client_height - current) * fraction_step_ / kNativeFrameTicks + entry->residual;
    int whole_move = static_cast<int>(wanted);
    entry->residual = wanted - static_cast<float>(whole_move);
    int next = current + whole_move;
    if ((target > current && next > target) || (target < current && next < target)) {
        next = target;
        entry->residual = 0.0f;
    }
    return next;
}
// this frame carries a 30 Hz pulse (tick_counter_/2 changed): per-call animations tuned per 30 fps frame step on these
// frames only
extern "C" {
unsigned char lagb_pulse = 1;
}
// A zero result from the client's motion speed (a zero move vector under its length floor, or the local player's
// commanded path with no input this frame) sets the actor's eased speed to exactly 0 at once, and the motion select
// then plays idle and walks the speed back up over ~200 ms. At 30 fps a zero frame is 2 ticks of standing still; at
// high frame rates the player's result is zero for one to three frames at every direction reversal, so the reversal
// staggers: run, idle, walk, run. The hook lets a zero result stand only once the actor's result has been zero for
// lagb_motion_hold_ticks ticks; until then the speed eases toward zero by the client's own factor as scaled per frame
// (`//lagbgone motionhold on|off`).
// a zero result stands after this many ticks of zero (a reversal's zeroes last under two ticks; 2.5 holds it and
// delays a true stop's idle by one 30 fps frame)
extern "C" {
int lagb_motion_hold = 1;
float lagb_motion_hold_ticks = 2.5f;
}
// ---- actors' deaths, as the frame step's tables of actors learn them ----------------------------------------------
// The probe's release hook hands every probe state the client releases to step_probe_state_released (below, with the
// tables it empties). Which threads destroy actors is not established from the client's code (probe_readback.cpp says
// the same of its states): a state released on another thread than the render thread waits in this list, under its
// lock, and the render thread applies it before its next lookup and at the frame's end. The tables are the render
// thread's alone: the motion and strafe hooks run in the actors' updates, which the task dispatcher runs
// (TaskManager::Dispatch), and the dispatcher's one caller is Game::Update, the function that presents.
GrowingArray<std::uintptr_t> step_released_states_;
volatile LONG step_released_states_lock_ = 0;
volatile LONG step_released_states_waiting_ = 0;  // 1 while the list holds any
volatile LONG step_released_states_lost_ = 0;  // a state could not be kept for want of memory: every entry goes
volatile LONG step_released_states_closed_ = 0;  // the unload gave the list back: a state released after it is not kept
// a debug build counts the motion and strafe calls made off the render thread (the probe counts the releases that
// come from other threads)
LAGB_DEBUG_ONLY(volatile LONG step_hooks_off_thread_ = 0);
void step_released_states_apply();
// before every lookup of an actor's entry: no entry of an actor destroyed on another thread is found
__attribute__((always_inline)) inline void step_released_states_settle() {
    if (step_released_states_waiting_) {
        step_released_states_apply();
    }
}
// One entry per actor whose motion result the hook watches, keyed by the actor: the ticks its result has been zero for.
// The actors are the skeleton family's: the motion function's one caller is called only by XiSkeletonActor::Update,
// with its `this`, and that update serves the skeleton and the player families. Made at the actor's first motion
// call, removed when the client destroys the actor: a new actor at a dead one's address starts with none.
struct MotionHoldEntry {
    float ticks;
};
GrowingTable<MotionHoldEntry> motion_hold_entries_;
// the actor's entry, made at its first call; null when the memory for a new one cannot be had
MotionHoldEntry* motion_hold_entry(void* self) {
    step_released_states_settle();
    return motion_hold_entries_.insert(reinterpret_cast<std::uintptr_t>(self));
}
// the original leaves the speed in st(0)
typedef float (__attribute__((thiscall)) *MotionFn)(void* self, float* move_vector);
MotionFn motion_original_ = nullptr;
std::uint8_t* motion_function_ = nullptr;
constexpr int kSmoothSavedEntryBytes = 8;  // room for the six bytes the motion's and the strafe's entry jump covers
std::uint8_t motion_saved_[kSmoothSavedEntryBytes];
bool motion_hooked_ = false;
const std::uint8_t kMotionSignature[] = {
    0x83, 0xec, 0x08, 0x56, 0x8b, 0xf1, 0xc7, 0x44, 0x24, 0x04, 0x00, 0x00, 0x00, 0x00, 0x8b, 0x06, 0xff, 0x90, 0x04,
    0x03, 0x00, 0x00, 0x84, 0xc0
};
constexpr int kActorEasedSpeedOffset = 0x824;  // float: the actor's eased speed, which a zero result sets to 0
constexpr float kMotionEasedSpeedZeroBelow = 0.0001f;
// the client's function leaves the eased speed in st(0) for its caller: the original is called as returning float (the
// compiler pops it) and the hook returns the speed it settles on
float __attribute__((thiscall)) motion_hook(void* self, float* move_vector) {
    EntryGuard guard;
    float* speed = reinterpret_cast<float*>(static_cast<std::uint8_t*>(self) + kActorEasedSpeedOffset);
    float before = *speed;
    float result = motion_original_(self, move_vector);
    float after = *speed;
    LAGB_DEBUG_ONLY( InterlockedExchangeAdd(&step_hooks_off_thread_, lagb_render_tid && !on_render_thread()));
    MotionHoldEntry* hold = lagb_motion_hold ? motion_hold_entry(self) : nullptr;
    // without an entry (the hold off, or no memory for one) the client's own result stands
    if (!hold) {
        return result;
    }
    if (after == 0.0f) {
        hold->ticks += fraction_step_;
        if (before > 0.0f) {
            // not standing still long enough yet: the client's own ease toward zero, at the per-frame factor
            if (hold->ticks < lagb_motion_hold_ticks) {
                float eased = before * lagb_smooth[kSmoothSlotQuarterPerCallKeep];
                if (eased < kMotionEasedSpeedZeroBelow) {
                    eased = 0.0f;
                }
                *speed = eased;
                result = eased;
            }
        }
    } else {
        hold->ticks = 0.0f;
    }
    return result;
}
// Strafe sector hysteresis: the player's strafe code (1 front, 2 right, 3 back, 4 left; thiscall(this, move vector,
// actor position)) classifies the move against the line from this+0xd4 to the actor, boundaries at exactly 45 degrees
// and compared with 0.0: a diagonal input sits on a boundary and the per-frame wobble of that line puts about one
// frame in forty on the other side at any frame rate. At 30 fps that is a one-frame blip of the other motion; uncapped
// it is a cluster of run/strafe switches every frame or two for 100-300 ms, during which the head animation's frame
// does not advance (a switch restarts the blend before the first advance): the Shift-held stagger. The hook keeps the
// previous code while the move lies within `lagb_strafe_band_deg` of a boundary (`//lagbgone strafeband`).
extern "C" {
int lagb_strafe_band = 1;
float lagb_strafe_band_deg = 8.0f;
}
// the player's strafe codes
enum StrafeCode { kStrafeNone = 0, kStrafeFront = 1, kStrafeRight = 2, kStrafeBack = 3, kStrafeLeft = 4 };
constexpr int kStrafeLineOriginOffset = 0xd4;  // float[3]: where the line the move is classified against starts
constexpr float kDegreesPerRadian = 57.29578f;
constexpr float kStrafeSectorBoundaryDegrees = 45.0f;
// One memory per caller of the strafe function, keyed by the caller: the code it was last given and the frame
// (lagb_dev.present) it was given in. The callers are actors of the control family: the function's callers pass their
// `this`, and are reached only from the control actors' update, on the actor it updates or on the player's actor. The
// game's code fixes no count: the actors grow. A memory goes when the client destroys a skeleton actor or a door
// (step_actor_forget); the other classes die unseen (no hook watches their destructor), so a memory also goes when its
// caller classified no move in a whole frame: the kept code answers the wobble from one frame to the next.
struct StrafeMemory {
    int code;
    std::uint32_t frame;
};
GrowingTable<StrafeMemory> strafe_memory_;
GrowingArray<std::uintptr_t> strafe_callers_gone_;  // the frame's sweep: callers whose memory goes
typedef int (__attribute__((thiscall)) *StrafeFn)(void* self, float* move_vector, float* actor_position);
StrafeFn strafe_original_ = nullptr;
std::uint8_t* strafe_function_ = nullptr;
std::uint8_t strafe_saved_[kSmoothSavedEntryBytes];
bool strafe_hooked_ = false;
// sub esp,78; push ebx; push esi; push edi; mov edi,[esp+88]; push edi; push edi; mov esi,ecx; xor ebx,ebx; call
const std::uint8_t kStrafeSignature[] = {
    0x83, 0xec, 0x78, 0x53, 0x56, 0x57, 0x8b, 0xbc, 0x24, 0x88, 0x00, 0x00, 0x00, 0x57, 0x57, 0x8b, 0xf1, 0x33, 0xdb,
    0xe8
};
// The caller's memory, made with no code kept at its first call and marked as used this frame; null when the memory
// for a new one cannot be had
StrafeMemory* strafe_memory_for(void* self) {
    step_released_states_settle();
    StrafeMemory* memory = strafe_memory_.insert(reinterpret_cast<std::uintptr_t>(self));
    if (memory) {
        memory->frame = lagb_dev.present;
    }
    return memory;
}
int __attribute__((thiscall)) strafe_hook(void* self, float* move_vector, float* actor_position) {
    EntryGuard guard;
    int code = strafe_original_(self, move_vector, actor_position);
    LAGB_DEBUG_ONLY( InterlockedExchangeAdd(&step_hooks_off_thread_, lagb_render_tid && !on_render_thread()));
    StrafeMemory* memory = strafe_memory_for(self);
    // without a memory (none could be had) the client's own code stands
    if (!memory) {
        return code;
    }
    if (code == kStrafeNone) {
        memory->code = kStrafeNone;
        return kStrafeNone;
    }
    const float* line_origin = reinterpret_cast<const float*>(
        static_cast<std::uint8_t*>(self) + kStrafeLineOriginOffset);
    // cos and sin of the angle from the line to the move, in the ground plane (x is [0], z is [2]), up to the lengths
    float delta_x = actor_position[0] - line_origin[0];
    float delta_z = actor_position[2] - line_origin[2];
    float cosine = delta_x * move_vector[0] + delta_z * move_vector[2];
    float sine = delta_x * move_vector[2] - delta_z * move_vector[0];
    // degrees to the nearest sector boundary
    float boundary_degrees = fabsf(
        atan2f(fabsf(sine), fabsf(cosine)) * kDegreesPerRadian - kStrafeSectorBoundaryDegrees);
    if (memory->code != kStrafeNone && memory->code != code) {
        // the two sectors meeting at the nearest boundary (the client's rotation sense)
        int front_or_back = cosine > 0.0f ? kStrafeFront : kStrafeBack;
        int side = sine > 0.0f ? kStrafeLeft : kStrafeRight;
        // on a boundary and the kept sector is one of its two: keep it. A sector from elsewhere (a diagonal swapped for
        // another within a frame) goes through
        if (
            lagb_strafe_band
                && boundary_degrees < lagb_strafe_band_deg
                && (memory->code == front_or_back || memory->code == side)) {
            return memory->code;
        }
    }
    memory->code = code;
    return code;
}
// every strafe memory dropped and its memory given back, with the sweep's list (which holds memory only while the table
// does)
void strafe_memories_release() {
    strafe_memory_.release();
    strafe_callers_gone_.release();
}
// The client destroys an actor of the skeleton family through one function, where every destructor of the family's
// classes ends, and that function releases the actor's probe state at +0x8f0 on its one path.
constexpr std::uintptr_t kSkeletonActorProbeStateOffset = 0x8f0;
// The door's destructor releases its probe state at +0x88c on its one path.
constexpr std::uintptr_t kDoorActorProbeStateOffset = 0x88c;
// The entries of the actor whose probe state this is, removed (the render thread). The state of another kind of object
// (an effect element's at +0x17f, a door's, an actor's) names no motion entry of a live actor: that actor would hold
// the dying object's state inside its own bytes (the skeleton family's objects are 0xa0c bytes and more). It can name a
// live strafe memory only of a caller smaller than the distance back to the dying object (no skeleton actor, door or
// model actor is, at 0x894 and 0x794 bytes): that caller then keeps no code for one call, the client's own.
void step_actor_forget(std::uintptr_t state) {
    motion_hold_entries_.erase(state - kSkeletonActorProbeStateOffset);
    strafe_memory_.erase(state - kSkeletonActorProbeStateOffset);
    strafe_memory_.erase(state - kDoorActorProbeStateOffset);
}
void step_released_states_lock() {
    while (InterlockedExchange(&step_released_states_lock_, 1)) {
        YieldProcessor();
    }
}
void step_released_states_unlock() {
    InterlockedExchange(&step_released_states_lock_, 0);
}
// the states other threads handed over, applied (the render thread); a state that could not be kept takes every entry
void step_released_states_apply() {
    step_released_states_lock();
    for (std::size_t index = 0; index < step_released_states_.count(); ++index) {
        step_actor_forget(step_released_states_[index]);
    }
    step_released_states_.clear();
    const bool lost = step_released_states_lost_ != 0;
    step_released_states_lost_ = 0;
    step_released_states_waiting_ = 0;
    step_released_states_unlock();
    if (lost) {
        motion_hold_entries_.release();
        strafe_memories_release();
    }
}
// The client released a probe state (probe_state_released, on whatever thread destroys the state's object): on the
// render thread the actor's entries go at once, from another thread the state waits for the render thread.
void step_probe_state_released(const void* state) {
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(state);
    if (on_render_thread()) {
        step_actor_forget(address);
        return;
    }
    step_released_states_lock();
    if (!step_released_states_closed_) {
        if (std::uintptr_t* kept = step_released_states_.push()) {
            *kept = address;
        } else {
            step_released_states_lost_ = 1;
        }
        step_released_states_waiting_ = 1;
    }
    step_released_states_unlock();
}
// the tables of actors given back (the render thread, their hooks out)
void step_tables_release() {
    if (motion_hold_entries_.capacity()) {
        motion_hold_entries_.release();
    }
    if (strafe_memory_.capacity()) {
        strafe_memories_release();
    }
}
// The strafe memories of callers that classified no move in the frame that just ended, removed (the render thread, at
// Present: lagb_dev.present still counts the frame)
void strafe_memories_expire() {
    strafe_callers_gone_.clear();
    strafe_memory_.walk(
        [](std::uintptr_t caller, StrafeMemory& memory) {
            if (memory.frame != lagb_dev.present) {
                if (std::uintptr_t* gone = strafe_callers_gone_.push()) {
                    *gone = caller;
                }
            }
        });
    for (std::size_t index = 0; index < strafe_callers_gone_.count(); ++index) {
        strafe_memory_.erase(strafe_callers_gone_[index]);
    }
}
// The unload's second half (teardown_release): every hook is out, and on the unload thread's last resort every thread
// has left them. The list of handed-over states is closed first, under its lock, so a release a thread still makes is
// not kept; then the tables, which only the hooks and the render thread's frame use, go.
void step_release() {
    step_released_states_lock();
    step_released_states_.release();
    step_released_states_closed_ = 1;
    step_released_states_waiting_ = 0;
    step_released_states_lost_ = 0;
    step_released_states_unlock();
    step_tables_release();
}
// Once a frame (pol_frame, at Present): the states other threads handed over applied, and the tables grown ahead of the
// next frame's inserts while the frame step is on, or given back while it is off (`truestep off`: truestep_remove may
// run on the Lua's thread, while the render thread is inside a hook that uses them).
void step_tables_frame() {
    step_released_states_settle();
    if (!truestep_on_) {
        step_tables_release();
        return;
    }
    motion_hold_entries_.grow_ahead();
    strafe_memories_expire();
    strafe_memory_.grow_ahead();
}
// the helper's first bytes, checked behind the call before it is redirected
const std::uint8_t ramp_head_[] = {
    0x53, 0x8b, 0x5c, 0x24, 0x08, 0x56, 0x57, 0x8b, 0x7c, 0x24, 0x14, 0xbe, 0x01, 0x00, 0x00, 0x00, 0x8b, 0xc7, 0x2b,
    0xc3, 0x66, 0x85, 0xc0, 0x75, 0x07
};
// a per-call blend fraction w (a resource byte / 255), as it would act over a native 30 fps frame: 1 - (1 -
// w)^(step/2); at or below 30 fps, or at the ends of the range, w itself
float __attribute__((cdecl)) smooth_blend_factor(float weight) {
    float half_step = fraction_step_ / kNativeFrameTicks;
    if (!(half_step < 1.0f) || !(weight > 0.0f) || !(weight < 1.0f)) {
        return weight;
    }
    return 1.0f - powf(1.0f - weight, half_step);
}
float __attribute__((cdecl)) smooth_turn_loop_factor(float factor, float step) {
    ++lagb_smooth_stats[kSmoothStatTurnLoopCalls];
    if (!(step < 1.0f) || !(factor > 0.0f && factor < 1.0f)) {
        return factor;
    }
    ++lagb_smooth_stats[kSmoothStatTurnLoopFractions];
    return 1.0f - powf(1.0f - factor, step);
}
// The bytes a site's patch covers, by kind. The block kinds give theirs in `constant`, and every kind not named here
// covers one five-byte instruction (a call, or a `push imm32`).
constexpr int kSmoothSiteBytesMost = 16;  // room for the longest
constexpr int kSmoothTurnLoopEntryBytes = 10;  // 'E': mov ebp, [esp+0x14]; lea edi, [esi+0x61c]
constexpr int kSmoothCursorAddLoadBytes = 8;  // 'H': add word [edi+0x1c], cx; mov ax, [edi+0x1c]
// 'F', 'M' and 'W' are x87 instructions of two opcode bytes and a 32-bit operand; 'F' patches the operand alone
constexpr int kX87OperandOffset = 2;
constexpr int kX87OperandBytes = 4;
constexpr int kSmoothX87InstructionBytes = kX87OperandOffset + kX87OperandBytes;
constexpr int kSmoothCompareImmediateBytes = 1;  // 'B': the imm8 alone
// A site of the table: the client function it lies in (its name and the signature that finds it; a null signature:
// the function of the entry before), its offset there, and its kind, a letter that picks how the site is checked and
// patched (smooth_install) and which stub it gets (smooth_stub). `constant` and `slot` mean what the kind makes of
// them: 'P' a `push imm32` of the constant, replaced by a push of lagb_smooth[slot]; 'F' an x87 operand `[const]`
// holding the constant, pointed at lagb_smooth[slot]; 'E' a turn loop's entry; 'C' the chat-log ramp's call; 'G' and
// 'H' the grid window cursor's two per-call adds, made only on pulse frames; for the block kinds ('K', 'T', 'Q', 'D',
// 'X', 'R') the constant is the block's length in bytes; for 'K', 'T' and 'Q' the slot is the offset in the function
// where the client goes on when the block is skipped, for 'D' the length of the decrement the block begins with; 'B'
// the imm8 of a `cmp eax, imm8`, the constant, replaced by the slot. The other kinds are described at their stubs.
struct SmoothSite {
    const char* function;
    const char* function_signature;
    std::uint32_t offset;
    char kind;
    float constant;
    int slot;
    const char* what;  // the site's name in a failure's report: no two sites share one
    // the table leaves these out: guard is given by the one site that has one, the rest is set when the site is patched
    std::uint32_t guard = 0;
    std::uint8_t* at = nullptr;
    std::uint8_t saved[kSmoothSiteBytesMost] = {};
    std::uint8_t* stub = nullptr;
    bool on = false;
};
SmoothSite smooth_sites_[] = {
    { "FUN_100c6290", "81 ec 74 02 00 00 53 56 8b f1 e8 ?? ?? ?? ??", 0x8b0, 'E', 0.125f, 0, "player turn loop" },
    { "FUN_100c6290", nullptr, 0x4ce, 'E', 0.125f, 0, "other-actor turn loop" },
    { "FUN_100c6290", nullptr, 0x21e, 'F', 0.125f, 0, "display position chase x" },
    { "FUN_100c6290", nullptr, 0x22f, 'F', 0.125f, 0, "display position chase y" },
    { "FUN_100c6290", nullptr, 0x23d, 'F', 0.125f, 0, "display position chase z" },
    {
        "FUN_1001ed90",
        "81 ec e0 01 00 00 a0 ?? ?? ?? ?? 56 57 8b f9 84 c0 89 7c 24 10 0f 84 ?? ?? ?? ??",
        0x176d,
        'F',
        0.25f,
        1,
        "camera distance follow"
    },
    { "FUN_1001ed90", nullptr, 0x773, 'P', 0.25f, 1, "camera at-point follow" },
    { "FUN_1001ed90", nullptr, 0x866, 'P', 0.05f, 3, "camera orbit return" },
    { "FUN_1001ed90", nullptr, 0x1316, 'P', 0.125f, 0, "camera behind follow" },
    {
        // camera cooldown: 20 counted down by one per pass of the distance loop, the tick fraction per pass above 60
        // fps
        "FUN_1001ed90",
        nullptr,
        0xbf5,
        'F',
        1.0f,
        15,
        "camera cooldown"
    },
    {
        // camera distance loop: the eye pulled in by half the excess over 100 per pass
        "FUN_1001ed90",
        nullptr,
        0xec6,
        'F',
        0.5f,
        17,
        "camera distance excess pull"
    },
    {
        // camera distance loop: the eye pulled toward 6 by 0.012 of the distance per pass
        "FUN_1001ed90",
        nullptr,
        0xeec,
        'F',
        0.012f,
        16,
        "camera distance pull to 6"
    },
    {
        // camera distance loop: the eye pushed out from under 3 by an eighth per pass
        "FUN_1001ed90",
        nullptr,
        0xf45,
        'F',
        -0.125f,
        18,
        "camera distance push from 3"
    },
    // camera distance loop: the horizontal eighth ease (x)
    { "FUN_1001ed90", nullptr, 0xfd6, 'F', 0.125f, 0, "camera distance ease x" },
    // camera distance loop: the horizontal eighth ease (z)
    { "FUN_1001ed90", nullptr, 0xfe6, 'F', 0.125f, 0, "camera distance ease z" },
    {
        // camera: the 0.01-unit per-frame eye move under which the ground and ceiling clamp is skipped, times step/2
        "FUN_1001ed90",
        nullptr,
        0x1936,
        'F',
        0.01f,
        9,
        "camera clamp move floor"
    },
    {
        // camera: the 1e-4 per-frame eye move under which the frame's move is dropped, times step/2
        "FUN_1001ed90",
        nullptr,
        0x1cd7,
        'F',
        0.0001f,
        10,
        "camera move floor"
    },
    {
        // camera distance loop: the follow-behind ease under one camera option (50 x 0.01 x 0.05 = 0.025 of the gap per
        // pass), the 0.05 factor made per tick
        "FUN_1001ed90",
        nullptr,
        0xe68,
        'F',
        0.05f,
        20,
        "camera follow-behind ease"
    },
    {
        // sound cue: the 3-call grace before the manager is asked whether the cue lives, counted down at the native
        // pace
        "FUN_10036410",
        "a0 ?? ?? ?? ?? 83 ec 20 84 c0 56 8b f1 74 27 d9 86 e4 01 00 00 d8 1d ?? ?? ?? ?? df e0 25 00 41 00 00 75 12",
        0x2a,
        'F',
        1.0f,
        19,
        "sound cue grace"
    },
    {
        // spring particles (first set): the per-call damp, gravity and flicker step, only on pulse frames
        "FUN_10023630",
        "83 ec 3c 53 55 56 57 8b f9 33 c0 8b 74 24 5c 33 db 8b 4f 42 66 8b 5f 5a 66 8b 01 3b d8",
        0x4a,
        'K',
        6,
        0x123,
        "spring particles 1"
    },
    {
        // spring particles (second set): the same step, only on pulse frames
        "FUN_10023630",
        nullptr,
        0x160,
        'K',
        6,
        0x236,
        "spring particles 2"
    },
    {
        // window fade (conquest and map windows): the alpha moves one step (+0xa4, 16) toward its target per call, only
        // on pulse frames; the first step from rest runs on any frame (guard +0xa6): later in the same call the map's
        // marker walk runs only while the alpha is 0, and a map close frees the marker array and starts the fade
        // without clearing the walk's pointer and count, so a skipped first step would let the walk write into freed
        // memory
        "FUN_101eebd0",
        "83 ec 18 56 6a ff 6a 04 68 9a 00 00 00 6a 26 8b f1 e8 ?? ?? ?? ?? 83 c4 10 84 c0 74 06 80 4e 15 02",
        0x90,
        'K',
        7,
        0xf4,
        "window fade",
        0xa6
    },
    {
        // head look: the gaze weight rises 0.04 per drawn frame toward 1 (25 frames to turn the head), the step times
        // step/2
        "FUN_100d59d0",
        "83 ec 64 53 56 8b f1 57 8d 8e 74 06 00 00 e8 ?? ?? ?? ?? 8b 18 85 db 0f 84",
        0x2e8,
        'X',
        10,
        0,
        "head look rise"
    },
    {
        // head look: the gaze weight falls 0.04 per drawn frame with no target, the step times step/2
        "FUN_100d59d0",
        nullptr,
        0x324,
        'X',
        10,
        0,
        "head look fall"
    },
    {
        // the compass's two-sided bar: the same 0.15 ease per draw as the HP/MP bars, only on pulse frames
        "FUN_101caf60",
        "8b 4c 24 1c 53 56 8b 74 24 28 8a 06 3a c8 75 10 81 e1 ff 00 00 00",
        0x9b,
        'Q',
        6,
        0xb8,
        "compass bar"
    },
    {
        // HP/MP bars: the shown level eases 0.15 of the gap toward the target per draw (snapping under 7), only on
        // pulse frames; the callers ignore the return
        "FUN_101caa30",
        "51 8b 4c 24 18 53 56 57 8b 7c 24 28 8b f1 8a 07 3a c8 75 22 81 e6 ff 00 00 00",
        0xca,
        'K',
        8,
        0xef,
        "HP/MP bars"
    },
    {
        // Mog House fade-in: the item window re-initialised and a menu pushed when the fade timer equals its start
        // 0xb4, which the stream's tick-less frames leave it at; the test runs only on frames with a tick
        "FUN_101d4f40",
        "83 ec 08 53 56 8b f1 e8 ?? ?? ?? ?? 8a d8 8b ce 88 5c 24 0b e8 ?? ?? ?? ?? 84 c0 75 08 84 db",
        0xe7,
        'T',
        7,
        0x10d,
        "Mog House fade-in"
    },
    {
        // Mog House: the 20-call hold before the zone-in completes (+0x18), counted down only on pulse frames (the
        // stub's test leaves the flags for the je)
        "FUN_101d4550",
        "56 57 8b f1 8b 0d ?? ?? ?? ?? 68 ?? ?? ?? ?? e8 ?? ?? "
        "?? ?? e8 ?? ?? ?? ?? 8b f8 66 85 ff 74 1d 25 ff ff 00 00",
        0xf6,
        'K',
        5,
        0x101,
        "Mog House zone-in hold"
    },
    {
        // help timer: the 300-call countdown that re-shows the help message, only on pulse frames
        "FUN_10139f70",
        "8b 41 0c c7 41 14 00 00 00 00 85 c0 c6 41 18 01 75 0e",
        0x12,
        'K',
        7,
        0x2d,
        "help timer countdown"
    },
    {
        // help timer: the 90-call hold before the timer's message returns over another help text (3 s natively), only
        // on pulse frames
        "FUN_10139f70",
        nullptr,
        0x20,
        'K',
        6,
        0x2d,
        "help timer hold"
    },
    {
        // Mog House furniture blink: the pulse count drops when the brightness equals 0x80, which the stream's
        // tick-less frames leave it at; the drop runs only on frames with a tick
        "FUN_101ce430",
        "56 8b f1 66 83 7e 28 00 0f 84 ?? ?? ?? ?? e8 ?? ?? ?? ?? 85 c0 "
        "0f 84 ?? ?? ?? ?? e8 ?? ?? ?? ?? e8 ?? ?? ?? ?? 66 0f af 46 26",
        0x69,
        'T',
        5,
        0x6e,
        "Mog House furniture blink"
    },
    {
        // menu item: the 2-call pressed flash (+0x28), counted down only on pulse frames (the stub's compare leaves the
        // flags for the jg after it)
        "FUN_10119aa0",
        "83 ec 28 53 55 56 57 8b f9 33 db 39 5f 0c 0f 84 ?? ?? ?? ?? 66 8b 47 28 66 3b c3 7e 1b",
        0x1d,
        'K',
        8,
        0x38,
        "menu item flash"
    },
    {
        // deferred command reply: one message of the 17-entry listing per call, only on pulse frames (the caller
        // ignores the return)
        "FUN_10077e00",
        "33 c0 83 ec 54 a0 ?? ?? ?? ?? 33 d2 c1 e0 02 53 56 66 8b 90 ?? ?? ?? ?? 33 db 66 8b 98 ?? ?? ?? ?? 33 f6",
        0xa,
        'K',
        5,
        0xd3,
        "deferred command reply"
    },
    {
        // strafe: the 2-call front hold after a direct right-left flip, counted down only on pulse frames (the sector
        // is still forced to front every frame)
        "FUN_100a7aa0",
        "81 ec 88 00 00 00 56 57 8b f1 e8 ?? ?? ?? ?? 8b 0d ?? ?? ?? ?? d9 5c 24 20 e8 ?? ?? ?? ??",
        0x3a1,
        'D',
        12,
        2,
        "strafe front hold"
    },
    {
        "FUN_10021040",
        "a0 ?? ?? ?? ?? 83 ec 24 84 c0 53 8b d9 0f 84 ?? ?? ?? ??",
        0x87,
        'P',
        0.125f,
        0,
        "first-person eye follow 1"
    },
    { "FUN_10021040", nullptr, 0x109, 'P', 0.125f, 0, "first-person eye follow 2" },
    { "FUN_1002ab90", "81 ec 10 01 00 00 53 55 56 8d 84 24 8c 00 00 00", 0x111, 'P', 0.03125f, 2, "head look-at" },
    { "FUN_100c46b0", "83 ec 24 53 55 56 8b f1 e8 ?? ?? ?? ?? 8a d8", 0x115, 'P', 0.125f, 0, "smoothed rotation" },
    { "FUN_10020ad0", "a0 ?? ?? ?? ?? 81 ec ac 00 00 00 84 c0 56", 0x41c, 'F', 0.25f, 4, "first-person look pitch" },
    { "FUN_10020ad0", nullptr, 0x43e, 'F', 0.25f, 4, "first-person look yaw" },
    { "FUN_101875b0", "a1 ?? ?? ?? ?? 81 ec b8 00 00 00 8b 80 c8 01 00 00", 0x7d0, 'P', 0.1f, 5, "sun/moon light 1" },
    { "FUN_101875b0", nullptr, 0x813, 'P', 0.1f, 5, "sun/moon light 2" },
    { "FUN_101875b0", nullptr, 0x865, 'P', 0.1f, 5, "sun/moon light 3" },
    { "FUN_101875b0", nullptr, 0x886, 'P', 0.7f, 6, "sun/moon decay 1" },
    { "FUN_101875b0", nullptr, 0x8b8, 'P', 0.1f, 5, "sun/moon light 4" },
    { "FUN_101875b0", nullptr, 0x8fb, 'P', 0.1f, 5, "sun/moon light 5" },
    { "FUN_101875b0", nullptr, 0x94d, 'P', 0.1f, 5, "sun/moon light 6" },
    { "FUN_101875b0", nullptr, 0x968, 'P', 0.7f, 6, "sun/moon decay 2" },
    {
        "FUN_10162570",
        "a1 ?? ?? ?? ?? 83 ec 24 55 56 8b f1 8a 48 08 84 c9 0f 84 ?? ?? ?? ?? 8b 16",
        0x33c,
        'C',
        0.0f,
        0,
        "chat-log frame height ramp"
    },
    // the 12-cell grid window's draw
    {
        "FUN_101fdbe0",
        "51 57 8b f9 8a 47 16 84 c0 0f 84 ?? ?? ?? ?? 66 8b 47 30 66 85 c0 74 68",
        0x85,
        'H',
        0.0f,
        0,
        "grid window cursor bob (x)"
    },
    { "FUN_101fdbe0", nullptr, 0xa3, 'G', 0.0f, 0, "grid window cursor bob (y)" },
    {
        "FUN_100c6290",
        "81 ec 74 02 00 00 53 56 8b f1 e8 ?? ?? ?? ??",
        0xd30,
        'F',
        0.01f,
        9,
        "move floor before the motion dispatch"
    },
    { "FUN_100c6290", nullptr, 0x7ec, 'F', 0.01f, 9, "turned-toward-travel floor 1" },
    { "FUN_100c6290", nullptr, 0x812, 'F', 0.01f, 9, "turned-toward-travel floor 2" },
    { "FUN_100c6290", nullptr, 0x838, 'F', 0.01f, 9, "turned-toward-travel floor 3" },
    {
        "FUN_100c87f0",
        "83 ec 08 56 8b f1 c7 44 24 04 00 00 00 00 8b 06 ff 90 04 03 00 00 84 c0",
        0x144,
        'F',
        0.0001f,
        10,
        "motion speed ratio floor"
    },
    { "FUN_100c87f0", nullptr, 0x206, 'F', 0.75f, 8, "actor motion speed ease (keep)" },
    { "FUN_100c87f0", nullptr, 0x20e, 'F', 0.25f, 4, "actor motion speed ease (new)" },
    {
        // menu frame position ease x (per call)
        "FUN_101173c0",
        "83 ec 08 56 8b f1 8d 4e 14 e8 ?? ?? ?? ?? 85 c0 89 44 24 04 0f 84 ?? ?? ?? ??",
        0xeb,
        'F',
        0.5555556f,
        7,
        "menu frame position ease x"
    },
    // menu frame position ease y (per call)
    { "FUN_101173c0", nullptr, 0x14a, 'F', 0.5555556f, 7, "menu frame position ease y" },
    {
        // scripted turn: the rate per call, scaled by the step above 60 fps (yaw add)
        "FUN_100c6290",
        "81 ec 74 02 00 00 53 56 8b f1 e8 ?? ?? ?? ??",
        0x313,
        'M',
        0,
        0,
        "scripted turn yaw add"
    },
    // scripted turn: the rate (sign test)
    { "FUN_100c6290", nullptr, 0x369, 'M', 0, 0, "scripted turn sign test" },
    // scripted turn: the rate taken off the remaining angle
    { "FUN_100c6290", nullptr, 0x375, 'M', 0, 0, "scripted turn remaining angle" },
    // scripted turn: the rate (final add)
    { "FUN_100c6290", nullptr, 0x397, 'M', 0, 0, "scripted turn final add" },
    {
        // menu cursor glide: half the remaining distance per call, only on frames with a tick
        "FUN_10125200",
        "83 ec 1c 53 56 8b f1 57 b9 ?? ?? ?? ?? e8 ?? ?? ?? ?? 84 c0 8b ce 74 12",
        0xfa,
        'K',
        6,
        0x131,
        "menu cursor glide"
    },
    {
        // fishing: the 30-call cycle that resends four resources, counted only on frames with a tick
        "FUN_10089f20",
        "56 8b f1 8b 8e 3c 01 00 00 f7 c1 00 f0 03 00 74 6e 8b c1 25 00 f0 ff ff",
        0x11,
        'K',
        7,
        0x7f,
        "fishing resend cycle"
    },
    {
        // footstep hold: the two-call mute after an actor reappears, counted only on frames with a tick
        "FUN_100d4a80",
        "83 ec 7c 56 8b f1 8b 06 ff 90 60 02 00 00 84 c0 0f 85 ?? ?? ?? ?? 8b 46 70",
        0x427,
        'K',
        8,
        0x7fc,
        "footstep hold"
    },
    {
        // weapon after-image trail: the per-call shrink and fade of its points runs only on frames with a tick
        "FUN_1001bbb0",
        "81 ec a4 00 00 00 53 55 56 8b f1 57 8b 86 c0 14 00 00 85 c0 74 04 8b 28",
        0x334,
        'J',
        5,
        0,
        "weapon after-image trail"
    },
    {
        // camera task: the attach-matrix blend by a resource byte per call, the fraction raised to step/2
        "FUN_1003d150",
        "83 ec 30 a1 ?? ?? ?? ?? 53 56 8b f1 57 d9 46 78 d8 a0 b0 0e 00 00 d9 56 78",
        0x3d,
        'W',
        0.00392156886f,
        0,
        "camera task matrix blend"
    },
    {
        // effect attach matrix: the element's matrix eased toward the fresh one by a record byte per call, the fraction
        // raised to step/2
        "FUN_10053bb0",
        "83 ec 20 53 8b 5c 24 28 56 8b f1 8b 43 04 c7 44 24 0c 00 00 00 00 c1 e8 02 25 ff 00 00 00 57",
        0x3a,
        'W',
        0.00392156886f,
        0,
        "effect attach matrix"
    },
    {
        // standing actor: the 121-call ground re-check cadence, counted only on pulse frames
        "FUN_100a4df0",
        "81 ec a4 00 00 00 55 56 8b f1 c6 44 24 0f 01 c6 44 24 0e 01 c6 44 24 0d 00 e8 ?? ?? ?? ?? 84 c0",
        0x52d,
        'K',
        6,
        0x642,
        "standing actor ground re-check"
    },
    {
        // the controlled actor's fall: the distance fallen a call (+0xf4) is added to the height once a call, the add
        // times step/2
        "FUN_100a4df0",
        nullptr,
        0x3a7,
        'X',
        10,
        0,
        "controlled actor fall"
    },
    {
        // the actors' moved-this-frame test: the 0.02-unit move a frame that sets +0xf8, by which the position packet
        // counts a mover's ticks, times step/2
        "FUN_100a5710",
        "81 ec 8c 00 00 00 56 8b f1 e8 ?? ?? ?? ?? d9 5c 24 24 8b ce e8 ?? ?? ?? ?? 84 c0 88 44 24 07 "
        "0f 85 ?? ?? ?? ?? 57 8d be d4 00 00 00",
        0x3b9,
        'F',
        0.02f,
        21,
        "moved-this-frame test"
    },
    {
        // menu window: the 3-frame input hold after opening (+0x56), counted down only on pulse frames
        "FUN_10117670",
        "83 ec 24 53 55 56 57 8b e9 e8 ?? ?? ?? ?? 66 8b 45 56 33 ff 66 3b c7 7e 05",
        0x19,
        'K',
        5,
        0x1e,
        "menu window input hold"
    },
    {
        // environment flicker: the level decays 0.01 per call while the flicker is off, times step/2
        "FUN_101888e0",
        "51 56 8b f1 e8 ?? ?? ?? ?? d8 ae 44 01 00 00 d9 96 44 01 00 00 d8 1d ?? ?? ?? ?? df e0 f6 c4 05 7a 34",
        0x8f,
        'F',
        0.01f,
        9,
        "environment flicker decay"
    },
    {
        // environment flicker: the level re-rolled from rand() per call while the flicker is on, only on pulse frames
        "FUN_101888e0",
        nullptr,
        0x65,
        'K',
        7,
        0x86,
        "environment flicker re-roll"
    },
    {
        // network clock: the server-time correction applies only on a call more than 20 ms after the previous one,
        // which never happens above 50 fps; the gate becomes 0 ms (the clamp to the elapsed time stays, so at 30 fps
        // nothing changes)
        "FUN_100dbde0",
        "56 57 e8 ?? ?? ?? ?? 8b 3d ?? ?? ?? ?? 8b f0 56 8b 07 50 6a ff e8 ?? ?? ?? ??",
        0x36,
        'B',
        0x14,
        0,
        "network clock correction"
    },
    {
        // dancer walk camera ease (1/8 per loop pass; the loop runs once a frame above 60 fps)
        "FUN_1024e130",
        "81 ec e8 00 00 00 8d 84 24 b4 00 00 00 56 50 e8 ?? ?? ?? ?? 8b 84 24 bc 00 00 00",
        0x17e,
        'P',
        0.125f,
        0,
        "dancer walk camera ease"
    },
    // engine camera distance key: 1.4 per call while held
    { "FUN_1024e130", nullptr, 0xd7, 'F', 1.4f, 12, "engine camera distance key (out)" },
    {
        // engine camera distance key: the zoom-in mirror of the one above
        "FUN_1024e130",
        nullptr,
        0xa4,
        'F',
        1.4f,
        12,
        "engine camera distance key (in)"
    },
    {
        // Mog House furniture spin: 3 degrees per call
        "FUN_101ce1d0",
        "83 ec 20 56 8b f1 e8 ?? ?? ?? ?? 85 c0 75 07 32 c0 5e 83 c4 20 c3 8b ce",
        0x7c,
        'F',
        0.0523598678f,
        13,
        "Mog House furniture spin"
    },
    {
        // dancer first-person look: yaw chases the stick by 6 degrees per call (down)
        "FUN_1024d7f0",
        "83 ec 38 8d 44 24 0c 56 50 e8 ?? ?? ?? ?? 8b 44 24 14 8b 74 24 44 83 c4 04",
        0xa2,
        'F',
        0.104719758f,
        14,
        "dancer look yaw (down)"
    },
    // dancer first-person look: yaw (up)
    { "FUN_1024d7f0", nullptr, 0xaa, 'F', 0.104719758f, 14, "dancer look yaw (up)" },
    // dancer first-person look: pitch (down)
    { "FUN_1024d7f0", nullptr, 0x158, 'F', 0.104719758f, 14, "dancer look pitch (down)" },
    // dancer first-person look: pitch (up)
    { "FUN_1024d7f0", nullptr, 0x160, 'F', 0.104719758f, 14, "dancer look pitch (up)" },
    {
        // job point request (0xbf): the 30-call wait after one is confirmed, before the next may be asked (one count,
        // which two menus' updates count down), only on pulse frames: this entry is the first menu's count-down. The
        // first call's displacement is in the signature: this function, the next entry's and a third (whose count
        // nothing sets) are the same bytes but for displacements and addresses.
        "FUN_1014a290",
        "56 e8 aa ff ff ff 8b f0 8a 44 24 08 84 c0 74 53 a1 ?? ?? ?? ?? 85 f6 66 c7 40 2a 0c 00 7e 29",
        0x5c,
        'K',
        7,
        0x63,
        "job point request wait 1"
    },
    {
        // job point request (0xbf): the same wait, as the second menu (`jbpcat`) counts it down
        "FUN_1014a870",
        "56 e8 5a 0b 00 00 8b f0 8a 44 24 08 84 c0 74 53 a1 ?? ?? ?? ?? 85 f6 66 c7 40 2a 0c 00 7e 29",
        0x5c,
        'K',
        7,
        0x63,
        "job point request wait 2"
    },
    {
        // Status window of the menu `mp_stat` (opened in place of `persona` while playing a monster): the same 21 calls
        // between two tries of the same request, counted only on pulse frames
        "FUN_10144b40",
        "53 56 8b f1 b3 01 8a 46 20 84 c0 75 4c",
        0xd,
        'K',
        8,
        0x59,
        "Status window wait (monster)"
    },
    {
        // Status window (menu `persona`): the 21 calls between two tries of its request (0x61, up to 12 tries, each
        // refused within a second of the last one sent), counted only on pulse frames (the stub leaves the flags for
        // the jns)
        "FUN_10146ed0",
        "53 56 8b f1 b3 01 8a 46 1e 84 c0 75 4c",
        0xd,
        'K',
        8,
        0x59,
        "Status window wait"
    },
    {
        // Unity chat setting (Status, Unity, Unity Info; the window `quest00`): the choice is recorded as sent, and the
        // 30-call hold begun, only when its request (0x118) was queued; one the packet queue refused (within a second
        // of the last sent) is asked again on the next call
        "FUN_1022fdf0",
        "56 8b f1 8a 46 6f 84 c0 77 2e 33 c0 8a 46 6e 25 01 00 00 80 79 "
        "05 48 83 c8 fe 40 8a 4e 6d 88 46 6e 3a c8 74 13 50 e8",
        0x2b,
        'R',
        13,
        0,
        "Unity chat setting"
    },
};
constexpr int kSmoothSiteCount = sizeof(smooth_sites_) / sizeof(smooth_sites_[0]);
// kind 'X': the block's original bytes, the stub's bytes (ending in ret) with the address of lagb_scale_factor patched
// at addr_at; [esp+disp] operands are written +4 for the return address
struct ScaledBlockStub {
    const char* function;
    std::uint32_t offset;
    int original_length;
    std::uint8_t original[12];
    int stub_length;
    std::uint8_t stub[24];
    int address_at;
};
static const ScaledBlockStub kScaledBlockStubs[] = {
    // fld [esp+0xc]; fadd [ebx+0xbc]  ->  fld [esp+0x10]; fmul [lsf]; fadd [ebx+0xbc]; ret
    {
        "FUN_100d59d0",
        0x2e8,
        10,
        { 0xd9, 0x44, 0x24, 0x0c, 0xd8, 0x83, 0xbc, 0x00, 0x00, 0x00 },
        17,
        { 0xd9, 0x44, 0x24, 0x10, 0xd8, 0x0d, 0, 0, 0, 0, 0xd8, 0x83, 0xbc, 0x00, 0x00, 0x00, 0xc3 },
        6
    },
    // fld [ebx+0xbc]; fsub [esp+0xc]  ->  fld [ebx+0xbc]; fld [esp+0x10]; fmul [lsf]; fsubp st(1),st; ret
    {
        "FUN_100d59d0",
        0x324,
        10,
        { 0xd9, 0x83, 0xbc, 0x00, 0x00, 0x00, 0xd8, 0x64, 0x24, 0x0c },
        19,
        { 0xd9, 0x83, 0xbc, 0x00, 0x00, 0x00, 0xd9, 0x44, 0x24, 0x10, 0xd8, 0x0d, 0, 0, 0, 0, 0xde, 0xe9, 0xc3 },
        12
    },
    // fld [esp+0x1c]; fadd [esi+0xf4]  ->  fld [esi+0xf4]; fmul [lsf]; fadd [esp+0x20]; ret
    {
        "FUN_100a4df0",
        0x3a7,
        10,
        { 0xd9, 0x44, 0x24, 0x1c, 0xd8, 0x86, 0xf4, 0x00, 0x00, 0x00 },
        17,
        { 0xd9, 0x86, 0xf4, 0x00, 0x00, 0x00, 0xd8, 0x0d, 0, 0, 0, 0, 0xd8, 0x44, 0x24, 0x20, 0xc3 },
        8
    },
};
const ScaledBlockStub* scaled_block_stub_for(const SmoothSite& site) {
    for (const ScaledBlockStub& stub : kScaledBlockStubs) {
        if (std::strcmp(stub.function, site.function) == 0 && stub.offset == site.offset) {
            return &stub;
        }
    }
    return nullptr;
}
// how a stub that displaced a block longer than its call leaves: the return address dropped without touching the
// flags, then a jump to the instruction after the block. A `ret` would land on the site's sixth byte, which holds
// the block's own leftover bytes between the two writes of an install and of a removal, and a thread arriving
// there would run them as an instruction
std::uint8_t* smooth_stub_leave(std::uint8_t* out, std::uint8_t* past) {
    // lea esp, [esp+4]
    *out++ = 0x8d;
    *out++ = 0x64;
    *out++ = 0x24;
    *out++ = 0x04;
    // jmp past
    *out++ = kX86JumpRelative;
    std::int32_t relative = static_cast<std::int32_t>(past - (out + kDisplacementBytes));
    std::memcpy(out, &relative, sizeof(relative));
    out += sizeof(relative);
    return out;
}
// in place of `push imm32`: push the slot's value, eax and the flags as they were
std::uint8_t* smooth_push_stub(const SmoothSite& site) {
    constexpr std::size_t kStubBytes = 14;
    std::uint8_t* stub = code_allocate(kStubBytes);
    if (!stub) {
        return nullptr;
    }
    std::uint8_t* out = stub;
    std::uint32_t slot_address = reinterpret_cast<std::uint32_t>(&lagb_smooth[site.slot]);
    // push eax; mov eax, [slot]
    *out++ = 0x50;
    *out++ = 0xa1;
    std::memcpy(out, &slot_address, sizeof(slot_address));
    out += sizeof(slot_address);
    // xchg eax, [esp+4]: the value takes the return address's slot, eax gets the return address
    *out++ = 0x87;
    *out++ = 0x44;
    *out++ = 0x24;
    *out++ = 0x04;
    // xchg eax, [esp]: the return address takes the saved eax's slot, eax is restored
    *out++ = 0x87;
    *out++ = 0x04;
    *out++ = 0x24;
    *out++ = 0xc3;  // ret: back after the push, the value on the stack
    FlushInstructionCache(GetCurrentProcess(), stub, kStubBytes);
    return stub;
}
// in place of `call ramp`: the same three arguments and the window (esi, the caller's `this`) as a fourth, to
// smooth_ramp_hook
std::uint8_t* smooth_ramp_call_stub() {
    constexpr std::size_t kStubBytes = 32;
    constexpr int kRampArguments = 3;
    std::uint8_t* stub = code_allocate(kStubBytes);
    if (!stub) {
        return nullptr;
    }
    std::uint8_t* out = stub;
    *out++ = 0x56;  // push esi (the window keys the residual)
    // push dword [esp+0x10] x3: phase, target, current (each push moves the next into the same slot)
    for (int argument = 0; argument < kRampArguments; ++argument) {
        *out++ = 0xff;
        *out++ = 0x74;
        *out++ = 0x24;
        *out++ = 0x10;
    }
    // call smooth_ramp_hook(current, target, phase, self)
    *out++ = kX86CallRelative;
    std::int32_t relative = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(&smooth_ramp_hook) - reinterpret_cast<std::uintptr_t>(
            out + kDisplacementBytes));
    std::memcpy(out, &relative, sizeof(relative));
    out += sizeof(relative);
    // add esp, 0x10
    *out++ = 0x83;
    *out++ = 0xc4;
    *out++ = 0x10;
    *out++ = 0xc3;  // ret to the caller's `mov edi, eax; add esp, 0xc`
    FlushInstructionCache(GetCurrentProcess(), stub, kStubBytes);
    return stub;
}
// the grid window cursor's adds (`add word [edi+0x1a], 2` / `add word [edi+0x1c], cx; mov ax, [edi+0x1c]`; edi
// is the window): the add only on a pulse frame; the instruction after it sets the flags the caller tests
std::uint8_t* smooth_pulse_add_stub(const SmoothSite& site) {
    constexpr std::size_t kStubBytes = 32;
    std::uint8_t* stub = code_allocate(kStubBytes);
    if (!stub) {
        return nullptr;
    }
    std::uint8_t* out = stub;
    std::uint32_t pulse_address = reinterpret_cast<std::uint32_t>(&lagb_pulse);
    // cmp byte [lagb_pulse], 0
    *out++ = 0x80;
    *out++ = 0x3d;
    std::memcpy(out, &pulse_address, sizeof(pulse_address));
    out += sizeof(pulse_address);
    *out++ = 0x00;
    // je past the add
    *out++ = 0x74;
    *out++ = site.kind == 'G' ? 0x05 : 0x04;
    // add word [edi+0x1a], 2
    if (site.kind == 'G') {
        *out++ = 0x66;
        *out++ = 0x83;
        *out++ = 0x47;
        *out++ = 0x1a;
        *out++ = 0x02;
    } else {
        // add word [edi+0x1c], cx; mov ax, word [edi+0x1c] (the mov runs either way)
        *out++ = 0x66;
        *out++ = 0x01;
        *out++ = 0x4f;
        *out++ = 0x1c;
        *out++ = 0x66;
        *out++ = 0x8b;
        *out++ = 0x47;
        *out++ = 0x1c;
    }
    *out++ = 0xc3;
    FlushInstructionCache(GetCurrentProcess(), stub, kStubBytes);
    return stub;
}
// in place of `fld dword [esi+0x874]`: the same load, times the scale factor (the fractional step above 60 fps,
// 1 below)
std::uint8_t* smooth_scaled_load_stub(std::uint8_t* at) {
    constexpr std::size_t kStubBytes = 32;
    std::uint8_t* stub = code_allocate(kStubBytes);
    if (!stub) {
        return nullptr;
    }
    std::uint8_t* out = stub;
    std::uint32_t factor_address = reinterpret_cast<std::uint32_t>(&lagb_scale_factor);
    // fld dword [esi+0x874]
    std::memcpy(out, at, kSmoothX87InstructionBytes);
    out += kSmoothX87InstructionBytes;
    // fmul dword [factor]
    *out++ = 0xd8;
    *out++ = 0x0d;
    std::memcpy(out, &factor_address, sizeof(factor_address));
    out += sizeof(factor_address);
    out = smooth_stub_leave(out, at + kSmoothX87InstructionBytes);
    FlushInstructionCache(GetCurrentProcess(), stub, kStubBytes);
    return stub;
}
// in place of the block's first c bytes (whole instructions): on a frame with no pulse ('K', 'Q') or no 60 Hz
// tick ('T') drop the return address and jump past the block (slot = the offset of the instruction after it);
// otherwise run the displaced instructions and return. 'Q': the block's last byte is an [esp+disp8]
// displacement, bumped by 4 inside the stub, where the return address sits above the caller's stack
std::uint8_t* smooth_gated_block_stub(const SmoothSite& site, std::uint8_t* at) {
    constexpr std::size_t kStubBytes = 48;
    constexpr int kReturnAddressBytes = 4;
    int block_bytes = static_cast<int>(site.constant);
    std::uint8_t* stub = code_allocate(kStubBytes);
    if (!stub) {
        return nullptr;
    }
    std::uint8_t* out = stub;
    std::uint32_t tick_byte_address = reinterpret_cast<std::uint32_t>(
        site.kind == 'T' ? &lagb_tick60_byte : &lagb_tick_byte);
    std::uint8_t* past = at - site.offset + site.slot;
    // guard: cmp word [esi+guard], 0; je run (over the 17 bytes of the pulse test, the add and the jmp): a block
    // whose first move from rest shuts a gate later code relies on runs that move on any frame
    if (site.guard) {
        *out++ = 0x66;
        *out++ = 0x83;
        *out++ = 0xbe;
        std::memcpy(out, &site.guard, sizeof(site.guard));
        out += sizeof(site.guard);
        *out++ = 0x00;
        *out++ = 0x74;
        *out++ = 0x11;
    }
    // cmp byte [tick], 0
    *out++ = 0x80;
    *out++ = 0x3d;
    std::memcpy(out, &tick_byte_address, sizeof(tick_byte_address));
    out += sizeof(tick_byte_address);
    *out++ = 0x00;
    // jne run
    *out++ = 0x75;
    *out++ = 0x08;
    // add esp, 4
    *out++ = 0x83;
    *out++ = 0xc4;
    *out++ = 0x04;
    // jmp past the block
    *out++ = kX86JumpRelative;
    std::int32_t relative = static_cast<std::int32_t>(past - (out + kDisplacementBytes));
    std::memcpy(out, &relative, sizeof(relative));
    out += sizeof(relative);
    // run: the displaced instructions ('Q': the esp displacement moved past the return address)
    std::memcpy(out, at, block_bytes);
    if (site.kind == 'Q') {
        out[block_bytes - 1] = static_cast<std::uint8_t>(out[block_bytes - 1] + kReturnAddressBytes);
    }
    out += block_bytes;
    out = smooth_stub_leave(out, at + block_bytes);
    FlushInstructionCache(GetCurrentProcess(), stub, kStubBytes);
    return stub;
}
// kind 'R', the Unity chat setting's record of the request its window (`quest00`) has just made (the request answers
// in al: 1 queued, 0 refused by the packet queue): mov al, [esi+0x6e]; add esp, 4; mov [esi+0x6d], al; mov byte
// [esi+0x6f], 0x1e
const std::uint8_t kSentRecordBytes[13] = {
    0x8a, 0x46, 0x6e, 0x83, 0xc4, 0x04, 0x88, 0x46, 0x6d, 0xc6, 0x46, 0x6f, 0x1e
};
// in place of those bytes: the choice is recorded as sent (+0x6d) and the hold armed (+0x6f) only when the request was
// queued, so a refused one is asked again on the next call; the request's argument leaves the stack either way
std::uint8_t* smooth_sent_record_stub(std::uint8_t* at) {
    constexpr std::size_t kStubBytes = 32;
    static const std::uint8_t kRecordWhenQueued[] = {
        // test al, al; je over the record's 10 bytes
        0x84, 0xc0, 0x74, 0x0a,
        // mov al, [esi+0x6e]; mov [esi+0x6d], al; mov byte [esi+0x6f], 0x1e
        0x8a, 0x46, 0x6e, 0x88, 0x46, 0x6d, 0xc6, 0x46, 0x6f, 0x1e,
        // lea esp, [esp+4]: the stub's return address goes here, the request's argument in the leave below
        0x8d, 0x64, 0x24, 0x04
    };
    std::uint8_t* stub = code_allocate(kStubBytes);
    if (!stub) {
        return nullptr;
    }
    std::memcpy(stub, kRecordWhenQueued, sizeof(kRecordWhenQueued));
    smooth_stub_leave(stub + sizeof(kRecordWhenQueued), at + sizeof(kSentRecordBytes));
    FlushInstructionCache(GetCurrentProcess(), stub, kStubBytes);
    return stub;
}
// a per-site stub from kScaledBlockStubs: the displaced block with the per-call amount multiplied by lagb_scale_factor
std::uint8_t* build_table_stub(const SmoothSite& site, std::uint8_t* at) {
    constexpr std::size_t kStubBytes = 32;
    const ScaledBlockStub* listed_stub = scaled_block_stub_for(site);
    if (!listed_stub) {
        return nullptr;
    }
    std::uint8_t* stub = code_allocate(kStubBytes);
    if (!stub) {
        return nullptr;
    }
    std::memcpy(stub, listed_stub->stub, static_cast<std::size_t>(listed_stub->stub_length));
    std::uint32_t factor_address = reinterpret_cast<std::uint32_t>(&lagb_scale_factor);
    std::memcpy(stub + listed_stub->address_at, &factor_address, sizeof(factor_address));
    // the table's trailing ret replaced
    smooth_stub_leave(stub + listed_stub->stub_length - 1, at + listed_stub->original_length);
    FlushInstructionCache(GetCurrentProcess(), stub, kStubBytes);
    return stub;
}
// in place of the block's first c bytes (whole instructions, position independent, esp untouched), the first
// `slot` of which are a decrement: on a frame with no pulse the decrement is skipped and the rest runs;
// otherwise all of it runs
std::uint8_t* smooth_pulse_decrement_stub(const SmoothSite& site, std::uint8_t* at) {
    constexpr std::size_t kStubBytes = 32;
    int block_bytes = static_cast<int>(site.constant);
    int decrement_bytes = static_cast<int>(site.slot);
    std::uint8_t* stub = code_allocate(kStubBytes);
    if (!stub) {
        return nullptr;
    }
    std::uint8_t* out = stub;
    std::uint32_t tick_byte_address = reinterpret_cast<std::uint32_t>(&lagb_tick_byte);
    // cmp byte [tick], 0
    *out++ = 0x80;
    *out++ = 0x3d;
    std::memcpy(out, &tick_byte_address, sizeof(tick_byte_address));
    out += sizeof(tick_byte_address);
    *out++ = 0x00;
    // je past the decrement
    *out++ = 0x74;
    *out++ = static_cast<std::uint8_t>(decrement_bytes);
    // the displaced instructions, the decrement first
    std::memcpy(out, at, static_cast<std::size_t>(block_bytes));
    out += block_bytes;
    out = smooth_stub_leave(out, at + block_bytes);
    FlushInstructionCache(GetCurrentProcess(), stub, kStubBytes);
    return stub;
}
// in place of `fmul dword [const]` that makes the blend fraction: the same multiply, then the fraction through
// smooth_blend_factor (st0 in, st0 out; eax, ecx and edx kept)
std::uint8_t* smooth_blend_stub(std::uint8_t* at) {
    constexpr std::size_t kStubBytes = 48;
    std::uint8_t* stub = code_allocate(kStubBytes);
    if (!stub) {
        return nullptr;
    }
    std::uint8_t* out = stub;
    // fmul dword [const]
    std::memcpy(out, at, kSmoothX87InstructionBytes);
    out += kSmoothX87InstructionBytes;
    // push eax; push edx; push ecx; sub esp,4; fstp dword [esp]
    *out++ = 0x50;
    *out++ = 0x52;
    *out++ = 0x51;
    *out++ = 0x83;
    *out++ = 0xec;
    *out++ = 0x04;
    *out++ = 0xd9;
    *out++ = 0x1c;
    *out++ = 0x24;
    // call smooth_blend_factor(weight): st0
    *out++ = kX86CallRelative;
    std::int32_t relative = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(&smooth_blend_factor) - reinterpret_cast<std::uintptr_t>(
            out + kDisplacementBytes));
    std::memcpy(out, &relative, sizeof(relative));
    out += sizeof(relative);
    // add esp,4; pop ecx; pop edx; pop eax
    *out++ = 0x83;
    *out++ = 0xc4;
    *out++ = 0x04;
    *out++ = 0x59;
    *out++ = 0x5a;
    *out++ = 0x58;
    out = smooth_stub_leave(out, at + kSmoothX87InstructionBytes);
    FlushInstructionCache(GetCurrentProcess(), stub, kStubBytes);
    return stub;
}
// in place of `call fn`: on a frame with a tick jump to fn (it returns to the site); otherwise return at once,
// the call skipped
std::uint8_t* smooth_pulse_call_stub(std::uint8_t* at) {
    constexpr std::size_t kStubBytes = 16;
    std::uint8_t* stub = code_allocate(kStubBytes);
    if (!stub) {
        return nullptr;
    }
    std::uint8_t* out = stub;
    std::uint32_t tick_byte_address = reinterpret_cast<std::uint32_t>(&lagb_tick_byte);
    std::int32_t call_relative;
    std::memcpy(&call_relative, at + 1, sizeof(call_relative));
    std::uint8_t* callee = at + kRelativeBranchBytes + call_relative;
    // cmp byte [tick], 0
    *out++ = 0x80;
    *out++ = 0x3d;
    std::memcpy(out, &tick_byte_address, sizeof(tick_byte_address));
    out += sizeof(tick_byte_address);
    *out++ = 0x00;
    // je skip
    *out++ = 0x74;
    *out++ = 0x05;
    // jmp callee
    *out++ = kX86JumpRelative;
    std::int32_t relative = static_cast<std::int32_t>(callee - (out + kDisplacementBytes));
    std::memcpy(out, &relative, sizeof(relative));
    out += sizeof(relative);
    *out++ = 0xc3;
    FlushInstructionCache(GetCurrentProcess(), stub, kStubBytes);
    return stub;
}
// the turn loops' entry, reached by a jump (no return address): ebp = the factor for the t on the stack, the
// lea the patch covered, and a jump to the instruction after the patch. A call's return into the patch would
// land mid-instruction once the bytes are restored (the lea spans +4..+9) while a thread is inside the stub;
// the jump back lands on a boundary
std::uint8_t* smooth_turn_loop_stub(std::uint8_t* at) {
    constexpr std::size_t kStubBytes = 48;
    std::uint8_t* stub = code_allocate(kStubBytes);
    if (!stub) {
        return nullptr;
    }
    std::uint8_t* out = stub;
    // pushfd; pushad: 36 bytes below the function's esp
    *out++ = 0x9c;
    *out++ = 0x60;
    // push dword [esp+0x34]: t, the function's [esp+0x10]
    *out++ = 0xff;
    *out++ = 0x74;
    *out++ = 0x24;
    *out++ = 0x34;
    // push dword [esp+0x3c]: the factor, the function's [esp+0x14] (one push later)
    *out++ = 0xff;
    *out++ = 0x74;
    *out++ = 0x24;
    *out++ = 0x3c;
    // call smooth_turn_loop_factor(factor, step): st(0)
    *out++ = kX86CallRelative;
    std::int32_t relative = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(&smooth_turn_loop_factor) - reinterpret_cast<std::uintptr_t>(
            out + kDisplacementBytes));
    std::memcpy(out, &relative, sizeof(relative));
    out += sizeof(relative);
    // add esp, 8
    *out++ = 0x83;
    *out++ = 0xc4;
    *out++ = 0x08;
    // fstp dword [esp+8]: pushad's ebp slot
    *out++ = 0xd9;
    *out++ = 0x5c;
    *out++ = 0x24;
    *out++ = 0x08;
    // popad; popfd
    *out++ = 0x61;
    *out++ = 0x9d;
    // lea edi, [esi+0x61c]
    *out++ = 0x8d;
    *out++ = 0xbe;
    *out++ = 0x1c;
    *out++ = 0x06;
    *out++ = 0x00;
    *out++ = 0x00;
    // jmp site+10
    *out++ = kX86JumpRelative;
    std::int32_t back_relative = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(at + kSmoothTurnLoopEntryBytes) - reinterpret_cast<std::uintptr_t>(
            out + kDisplacementBytes));
    std::memcpy(out, &back_relative, sizeof(back_relative));
    out += sizeof(back_relative);
    FlushInstructionCache(GetCurrentProcess(), stub, kStubBytes);
    return stub;
}
// built once per site: the stubs read addon globals and the site's own address, which hold for the DLL's life
std::uint8_t* smooth_stub(SmoothSite& site, std::uint8_t* at) {
    if (site.stub) {
        return site.stub;
    }
    if (site.kind == 'P') {
        site.stub = smooth_push_stub(site);
    } else if (site.kind == 'C') {
        site.stub = smooth_ramp_call_stub();
    } else if (site.kind == 'G' || site.kind == 'H') {
        site.stub = smooth_pulse_add_stub(site);
    } else if (site.kind == 'M') {
        site.stub = smooth_scaled_load_stub(at);
    } else if (site.kind == 'K' || site.kind == 'T' || site.kind == 'Q') {
        site.stub = smooth_gated_block_stub(site, at);
    } else if (site.kind == 'X') {
        site.stub = build_table_stub(site, at);
    } else if (site.kind == 'R') {
        site.stub = smooth_sent_record_stub(at);
    } else if (site.kind == 'D') {
        site.stub = smooth_pulse_decrement_stub(site, at);
    } else if (site.kind == 'W') {
        site.stub = smooth_blend_stub(at);
    } else if (site.kind == 'J') {
        site.stub = smooth_pulse_call_stub(at);
    } else if (site.kind == 'E') {
        site.stub = smooth_turn_loop_stub(at);
    }
    return site.stub;
}
// with truestep: every listed site, each checked against the bytes expected there; a miss is reported and left alone
void smooth_install() {
    constexpr std::size_t kSignatureCapacity = 64;  // room for the longest function signature of the table
    std::uint8_t* function = nullptr;
    bool function_under_other_hook = false;  // the function was found behind another add-on's entry hook
    const char* function_name = "";
    lagb_smooth_stats[kSmoothStatSitesPatched] = 0;
    lagb_smooth_stats[kSmoothStatSitesListed] = kSmoothSiteCount;
    for (int site_index = 0; site_index < kSmoothSiteCount; ++site_index) {
        SmoothSite& site = smooth_sites_[site_index];
        if (site.function_signature) {
            std::uint8_t pattern_bytes[kSignatureCapacity];
            bool pattern_mask[kSignatureCapacity];
            std::size_t pattern_length = parse_pattern(
                site.function_signature, pattern_bytes, pattern_mask, kSignatureCapacity);
            function = find_function(pattern_bytes, pattern_mask, pattern_length, &function_under_other_hook);
            function_name = site.function;
        }
        if (site.on) {
            ++lagb_smooth_stats[kSmoothStatSitesPatched];
            continue;
        }
        if (!function || std::strcmp(function_name, site.function) != 0) {
            engine_failure(kFailureMatch, site.what);
            continue;
        }
        // so near the start of a function another add-on has hooked, the client's code runs from that hook's copy
        if (function_under_other_hook && site.offset < kOtherHookReach) {
            engine_failure(kFailureOtherAddon, site.what);
            continue;
        }
        std::uint8_t* at = function + site.offset;
        std::uint32_t constant_bits;
        std::memcpy(&constant_bits, &site.constant, sizeof(constant_bits));
        // the bytes at the site must be the instruction its kind expects, with the constant where it has one
        bool ok = false;
        bool other_addon_number = false;  // the instruction is there, reading a number another add-on has given it
        if (site.kind == 'P') {
            // push imm32 (68), the constant its immediate
            std::uint32_t immediate;
            std::memcpy(&immediate, at + 1, sizeof(immediate));
            ok = at[0] == 0x68 && immediate == constant_bits;
        } else if (site.kind == 'F') {
            // fmul (d8 0d), fcomp (d8 1d), fadd (d8 05), fsub (d8 25) or fld (d9 05) of a dword [const]
            std::uint32_t constant_address;
            std::memcpy(&constant_address, at + kX87OperandOffset, sizeof(constant_address));
            const float* constant_at = reinterpret_cast<const float*>(constant_address);
            bool instruction = (at[0] == 0xd8 && (at[1] == 0x0d || at[1] == 0x1d || at[1] == 0x05 || at[1] == 0x25))
                || (at[0] == 0xd9 && at[1] == 0x05);
            bool readable = instruction && !IsBadReadPtr(constant_at, sizeof(float));
            ok = readable && *constant_at == site.constant;
            // the client's constants lie in its image: an operand that leads out of it is another add-on's number
            other_addon_number = readable && !ok && !in_client_image(constant_at);
        } else if (site.kind == 'E') {
            // mov ebp, [esp+0x14]; lea edi, [esi+0x61c]
            static const std::uint8_t loop_entry[kSmoothTurnLoopEntryBytes] = {
                0x8b, 0x6c, 0x24, 0x14, 0x8d, 0xbe, 0x1c, 0x06, 0x00, 0x00
            };
            ok = std::memcmp(at, loop_entry, sizeof(loop_entry)) == 0;
        } else if (site.kind == 'G') {
            // add word [edi+0x1a], 2
            static const std::uint8_t add_two[kRelativeBranchBytes] = { 0x66, 0x83, 0x47, 0x1a, 0x02 };
            ok = std::memcmp(at, add_two, sizeof(add_two)) == 0;
        } else if (site.kind == 'M') {
            // fld dword [esi+0x874]
            static const std::uint8_t load_rate[kSmoothX87InstructionBytes] = { 0xd9, 0x86, 0x74, 0x08, 0x00, 0x00 };
            ok = std::memcmp(at, load_rate, sizeof(load_rate)) == 0;
        } else if (site.kind == 'X') {
            const ScaledBlockStub* listed_stub = scaled_block_stub_for(site);
            ok = listed_stub
                && static_cast<int>(site.constant) == listed_stub->original_length
                && std::memcmp(at, listed_stub->original, static_cast<std::size_t>(listed_stub->original_length))
                    == 0;
        } else if (site.kind == 'K' || site.kind == 'D' || site.kind == 'T' || site.kind == 'Q') {
            // the displaced instructions, whole and as expected, per site
            struct ExpectedBlock {
                const char* function;
                std::uint32_t offset;
                int length;
                std::uint8_t bytes[12];
                // how many of the block's bytes are compared, 0: all. Fewer where the block ends in the address of
                // one of the client's variables, which is not a fixed value
                int compared = 0;
            };
            static const ExpectedBlock expected_blocks[] = {
                { "FUN_101eebd0", 0x90, 7, { 0x66, 0x8b, 0x86, 0xa6, 0x00, 0x00, 0x00 } },
                { "FUN_101caf60", 0x9b, 6, { 0x2b, 0xc2, 0x89, 0x44, 0x24, 0x28 } },
                { "FUN_101caa30", 0xca, 8, { 0x8b, 0xcb, 0x81, 0xe1, 0xff, 0x00, 0x00, 0x00 } },
                { "FUN_101d4f40", 0xe7, 7, { 0x81, 0x7e, 0x3c, 0xb4, 0x00, 0x00, 0x00 } },
                { "FUN_101d4550", 0xf6, 5, { 0x8b, 0x46, 0x18, 0x85, 0xc0 } },
                { "FUN_10139f70", 0x12, 7, { 0x8b, 0x41, 0x10, 0x48, 0x89, 0x41, 0x10 } },
                { "FUN_10139f70", 0x20, 6, { 0x48, 0x85, 0xc0, 0x89, 0x41, 0x0c } },
                { "FUN_101ce430", 0x69, 5, { 0x48, 0x66, 0x89, 0x46, 0x28 } },
                { "FUN_10119aa0", 0x1d, 8, { 0x48, 0x66, 0x3b, 0xc3, 0x66, 0x89, 0x47, 0x28 } },
                { "FUN_10077e00", 0xa, 5, { 0x33, 0xd2, 0xc1, 0xe0, 0x02 } },
                {
                    "FUN_100a7aa0",
                    0x3a1,
                    12,
                    { 0xfe, 0xc8, 0xc7, 0x86, 0x98, 0x05, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00 }
                },
                { "FUN_10023630", 0x4a, 6, { 0x8d, 0x46, 0xf4, 0x8d, 0x6e, 0xe8 } },
                { "FUN_10023630", 0x160, 6, { 0x8d, 0x6e, 0xf4, 0x8d, 0x5e, 0xe8 } },
                { "FUN_100a4df0", 0x52d, 6, { 0x8b, 0x8e, 0xf0, 0x05, 0x00, 0x00 } },
                { "FUN_10117670", 0x19, 5, { 0x48, 0x66, 0x89, 0x45, 0x56 } },
                { "FUN_101888e0", 0x65, 7, { 0x99, 0xf7, 0xbe, 0x3c, 0x01, 0x00, 0x00 } },
                { "FUN_10125200", 0xfa, 6, { 0x8b, 0x4e, 0x0c, 0x8b, 0x46, 0x04 } },
                { "FUN_10089f20", 0x11, 7, { 0x8b, 0xc1, 0x25, 0x00, 0xf0, 0xff, 0xff } },
                { "FUN_100d4a80", 0x427, 8, { 0x8b, 0xc8, 0x81, 0xe1, 0x00, 0x00, 0xf0, 0xff } },
                // mov al, [esi+0x21]; dec al; mov [esi+0x21], al
                { "FUN_10146ed0", 0xd, 8, { 0x8a, 0x46, 0x21, 0xfe, 0xc8, 0x88, 0x46, 0x21 } },
                // mov al, [esi+0x23]; dec al; mov [esi+0x23], al
                { "FUN_10144b40", 0xd, 8, { 0x8a, 0x46, 0x23, 0xfe, 0xc8, 0x88, 0x46, 0x23 } },
                // dec al; mov [count], al
                { "FUN_1014a290", 0x5c, 7, { 0xfe, 0xc8, 0xa2 }, 3 },
                { "FUN_1014a870", 0x5c, 7, { 0xfe, 0xc8, 0xa2 }, 3 }
            };
            for (const ExpectedBlock& expected : expected_blocks) {
                if (std::strcmp(expected.function, site.function) == 0 && expected.offset == site.offset) {
                    ok = static_cast<int>(site.constant) == expected.length
                        && std::memcmp(
                            at,
                            expected.bytes,
                            static_cast<std::size_t>(expected.compared ? expected.compared : expected.length)) == 0;
                }
            }
        } else if (site.kind == 'R') {
            ok = static_cast<std::size_t>(site.constant) == sizeof(kSentRecordBytes)
                && std::memcmp(at, kSentRecordBytes, sizeof(kSentRecordBytes)) == 0;
        } else if (site.kind == 'J') {
            // a call whose target can be read
            constexpr int kCalleeBytesRead = 16;
            std::int32_t displacement;
            std::memcpy(&displacement, at + 1, kDisplacementBytes);
            ok = at[0] == kX86CallRelative
                && !IsBadReadPtr(at + kRelativeBranchBytes + displacement, kCalleeBytesRead);
        } else if (site.kind == 'B') {
            // the immediate of `cmp eax, imm8` (83 f8 ib)
            ok = at[-2] == 0x83 && at[-1] == 0xf8 && at[0] == static_cast<std::uint8_t>(site.constant);
        } else if (site.kind == 'W') {
            // fmul dword [const]
            std::uint32_t constant_address;
            std::memcpy(&constant_address, at + kX87OperandOffset, sizeof(constant_address));
            const float* constant_at = reinterpret_cast<const float*>(constant_address);
            ok = at[0] == 0xd8
                && at[1] == 0x0d
                && !IsBadReadPtr(constant_at, sizeof(float))
                && *constant_at == site.constant;
        } else if (site.kind == 'H') {
            // add word [edi+0x1c], cx; mov ax, [edi+0x1c]
            static const std::uint8_t add_and_load[kSmoothCursorAddLoadBytes] = {
                0x66, 0x01, 0x4f, 0x1c, 0x66, 0x8b, 0x47, 0x1c
            };
            ok = std::memcmp(at, add_and_load, sizeof(add_and_load)) == 0;
        } else if (site.kind == 'C') {
            // a call of the ramp helper, known by its first bytes
            std::int32_t displacement;
            std::memcpy(&displacement, at + 1, kDisplacementBytes);
            std::uint8_t* callee = at + kRelativeBranchBytes + displacement;
            ok = at[0] == kX86CallRelative
                && !IsBadReadPtr(callee, sizeof(ramp_head_))
                && std::memcmp(callee, ramp_head_, sizeof(ramp_head_)) == 0;
            if (ok) {
                smooth_ramp_original_ = reinterpret_cast<SmoothRampFn>(callee);
            }
        }
        if (!ok) {
            engine_failure(other_addon_number ? kFailureOtherAddon : kFailureMatch, site.what);
            continue;
        }
        // the patch: 'B' a new immediate, 'F' the slot's address as the operand, every other kind a call of its stub
        // (the turn loop's entry a jump to it), the rest of what the site covers filled with nops
        std::uint8_t patch[kSmoothSiteBytesMost];
        std::size_t patch_bytes = 0;
        if (site.kind == 'B') {
            site.saved[0] = at[0];
            patch[0] = static_cast<std::uint8_t>(site.slot);
            patch_bytes = kSmoothCompareImmediateBytes;
        } else if (site.kind == 'F') {
            std::uint32_t slot_address = reinterpret_cast<std::uint32_t>(&lagb_smooth[site.slot]);
            at += kX87OperandOffset;
            std::memcpy(site.saved, at, kX87OperandBytes);
            std::memcpy(patch, &slot_address, kX87OperandBytes);
            patch_bytes = kX87OperandBytes;
        } else {
            std::uint8_t* stub = smooth_stub(site, at);
            if (!stub) {
                engine_failure(kFailureSetup, site.what);
                continue;
            }
            patch_bytes =
                site.kind == 'E' ? kSmoothTurnLoopEntryBytes
                : site.kind == 'H' ? kSmoothCursorAddLoadBytes
                : (site.kind == 'M' || site.kind == 'W') ? kSmoothX87InstructionBytes
                : (
                    site.kind == 'K'
                        || site.kind == 'D'
                        || site.kind == 'T'
                        || site.kind == 'Q'
                        || site.kind == 'X'
                        || site.kind == 'R'
                ) ? static_cast<std::size_t>(site.constant)
                : kRelativeBranchBytes;
            std::memcpy(site.saved, at, patch_bytes);
            patch[0] = site.kind == 'E' ? kX86JumpRelative : kX86CallRelative;
            std::int32_t displacement = static_cast<std::int32_t>(
                reinterpret_cast<std::uintptr_t>(stub) - (reinterpret_cast<std::uintptr_t>(at) + kRelativeBranchBytes));
            std::memcpy(patch + 1, &displacement, kDisplacementBytes);
            for (std::size_t index = kRelativeBranchBytes; index < patch_bytes; ++index) {
                patch[index] = kX86Nop;
            }
        }
        // the jump or call first: after an 'E' jump the tail is never reached; after the 'H' call the tail runs as the
        // original mov (its result is only read as ax) until the nops land
        bool wrote = patch_bytes > kRelativeBranchBytes ? (
            write_code(at, patch, kRelativeBranchBytes)
                && write_code(
                    at + kRelativeBranchBytes, patch + kRelativeBranchBytes, patch_bytes - kRelativeBranchBytes)
        ) : write_code(at, patch, patch_bytes);
        if (!wrote) {
            engine_failure(kFailureSetup, site.what);
            continue;
        }
        site.at = at;
        site.on = true;
        ++lagb_smooth_stats[kSmoothStatSitesPatched];
    }
}
// truestep off: every patched site's own bytes back, the last listed first. A site longer than its call or jump gets
// its tail back first, under the call or jump, and then those five bytes.
void smooth_remove() {
    for (int site_index = kSmoothSiteCount - 1; site_index >= 0; --site_index) {
        SmoothSite& site = smooth_sites_[site_index];
        if (!site.on) {
            continue;
        }
        if (
            site.kind == 'E'
                || site.kind == 'H'
                || site.kind == 'M'
                || site.kind == 'K'
                || site.kind == 'D'
                || site.kind == 'T'
                || site.kind == 'Q'
                || site.kind == 'X'
                || site.kind == 'R'
                || site.kind == 'W') {
            std::size_t patch_bytes =
                site.kind == 'E' ? kSmoothTurnLoopEntryBytes
                : (site.kind == 'M' || site.kind == 'W') ? kSmoothX87InstructionBytes
                : (
                    site.kind == 'K'
                        || site.kind == 'D'
                        || site.kind == 'T'
                        || site.kind == 'Q'
                        || site.kind == 'X'
                        || site.kind == 'R'
                ) ? static_cast<std::size_t>(site.constant)
                : kSmoothCursorAddLoadBytes;
            write_code(
                site.at + kRelativeBranchBytes, site.saved + kRelativeBranchBytes, patch_bytes - kRelativeBranchBytes);
            write_code(site.at, site.saved, kRelativeBranchBytes);
        } else {
            write_code(
                site.at,
                site.saved,
                site.kind == 'F' ? kX87OperandBytes
                : site.kind == 'B' ? kSmoothCompareImmediateBytes
                : kRelativeBranchBytes);
        }
        site.on = false;
    }
    lagb_smooth_stats[kSmoothStatSitesPatched] = 0;
    for (SmoothRampWindow& window : smooth_ramp_windows_) {
        window.self = nullptr;
        window.residual = 0.0f;
    }
}
// The chat input line's caret (FsTextInputDisplay::OnDrawPrimitive) counts its own draws in +0x20 of the window: hidden
// below 10, shown to 24, reset at 25, so 26 draws a period, 0.87 s at the client's 30 fps and a flicker above it. The
// creator keeps the window in a global; each frame the counter is set from the tick clock at the 30 fps pace, and the
// draw's own increment and reset are overwritten before they show. The lobby's two name-entry carets have the same
// shape but no global pointer and are left alone.
std::uint8_t** caret_window_ = nullptr;
}  // namespace
