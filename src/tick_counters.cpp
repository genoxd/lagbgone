// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the frame step (step.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "step.h"
namespace {
// ---- the other per-call counters, gated by the 30 Hz pulse -----------------------------------------------------
// Each hook runs the client's function and, on a frame without the 30 Hz pulse (pulse_frame: a frame whose ticks move
// the count of native 30 fps frames), puts the counter back if the call moved it by one, or does not run the call: the
// counter then advances once per pulse at any frame rate, as at the client's own 30 fps. Two hooks hand their call
// the 60 Hz tick instead (tick_frame): the effect colour step and the effect script seconds.
// Where reaching the bound acts in the same call, the undo is conditioned on the state the call left (unchanged step
// or case), so the action cannot fire twice. Not gated, after reading: the window list cursor (moved by key events) and
// the effect path's reference count (a release, not a countdown).
// undos applied per hook: [0] shutdown flush, [1] music case 2/7, [2] music case 4, [3] avatar fade, [4] mouse cursor,
// [5] watchdog, [6] start-up pause, [7] indicator ramps, [8] camera hold; [9] hooks installed (every install counted,
// reinstalls too), [10] effect colour steps seen as 0 ticks
extern "C" {
unsigned int lagb_tick_undo[kTickUndoCount] = {};  // see TickUndo (step.h)
}
// a tick hook put in (the core's tick_hook_install): lagb_tick_undo[kTickHooksInstalled], shown by `pol`
void entry_hook_counted() {
    ++lagb_tick_undo[kTickHooksInstalled];
}
const std::uint8_t kFlushSignature[] = {
    0x56, 0x8b, 0xf1, 0x0f, 0xbf, 0x46, 0x04, 0x83, 0xf8, 0x03, 0x77, 0x1d, 0xff, 0x24, 0x85, 0xcc, 0xcc, 0xcc, 0xcc,
    0x8b, 0xce, 0xe8
};
const std::uint8_t kMusicSignature[] = {
    0x51, 0x56, 0x8b, 0xf1, 0x57, 0x8b, 0x46, 0x38, 0x83, 0xf8, 0x08, 0x0f, 0x87, 0xcc, 0xcc, 0xcc, 0xcc, 0xff, 0x24,
    0x85
};
const std::uint8_t kFadeSignature[] = {
    0x83, 0xec, 0x10, 0x56, 0x8b, 0x74, 0x24, 0x18, 0x56, 0xc7, 0x44, 0x24, 0x08, 0x00, 0x00, 0x80, 0x3f, 0xc7, 0x44,
    0x24, 0x0c, 0x00, 0x00, 0x80
};
const std::uint8_t kMouseSignature[] = {
    0x83, 0xec, 0x54, 0x53, 0x55, 0x8b, 0xe9, 0x56, 0x57, 0x8a, 0x45, 0x4e, 0x84, 0xc0, 0x0f, 0x84, 0xcc, 0xcc, 0xcc,
    0xcc, 0x33, 0xc0, 0x33, 0xf6
};
const std::uint8_t kWatchdogSignature[] = {
    0x51, 0x56, 0x8b, 0xf1, 0x8b, 0x46, 0x0c, 0x83, 0xf8, 0xff, 0x74, 0x2b, 0x8d, 0x4c, 0x24, 0x04, 0x51, 0x50, 0xff,
    0x15
};
const std::uint8_t kStartupPauseSignature[] = {
    0x83, 0xec, 0x24, 0x57, 0x8b, 0xf9, 0x66, 0x8b, 0x4f, 0x04, 0x0f, 0xbf, 0xc1, 0x83, 0xf8, 0x03, 0x0f, 0x87, 0xcc,
    0xcc, 0xcc, 0xcc, 0xff, 0x24
};
const std::uint8_t kZoneSignature[] = {
    0x81, 0xec, 0x0c, 0x01, 0x00, 0x00, 0x53, 0x56, 0x57, 0x32, 0xdb, 0xe8, 0xcc, 0xcc, 0xcc, 0xcc, 0x8b, 0xb4, 0x24,
    0x1c, 0x01, 0x00, 0x00, 0x8b
};
// the effect colour increment: `mov eax,[effect world]` masked, `fld [eax+0xeb0]` the effect time step, the first
// increment times it, `call _ftol` masked
const std::uint8_t kEffectColourSignature[] = {
    0x51, 0x53, 0xa1, 0xcc, 0xcc, 0xcc, 0xcc, 0x55, 0x56, 0x57, 0x8b, 0x7c, 0x24, 0x18, 0xd9, 0x80, 0xb0, 0x0e, 0x00,
    0x00, 0x8b, 0xf1, 0x0f, 0xbf, 0x4f, 0x02, 0x89, 0x4c, 0x24, 0x18, 0xdb, 0x44, 0x24, 0x18, 0xd8, 0xc9, 0xe8, 0xcc,
    0xcc, 0xcc, 0xcc, 0x0f, 0xbf, 0x57, 0x04
};
// the effect world global, read from that function's third instruction before it is patched; the time step every effect
// routine reads is at +0xeb0 of the object
std::uint8_t** effect_world_ = nullptr;
constexpr int kEffectTimeStepOffset = 0xeb0;
// this frame carries a whole tick of the 60 Hz stream (tick_frame()): for code that acts on a value an `S` site moved
// and tests it for equality, which on a tick-less frame would fire again on the same value
extern "C" {
unsigned char lagb_tick60_byte = 1;
// this frame carries the 30 Hz pulse (pulse_frame()), for the stubs that gate call-counted code: the tag 0x64 handler,
// the glide, the trail, the fishing cycle, the footstep hold
unsigned char lagb_tick_byte = 1;
}
// the stubs' view of the frame: set at the pacing stub, which runs after Present and before the next frame's logic, so
// the bytes match the step that frame's `S` sites hand out (set at Present they would describe the step before it,
// and above 60 fps a 'T' site would compare on the wrong frame)
void tick_bytes_update() {
    lagb_tick_byte = pulse_frame() ? 1 : 0;
    lagb_tick60_byte = tick_frame() ? 1 : 0;
}
// half the step above 30 fps and 1 at or below it: a per-call amount times this keeps the native 30 fps pace
extern "C" {
float lagb_scale_factor = 1.0f;
}
// the input poll
const std::uint8_t kGamepadSignature[] = {
    0x81, 0xec, 0x90, 0x01, 0x00, 0x00, 0x53, 0x55, 0x56, 0x8b, 0xf1, 0x57, 0x89, 0x74, 0x24, 0x34, 0xe8, 0xcc, 0xcc,
    0xcc, 0xcc, 0xe8, 0xcc, 0xcc, 0xcc, 0xcc
};
// `fld [ecx+0xeac]; ret`, the effect world's frame time in seconds, with its neighbour
const std::uint8_t kEffectSecondsSignature[] = {
    0xd9, 0x81, 0xac, 0x0e, 0x00, 0x00, 0xc3, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0xa1, 0xcc, 0xcc,
    0xcc, 0xcc, 0x8b, 0x09, 0x8b, 0x90, 0x90, 0x0a, 0x00, 0x00
};
// the mouse-wheel zoom accumulator drained one step toward zero per call
const std::uint8_t kWheelSignature[] = {
    0xa1, 0xcc, 0xcc, 0xcc, 0xcc, 0x85, 0xc0, 0x7d, 0x07, 0x40, 0xa3, 0xcc, 0xcc, 0xcc, 0xcc, 0xc3, 0x7e, 0x06, 0x48,
    0xa3, 0xcc, 0xcc, 0xcc, 0xcc
};
// the accumulator global, read from that function's first instruction before it is patched
int* wheel_accumulator_ = nullptr;
// the fishing step: every 64th call re-tests the spot and cancels on a failure
const std::uint8_t kFishingSignature[] = {
    0x51, 0x53, 0x56, 0x8b, 0xf1, 0x57, 0x8b, 0x86, 0xd0, 0x01, 0x00, 0x00, 0xf6, 0xc4, 0x02, 0x0f, 0x84, 0xcc, 0xcc,
    0xcc, 0xcc, 0x68, 0xff, 0x00, 0x00, 0x00, 0xe8, 0xcc, 0xcc, 0xcc, 0xcc, 0x84, 0xc0, 0x0f, 0x85, 0xcc, 0xcc, 0xcc,
    0xcc, 0x8b, 0x86, 0x70, 0x01, 0x00, 0x00, 0x33, 0xdb, 0x32, 0xc9, 0x48, 0x83, 0xf8, 0x3d
};
// its sibling, the same counter and cadence
const std::uint8_t kFishingSiblingSignature[] = {
    0x51, 0x53, 0x56, 0x8b, 0xf1, 0x57, 0x8b, 0x86, 0xd0, 0x01, 0x00, 0x00, 0xf6, 0xc4, 0x02, 0x0f, 0x84, 0xcc, 0xcc,
    0xcc, 0xcc, 0x68, 0xff, 0x00, 0x00, 0x00, 0xe8, 0xcc, 0xcc, 0xcc, 0xcc, 0x84, 0xc0, 0x0f, 0x85, 0xcc, 0xcc, 0xcc,
    0xcc, 0x8b, 0x86, 0x70, 0x01, 0x00, 0x00, 0x48, 0x83, 0xf8, 0x31
};
// the shared call counter, read from the counting instruction before the patch
int* fish_counter_ = nullptr;
// the actor controller's emote state machine: +0x1cc counts calls in modes 11 (hide the weapon parts from the 4th
// call) and 14 (a 150-call hold)
const std::uint8_t kEmoteSignature[] = {
    0x81, 0xec, 0x88, 0x00, 0x00, 0x00, 0x53, 0x55, 0x56, 0x8b, 0xf1, 0x57, 0xbf, 0x00, 0x02, 0x00, 0x00, 0x8a, 0x86,
    0xee, 0x00, 0x00, 0x00, 0x3c, 0x06
};
// the macro executor: while a macro runs (+0x21c4 is its line index, -1 idle) each call handles one line and advances
// the index; only `/wait` is clocked (ms on the network clock)
const std::uint8_t kMacroSignature[] = {
    0x83, 0xec, 0x40, 0x56, 0x8b, 0xf1, 0x57, 0x83, 0xbe, 0xc4, 0x21, 0x00, 0x00, 0xff, 0x0f, 0x84, 0xcc, 0xcc, 0xcc,
    0xcc, 0xa1, 0xcc, 0xcc, 0xcc, 0xcc, 0x83, 0x38, 0x60, 0x74, 0x07
};
// the camera's breadcrumb recorder (this = camera +0xbc; args point, flag; ret 8): keeps the last four positions,
// records at most once per call when the point moved 0.1 units since the last record, counts records in a byte at
// +0x34
const std::uint8_t kBreadcrumbSignature[] = {
    0x55, 0x8b, 0x6c, 0x24, 0x08, 0x57, 0x8b, 0xf9, 0x57, 0x55, 0xe8, 0xcc, 0xcc, 0xcc, 0xcc, 0xd8, 0x1d, 0xcc, 0xcc,
    0xcc, 0xcc, 0x83, 0xc4, 0x08, 0xdf, 0xe0, 0xf6, 0xc4, 0x05, 0x7b, 0x30, 0x53, 0x56, 0x8d, 0x47, 0x24, 0xbb, 0x03,
    0x00, 0x00, 0x00
};
// the GM position-trace recorder (stdcall, 2 args): one sample of the player's position and ground hit per moving
// frame into a 4096-entry ring; the GM upload reads 1800 entries back
const std::uint8_t kGameMasterTraceSignature[] = {
    0x8b, 0x15, 0xcc, 0xcc, 0xcc, 0xcc, 0x8b, 0x4c, 0x24, 0x04, 0x8b, 0xc2, 0x56, 0x8b, 0x31, 0x25, 0xff, 0x0f, 0x00,
    0x00, 0xc1, 0xe0, 0x04, 0x05, 0xcc, 0xcc, 0xcc, 0xcc, 0x42, 0x81, 0xe2, 0xff, 0x0f, 0x00, 0x00
};
// the network status icon's frame stepper (thiscall(this, base, value), ret 8): a global counts the calls and the
// icon's frame advances on the call whose count divides by (11 - value / 10)
const std::uint8_t kSpriteSignature[] = {
    0x57, 0x8b, 0x7c, 0x24, 0x08, 0x85, 0xff, 0x75, 0x06, 0x33, 0xc0, 0x5f, 0xc2, 0x08, 0x00, 0x8b, 0x54, 0x24, 0x0c,
    0xb8, 0x67, 0x66, 0x66, 0x66
};
// that global, read from the stepper's `inc esi; mov [counter], esi` before the patch
std::uint32_t* icon_frame_counter_ = nullptr;
const std::uint8_t kCameraSignature[] = {
    0x81, 0xec, 0xe0, 0x01, 0x00, 0x00, 0xa0, 0xcc, 0xcc, 0xcc, 0xcc, 0x56, 0x57, 0x8b, 0xf9, 0x84, 0xc0, 0x89, 0x7c,
    0x24, 0x10, 0x0f, 0x84
};
typedef int (__attribute__((thiscall)) *ThisFn)(void*);
typedef int (__attribute__((thiscall)) *ThisArgumentFn)(void*, void*);
typedef int (__attribute__((thiscall)) *ThisTwoArgumentsFn)(void*, void*, int);
typedef int (__attribute__((cdecl)) *FadeFn)(void*, int);
typedef int (__attribute__((cdecl)) *ZoneFn)(int);
// The tick hooks' records, each in TickHook's order: the function's signature and its length; the bytes of whole
// instructions its entry jump covers; the hook (set at the install); the function, its saved bytes and the trampoline
// (entry_hook's); whether it is in; its name for an error; how many stack arguments the function takes and whether it
// pops them itself.
TickHook flush_tick_hook_ = {
    kFlushSignature, sizeof(kFlushSignature), 7, nullptr, nullptr, {}, nullptr, false, "shutdown flush", 0, true
};
TickHook music_tick_hook_ = {
    kMusicSignature, sizeof(kMusicSignature), 5, nullptr, nullptr, {}, nullptr, false, "music load task", 0, true
};
TickHook fade_tick_hook_ = {
    kFadeSignature, sizeof(kFadeSignature), 8, nullptr, nullptr, {}, nullptr, false, "avatar fade", 2, false
};
TickHook mouse_tick_hook_ = {
    kMouseSignature, sizeof(kMouseSignature), 5, nullptr, nullptr, {}, nullptr, false, "mouse cursor", 0, true
};
TickHook watchdog_tick_hook_ = {
    kWatchdogSignature, sizeof(kWatchdogSignature), 7, nullptr, nullptr, {}, nullptr, false, "gamepad-config watchdog",
    0, true
};
TickHook startup_pause_tick_hook_ = {
    kStartupPauseSignature, sizeof(kStartupPauseSignature), 6, nullptr, nullptr, {}, nullptr, false, "start-up pause",
    1, true
};
TickHook zone_tick_hook_ = {
    kZoneSignature, sizeof(kZoneSignature), 6, nullptr, nullptr, {}, nullptr, false, "zone indicator ramps", 1, false
};
TickHook camera_tick_hook_ = {
    kCameraSignature, sizeof(kCameraSignature), 6, nullptr, nullptr, {}, nullptr, false, "camera recentre hold", 1, true
};
TickHook effect_colour_tick_hook_ = {
    kEffectColourSignature, sizeof(kEffectColourSignature), 7, nullptr, nullptr, {}, nullptr, false,
    "effect colour step", 1, true
};
TickHook gamepad_tick_hook_ = {
    kGamepadSignature, sizeof(kGamepadSignature), 6, nullptr, nullptr, {}, nullptr, false, "gamepad re-enumeration", 0,
    true
};
TickHook effect_seconds_tick_hook_ = {
    kEffectSecondsSignature, sizeof(kEffectSecondsSignature), 6, nullptr, nullptr, {}, nullptr, false,
    "effect script seconds", 0, true
};
TickHook wheel_tick_hook_ = {
    kWheelSignature, sizeof(kWheelSignature), 5, nullptr, nullptr, {}, nullptr, false, "mouse-wheel zoom drain", 0, true
};
TickHook fishing_tick_hook_ = {
    kFishingSignature, sizeof(kFishingSignature), 5, nullptr, nullptr, {}, nullptr, false, "fishing spot re-check", 0,
    true
};
TickHook fishing_sibling_tick_hook_ = {
    kFishingSiblingSignature, sizeof(kFishingSiblingSignature), 5, nullptr, nullptr, {}, nullptr, false,
    "fishing spot re-check (2)", 0, true
};
TickHook emote_tick_hook_ = {
    kEmoteSignature, sizeof(kEmoteSignature), 6, nullptr, nullptr, {}, nullptr, false, "emote holds", 1, true
};
TickHook macro_tick_hook_ = {
    kMacroSignature, sizeof(kMacroSignature), 7, nullptr, nullptr, {}, nullptr, false, "macro executor", 0, true
};
TickHook breadcrumb_tick_hook_ = {
    kBreadcrumbSignature, sizeof(kBreadcrumbSignature), 5, nullptr, nullptr, {}, nullptr, false, "camera breadcrumbs",
    2, true
};
TickHook game_master_trace_tick_hook_ = {
    kGameMasterTraceSignature, sizeof(kGameMasterTraceSignature), 6, nullptr, nullptr, {}, nullptr, false,
    "GM position trace", 2, true
};
TickHook sprite_tick_hook_ = {
    kSpriteSignature, sizeof(kSpriteSignature), 5, nullptr, nullptr, {}, nullptr, false, "network icon stepper", 2, true
};
std::uint16_t* mouse_table_ = nullptr;
int* startup_pause_ = nullptr;
int* indicator_ramp_a_ = nullptr;
int* indicator_ramp_b_ = nullptr;
int* camera_hold_ = nullptr;
int* camera_clamp_window_ = nullptr;
// step at +4, countdown at +0x24 (-1 every call in steps 1 and 2; at 0 the step advances in the same call)
constexpr int kFlushStepOffset = 4;  // short
constexpr int kFlushCountdownOffset = 0x24;
constexpr short kFlushFirstCountdownStep = 1;
constexpr short kFlushSecondCountdownStep = 2;
int __attribute__((thiscall)) sh_flush_hook(void* self) {
    EntryGuard guard;
    std::uint8_t* object = static_cast<std::uint8_t*>(self);
    short step = *reinterpret_cast<short*>(object + kFlushStepOffset);
    int countdown = *reinterpret_cast<int*>(object + kFlushCountdownOffset);
    int result = reinterpret_cast<ThisFn>(flush_tick_hook_.original)(self);
    if (
        !pulse_frame()
            && (step == kFlushFirstCountdownStep || step == kFlushSecondCountdownStep)
            && *reinterpret_cast<short*>(object + kFlushStepOffset) == step
            && *reinterpret_cast<int*>(object + kFlushCountdownOffset) == countdown - 1) {
        *reinterpret_cast<int*>(object + kFlushCountdownOffset) = countdown;
        ++lagb_tick_undo[kTickUndoShutdownFlush];
    }
    return result;
}
// case at +0x38; +0x4c counts down in cases 2 and 7 (the bound acts in the call: undo only with the case unchanged);
// +0x58 in case 4 (the object may delete itself when it is 0, or in case 8)
constexpr int kMusicCaseOffset = 0x38;
constexpr int kMusicCountdownOffset = 0x4c;
constexpr int kMusicHoldOffset = 0x58;
constexpr int kMusicFirstCountdownCase = 2;
constexpr int kMusicSecondCountdownCase = 7;
constexpr int kMusicHoldCase = 4;
int __attribute__((thiscall)) sh_music_hook(void* self) {
    EntryGuard guard;
    std::uint8_t* task = static_cast<std::uint8_t*>(self);
    int music_case = *reinterpret_cast<int*>(task + kMusicCaseOffset);
    int countdown = *reinterpret_cast<int*>(task + kMusicCountdownOffset);
    int hold = *reinterpret_cast<int*>(task + kMusicHoldOffset);
    int result = reinterpret_cast<ThisFn>(music_tick_hook_.original)(self);
    if (pulse_frame()) {
        return result;
    }
    if (
        (music_case == kMusicFirstCountdownCase || music_case == kMusicSecondCountdownCase)
            && *reinterpret_cast<int*>(task + kMusicCaseOffset) == music_case
            && *reinterpret_cast<int*>(task + kMusicCountdownOffset) == countdown - 1) {
        *reinterpret_cast<int*>(task + kMusicCountdownOffset) = countdown;
        ++lagb_tick_undo[kTickUndoMusicCountdown];
    } else if (
        music_case == kMusicHoldCase && hold > 1 && *reinterpret_cast<int*>(task + kMusicHoldOffset) == hold - 1) {
        *reinterpret_cast<int*>(task + kMusicHoldOffset) = hold;
        ++lagb_tick_undo[kTickUndoMusicHold];
    }
    return result;
}
// +0x40 counts down while a job is selected; no bound
constexpr int kFadeCountdownOffset = 0x40;
int __attribute__((cdecl)) sh_fade_hook(void* avatar, int tick) {
    EntryGuard guard;
    int countdown = avatar ? *reinterpret_cast<int*>(static_cast<std::uint8_t*>(avatar) + kFadeCountdownOffset) : 0;
    int result = reinterpret_cast<FadeFn>(fade_tick_hook_.original)(avatar, tick);
    if (
        avatar
            && !pulse_frame()
            && *reinterpret_cast<int*>(static_cast<std::uint8_t*>(avatar) + kFadeCountdownOffset) == countdown - 1) {
        *reinterpret_cast<int*>(static_cast<std::uint8_t*>(avatar) + kFadeCountdownOffset) = countdown;
        ++lagb_tick_undo[kTickUndoAvatarFade];
    }
    return result;
}
// the cursor's frame index: one ushort of the table, +1 per call, wraps to 0 at the end of the frame list
constexpr int kMouseCursorIndexOffset = 0x4c;  // byte: the cursor's entry in the table
constexpr int kMouseTableEntryBytes = 0x40;
int __attribute__((thiscall)) sh_mouse_hook(void* self) {
    EntryGuard guard;
    std::uint8_t cursor_index = *(static_cast<std::uint8_t*>(self) + kMouseCursorIndexOffset);
    std::uint16_t* frame_index = mouse_table_ ? reinterpret_cast<std::uint16_t*>(
        reinterpret_cast<std::uint8_t*>(mouse_table_) + cursor_index * kMouseTableEntryBytes) : nullptr;
    std::uint16_t before = frame_index ? *frame_index : 0;
    int result = reinterpret_cast<ThisFn>(mouse_tick_hook_.original)(self);
    if (frame_index && !pulse_frame() && *frame_index == static_cast<std::uint16_t>(before + 1)) {
        *frame_index = before;
        ++lagb_tick_undo[kTickUndoMouseCursor];
    }
    return result;
}
// +8 counts up to 0x5a, then the window check and a reset in the same call
constexpr int kWatchdogCountOffset = 8;
constexpr int kWatchdogCountLimit = 0x5a;
int __attribute__((thiscall)) sh_watch_hook(void* self) {
    EntryGuard guard;
    int count = *reinterpret_cast<int*>(static_cast<std::uint8_t*>(self) + kWatchdogCountOffset);
    int result = reinterpret_cast<ThisFn>(watchdog_tick_hook_.original)(self);
    if (
        !pulse_frame()
            && count <= kWatchdogCountLimit
            && *reinterpret_cast<int*>(static_cast<std::uint8_t*>(self) + kWatchdogCountOffset) == count + 1) {
        *reinterpret_cast<int*>(static_cast<std::uint8_t*>(self) + kWatchdogCountOffset) = count;
        ++lagb_tick_undo[kTickUndoWatchdog];
    }
    return result;
}
// the start-up pause: a global armed to 60 and counted down in sub-step 3; reaching 0 acts on the next call
int __attribute__((thiscall)) sh_start_hook(void* self, void* argument) {
    EntryGuard guard;
    int pause = startup_pause_ ? *startup_pause_ : 0;
    int result = reinterpret_cast<ThisArgumentFn>(startup_pause_tick_hook_.original)(self, argument);
    if (startup_pause_ && !pulse_frame() && *startup_pause_ == pause - 1) {
        *startup_pause_ = pause;
        ++lagb_tick_undo[kTickUndoStartupPause];
    }
    return result;
}
// the two connection-indicator ramps, +-1 per call within 9700..12200, no bound action
int __attribute__((cdecl)) sh_zone_hook(int zone) {
    EntryGuard guard;
    int ramp_a = indicator_ramp_a_ ? *indicator_ramp_a_ : 0, ramp_b = indicator_ramp_b_ ? *indicator_ramp_b_ : 0;
    int result = reinterpret_cast<ZoneFn>(zone_tick_hook_.original)(zone);
    if (!pulse_frame()) {
        if (indicator_ramp_a_ && (*indicator_ramp_a_ == ramp_a + 1 || *indicator_ramp_a_ == ramp_a - 1)) {
            *indicator_ramp_a_ = ramp_a;
            ++lagb_tick_undo[kTickUndoIndicatorRamps];
        }
        if (indicator_ramp_b_ && (*indicator_ramp_b_ == ramp_b + 1 || *indicator_ramp_b_ == ramp_b - 1)) {
            *indicator_ramp_b_ = ramp_b;
            ++lagb_tick_undo[kTickUndoIndicatorRamps];
        }
    }
    return result;
}
// an effect script's colour ramp (tags 0x0a, 0x0b): each 16-bit increment times the effect time step, truncated to
// whole units per call, added to the element's four colour bytes (in 256ths). Above 60 fps the step is a fraction and
// the small increments the long-lived effects use truncate to nothing every call, so the ramp never runs. The call
// sees the 60 Hz whole-tick stream instead: a whole tick on the frames that carry one, nothing on the others, the
// pace it has at the client's own 60 fps (and at 30, where the step is 2)
int __attribute__((thiscall)) sh_effect_colour_hook(void* self, void* argument) {
    EntryGuard guard;
    float* step = (effect_world_ && *effect_world_) ? reinterpret_cast<float*>(
        *effect_world_ + kEffectTimeStepOffset) : nullptr;
    float saved_step = step ? *step : 1.0f;
    bool swapped = step && saved_step < 1.0f;
    if (swapped) {
        bool tick = tick_frame();
        *step = tick ? 1.0f : 0.0f;
        if (!tick) {
            ++lagb_tick_undo[kTickEffectColourStepsAtZero];
        }
    }
    int result = reinterpret_cast<ThisArgumentFn>(effect_colour_tick_hook_.original)(self, argument);
    if (swapped) {
        *step = saved_step;
    }
    return result;
}
// the fishing steps count calls in a global and every 64th re-run the spot test, cancelling with packet 0x110 on a
// failure: 2.1 s between tests at 30 fps, less as the frame rate rises. The count is put back on frames without a
// pulse. The test runs when the count's low six bits are zero before the increment, so on such a frame the count the
// call sees is moved off the multiple first: put back as it was, the test would run again on every frame until the
// pulse; the shift alone is put back too, on the paths that never reach the increment, which sits in one state of the
// step's switch
constexpr int kFishTestMask = 0x3f;  // the test runs on every 64th count
int fish_hook(TickHook& hook, void* self) {
    int count = fish_counter_ ? *fish_counter_ : 0;
    bool hold = fish_counter_ && !pulse_frame();
    bool shifted = hold && (count & kFishTestMask) == 0;
    if (shifted) {
        *fish_counter_ = count + 1;
    }
    int result = reinterpret_cast<ThisFn>(hook.original)(self);
    if (hold) {
        int after = *fish_counter_;
        if (after == count + 1 + (shifted ? 1 : 0)) {
            *fish_counter_ = count;
        } else if (shifted && after == count + 1) {
            *fish_counter_ = count;
        }
    }
    return result;
}
int __attribute__((thiscall)) sh_fishing_hook(void* self) {
    EntryGuard guard;
    return fish_hook(fishing_tick_hook_, self);
}
int __attribute__((thiscall)) sh_fishing_sibling_hook(void* self) {
    EntryGuard guard;
    return fish_hook(fishing_sibling_tick_hook_, self);
}
// the emote state machine's call count at +0x1cc: 133 ms until the weapon parts hide in mode 11, a 5 s hold in mode 14,
// both in calls. Put back on frames without a pulse. The mode's own resets stand (they are not +1 moves), and so does
// the end of the mode-14 hold: at a count of 0x96 the call fires its one-shot (the actor's fade value to 0) and stores
// 0x97, a +1 move that must not be put back or the one-shot repeats every frame until the pulse
constexpr int kEmoteCountOffset = 0x1cc;
constexpr int kEmoteModeOffset = 0x1bc;  // byte
constexpr std::uint8_t kEmoteHoldMode = 0xe;  // mode 14, the 150-call hold
constexpr int kEmoteHoldEndCount = 0x96;
int __attribute__((thiscall)) sh_emote_hook(void* self, void* argument) {
    EntryGuard guard;
    std::uint8_t* controller = static_cast<std::uint8_t*>(self);
    int count = *reinterpret_cast<int*>(controller + kEmoteCountOffset);
    bool hold_end = controller[kEmoteModeOffset] == kEmoteHoldMode && count == kEmoteHoldEndCount;
    int result = reinterpret_cast<ThisArgumentFn>(emote_tick_hook_.original)(self, argument);
    if (!pulse_frame() && !hold_end && *reinterpret_cast<int*>(controller + kEmoteCountOffset) == count + 1) {
        *reinterpret_cast<int*>(controller + kEmoteCountOffset) = count;
    }
    return result;
}
// the macro executor runs one macro line per call from Game::Update: natively one line per 33 ms frame, uncapped a
// six-line macro in a few milliseconds. On frames without a pulse the call is skipped while a macro runs, which is
// what a 30 fps client does between its frames; the idle return (1) is what the caller sees, and the caller does not
// read it
constexpr int kMacroIdleReturn = 1;
int __attribute__((thiscall)) sh_macro_hook(void* self) {
    EntryGuard guard;
    if (!pulse_frame()) {
        return kMacroIdleReturn;
    }
    return reinterpret_cast<ThisFn>(macro_tick_hook_.original)(self);
}
// the camera's breadcrumb recorder: natively a run records a position every frame (30 a second, speed/30 apart),
// uncapped every 0.1 units; the corner-follow eases toward the oldest of the four, so its target spacing changes with
// the frame rate, and the record count byte wraps sooner. The recorder runs only on pulse frames
int __attribute__((thiscall)) sh_breadcrumb_hook(void* self, void* point, int flag) {
    EntryGuard guard;
    if (!pulse_frame()) {
        return 0;
    }
    return reinterpret_cast<ThisTwoArgumentsFn>(breadcrumb_tick_hook_.original)(self, point, flag);
}
// the GM position trace samples once per moving frame: natively 30 a second, so the upload's 1800-entry window is 60 s;
// uncapped it is far shorter. The recorder runs only on pulse frames
int __attribute__((stdcall)) sh_game_master_trace_hook(void* position, void* hit) {
    EntryGuard guard;
    if (!pulse_frame()) {
        return 0;
    }
    typedef int (__attribute__((stdcall)) *StdArg2Fn)(void*, void*);
    return reinterpret_cast<StdArg2Fn>(game_master_trace_tick_hook_.original)(position, hit);
}
// the network status icon's frame stepper: a global counts the calls, and the icon advances on the call whose count
// before the increment divides by (11 - value / 10). The count moves once per pulse: on the other frames it is moved
// off a multiple of the divisor before the call and put back after (left in place, the same count would stand for
// every frame of a pulse period and the advance would repeat on each of them)
constexpr int kIconDivisorBase = 11;  // the divisor is (11 - value / 10)
constexpr int kIconValuePerStep = 10;
int __attribute__((thiscall)) sh_sprite_hook(void* self, void* base, int value) {
    EntryGuard guard;
    bool hold = icon_frame_counter_ && !pulse_frame();
    std::uint32_t count = hold ? *icon_frame_counter_ : 0;
    if (hold) {
        int divisor = kIconDivisorBase - value / kIconValuePerStep;
        if (divisor > 1 && static_cast<int>(count) % divisor == 0) {
            *icon_frame_counter_ = count + 1;
        }
    }
    int result = reinterpret_cast<ThisTwoArgumentsFn>(sprite_tick_hook_.original)(self, base, value);
    if (hold) {
        *icon_frame_counter_ = count;
    }
    return result;
}
// the wheel notches accumulate from input and drain by one per call from Game::Update, while the camera zooms by step x
// 6 as long as the accumulator is non-zero: a notch lasts 2-4 frames whatever the frame rate, so the zoom per notch
// shrinks as the frame rate rises. The drain runs only on pulse frames
int __attribute__((cdecl)) sh_wheel_hook() {
    EntryGuard guard;
    if (!pulse_frame()) {
        return wheel_accumulator_ ? *wheel_accumulator_ : 0;
    }
    typedef int (__attribute__((cdecl)) *PlainFn)();
    return reinterpret_cast<PlainFn>(wheel_tick_hook_.original)();
}
// the input poll: with gamepad input enabled and no pad acquired, +0xda4 counts calls and every 91st drops the device
// and re-runs the controller enumeration: a periodic hitch for players without a pad, more often as the frame rate
// rises. The same shape as the gamepad-config watchdog: held back on frames without a pulse
constexpr int kPadPollCountOffset = 0xda4;
constexpr int kPadPollCountLimit = 0x5a;  // every 91st call drops the device
int __attribute__((thiscall)) sh_gamepad_hook(void* self) {
    EntryGuard guard;
    int count = *reinterpret_cast<int*>(static_cast<std::uint8_t*>(self) + kPadPollCountOffset);
    int result = reinterpret_cast<ThisFn>(gamepad_tick_hook_.original)(self);
    if (
        !pulse_frame()
            && count <= kPadPollCountLimit
            && *reinterpret_cast<int*>(static_cast<std::uint8_t*>(self) + kPadPollCountOffset) == count + 1) {
        *reinterpret_cast<int*>(static_cast<std::uint8_t*>(self) + kPadPollCountOffset) = count;
    }
    return result;
}
// the effect world's measured frame time in seconds (+0xeac), read only by tag 0x0c of the per-element script, which
// truncates (record x seconds) to whole units per call: above 60 fps a small increment freezes. On a fractional step
// the call sees a 60 Hz tick's worth of seconds on tick frames and nothing on the others
constexpr int kEffectFrameSecondsOffset = 0xeac;
float __attribute__((thiscall)) sh_effect_seconds_hook(void* self) {
    EntryGuard guard;
    float seconds = *reinterpret_cast<float*>(static_cast<std::uint8_t*>(self) + kEffectFrameSecondsOffset);
    float step = *reinterpret_cast<float*>(static_cast<std::uint8_t*>(self) + kEffectTimeStepOffset);
    if (truestep_on_ && !stock_mode_ && step >= 0.0f && step < 1.0f) {
        bool tick = tick_frame();
        return tick ? (1.0f / kTicksPerSecond) : 0.0f;
    }
    return seconds;
}
// Tag 0x64 of the per-element script stores the element's displacement since its previous call and writes the heading
// change between two calls into the angles: a per-call finite difference used as a level, so the turn-following angle
// shrinks as the frame rate rises. The jump-table entry for the tag goes through a thunk that runs the handler only on
// frames carrying the 30 Hz pulse (lagb_tick_byte), so the reference spans a native 30 fps frame.
// YmGenerater::RunElemTagScript
const std::uint8_t kTagScriptSignature[] = {
    0x81, 0xec, 0xf8, 0x01, 0x00, 0x00, 0xa1, 0xcc, 0xcc, 0xcc, 0xcc, 0x53, 0x8b, 0x9c, 0x24, 0x00, 0x02, 0x00, 0x00,
    0x55, 0x8b, 0x90, 0x90, 0x0a, 0x00, 0x00
};
std::uint32_t* tag_entry_ = nullptr;
std::uint32_t tag_saved_ = 0;
bool tag_gated_ = false;
// the tag script function: where its jump through the tag table sits, where every handler ends up (the advance to the
// next tag), its length, and the tag whose handler is gated (the table starts at tag 1)
constexpr int kTagMatchesKept = 4;
constexpr std::size_t kTagSignatureCapacity = 64;
constexpr std::uint8_t kTagSignatureWildcard = 0xcc;
constexpr int kTagDispatchAt = 0x73;
constexpr int kTagAdvanceAt = 0xefe;
constexpr std::uintptr_t kTagScriptBytes = 14464;
constexpr int kTagTurnFollowing = 0x64;
constexpr std::size_t kTagStubBytes = 32;
bool tag_gate_install() {
    LAGB_DEBUG_ONLY(if (debug_pol_mask_leaves_out(kDebugPolMaskTagGate)) { return true; });
    if (tag_gated_) {
        return true;
    }
    std::uint8_t* matches[kTagMatchesKept];
    bool mask[kTagSignatureCapacity];
    for (std::size_t index = 0; index < sizeof(kTagScriptSignature); ++index) {
        mask[index] = kTagScriptSignature[index] != kTagSignatureWildcard;
    }
    if (
        find_pattern_patched(kTagScriptSignature, mask, sizeof(kTagScriptSignature), matches, kTagMatchesKept) != 1) {
        engine_failure(kFailureMatch, "effect tag script");
        return false;
    }
    std::uint8_t* function = matches[0];
    // jmp dword [eax*4 + table], and the code every tag's handler ends at
    const std::uint8_t dispatch[3] = { 0xff, 0x24, 0x85 };
    const std::uint8_t advance[5] = { 0x8b, 0x45, 0x00, 0x84, 0xc0 };
    if (
        std::memcmp(function + kTagDispatchAt, dispatch, sizeof(dispatch)) != 0
            || std::memcmp(function + kTagAdvanceAt, advance, sizeof(advance)) != 0) {
        engine_failure(kFailureMatch, "effect tag dispatch");
        return false;
    }
    std::uint32_t table;
    std::memcpy(&table, function + kTagDispatchAt + sizeof(dispatch), sizeof(table));
    std::uint32_t* entry = reinterpret_cast<std::uint32_t*>(table) + (kTagTurnFollowing - 1);
    std::uint32_t handler = *entry;
    if (
        IsBadReadPtr(reinterpret_cast<void*>(handler), sizeof(handler))
            || handler < reinterpret_cast<std::uintptr_t>(function)
            || handler > reinterpret_cast<std::uintptr_t>(function) + kTagScriptBytes) {
        engine_failure(kFailureMatch, "effect tag entry");
        return false;
    }
    static std::uint8_t* tag_stub_ = nullptr;
    if (!tag_stub_) {
        tag_stub_ = code_allocate(kTagStubBytes);
    }
    std::uint8_t* stub = tag_stub_;
    if (!stub) {
        engine_failure(kFailureSetup, "effect tag gate");
        return false;
    }
    std::uint8_t* out = stub;
    std::uint32_t tick_byte_address = reinterpret_cast<std::uint32_t>(&lagb_tick_byte);
    // cmp byte [tick], 0
    *out++ = 0x80;
    *out++ = 0x3d;
    std::memcpy(out, &tick_byte_address, sizeof(tick_byte_address));
    out += sizeof(tick_byte_address);
    *out++ = 0x00;
    // je skip (over the jmp to the handler)
    *out++ = 0x74;
    *out++ = kRelativeBranchBytes;
    // jmp handler
    *out++ = kX86JumpRelative;
    std::int32_t handler_displacement = static_cast<std::int32_t>(
        handler - reinterpret_cast<std::uintptr_t>(out + kDisplacementBytes));
    std::memcpy(out, &handler_displacement, kDisplacementBytes);
    out += kDisplacementBytes;
    // skip: jmp advance
    *out++ = kX86JumpRelative;
    std::int32_t advance_displacement = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(function + kTagAdvanceAt) - reinterpret_cast<std::uintptr_t>(
            out + kDisplacementBytes));
    std::memcpy(out, &advance_displacement, kDisplacementBytes);
    out += kDisplacementBytes;
    FlushInstructionCache(GetCurrentProcess(), stub, kTagStubBytes);
    std::uint32_t stub_address = reinterpret_cast<std::uint32_t>(stub);
    tag_saved_ = handler;
    if (
        !write_code(
            reinterpret_cast<std::uint8_t*>(entry),
            reinterpret_cast<const std::uint8_t*>(&stub_address),
            sizeof(stub_address))) {
        engine_failure(kFailureSetup, "effect tag gate");
        return false;
    }
    tag_entry_ = entry;
    tag_gated_ = true;
    return true;
}
void tag_gate_remove() {
    if (tag_gated_ && tag_entry_) {
        write_code(
            reinterpret_cast<std::uint8_t*>(tag_entry_),
            reinterpret_cast<const std::uint8_t*>(&tag_saved_),
            sizeof(tag_saved_));
        tag_gated_ = false;
    }
}
// the recentre hold: 8, -1 per call while the recentre runs; the turn itself is already time-scaled. The forced
// ground-clamp window after a camera reset (60, -1 per call, 2 s natively) is held the same way
int __attribute__((thiscall)) sh_camera_hook(void* self, void* actor) {
    EntryGuard guard;
    int hold = camera_hold_ ? *camera_hold_ : 0;
    int clamp_window = camera_clamp_window_ ? *camera_clamp_window_ : 0;
    int result = reinterpret_cast<ThisArgumentFn>(camera_tick_hook_.original)(self, actor);
    if (!pulse_frame()) {
        if (camera_hold_ && *camera_hold_ == hold - 1) {
            *camera_hold_ = hold;
            ++lagb_tick_undo[kTickUndoCameraHold];
        }
        if (camera_clamp_window_ && *camera_clamp_window_ == clamp_window - 1) {
            *camera_clamp_window_ = clamp_window;
            ++lagb_tick_undo[kTickUndoCameraHold];
        }
    }
    return result;
}
}  // namespace
