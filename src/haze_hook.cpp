// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of frame-copy sharing and the haze pass (share.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "share.h"
namespace {
// ---- the haze pass's hook on the client's haze function (frame-copy sharing) ----------------------------------------
// The haze pass's hook on the client's haze function (YmElem::DrawScreenDistortion): a call that repeats an open run's
// first step but for its opacity returns from it at once (haze_step, src/haze.cpp).
// `sub esp,0xa4; push ebx; push ebp; push esi; mov esi,ecx; mov cl,[guard]; mov al,1; test al,cl; push edi; mov
// [esp+0x48],esi; jne`
const std::uint8_t kHazeSignature[] = {
    0x81, 0xec, 0xa4, 0x00, 0x00, 0x00, 0x53, 0x55, 0x56, 0x8b, 0xf1, 0x8a, 0x0d, 0xcc, 0xcc, 0xcc, 0xcc, 0xb0, 0x01,
    0x84, 0xc8, 0x57, 0x89, 0x74, 0x24, 0x48, 0x0f, 0x85
};
constexpr int kHazeEntryBytes = 6;  // the function's first instruction, `sub esp,0xa4`, which the hook's jump covers
TickHook haze_tick_hook_ = {
    kHazeSignature, sizeof(kHazeSignature), kHazeEntryBytes, nullptr, nullptr, {}, nullptr, false, "haze step", 0, true
};
typedef void (__attribute__((thiscall))* HazeStepFn)(void*);
// In place of the client's haze function: a step haze_step takes does not run; any other runs, and the pass is told
// that it has (haze_stepped).
void __attribute__((thiscall)) sh_haze_hook(void* element) {
    EntryGuard guard;
    LAGB_DEBUG_ONLY(debug_haze_call(element));
    const bool skipped = haze_step(device_, element);
    if (!skipped) {
        reinterpret_cast<HazeStepFn>(haze_tick_hook_.original)(element);
        haze_stepped(element);
    }
    LAGB_DEBUG_ONLY(debug_haze_call_end(skipped));
}
// one attempt for each time `fx haze` goes on: a client whose function is not recognized is not searched every frame
bool haze_hook_tried_ = false;
// once a frame, between the client's frames: the hook follows `fx haze`
void haze_hook_frame() {
    if (!haze_on_) {
        tick_hook_remove(haze_tick_hook_);
        haze_hook_tried_ = false;
        return;
    }
    if (haze_tick_hook_.on || haze_hook_tried_) {
        return;
    }
    haze_hook_tried_ = true;
    haze_tick_hook_.hook = reinterpret_cast<void*>(&sh_haze_hook);
    constexpr int kMatchesKept = 4;  // the signature must match once; more are only counted
    std::uint8_t* matches[kMatchesKept];
    // without the hook the client's hazes run every step
    if (
        find_wildcard_pattern(kHazeSignature, sizeof(kHazeSignature), matches, kMatchesKept) != 1
            || !haze_client_read(matches[0])) {
        engine_failure(kFailureMatch, "haze function");
    } else {
        tick_hook_install(haze_tick_hook_);
    }
}
// the haze hook taken out (with the tick hooks: tick_hooks_remove)
void haze_hook_remove() {
    tick_hook_remove(haze_tick_hook_);
}
}  // namespace
