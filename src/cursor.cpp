// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the input part (input.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "input.h"
namespace {
// ---- One mouse-cursor change per frame -------------------------------------------------------------------------
//
// The problem: while Shift is held, the game hides its mouse cursor and shows it again inside every frame. On Linux
// each hide or show of the cursor makes the desktop's display server wait for one or two screen refreshes, which holds
// the frame rate down.
//
// What this does: the game's SetCursor calls are not passed on while a frame is being drawn; they are only
// remembered. Once per frame, at Present, a single SetCursor call is made with the cursor the game wants. A cursor
// that has not changed is sent again only every kResendUnchangedCursorMs.
//
// Switched by `//lagbgone cursor on|off`; on by default.

using SetCursorFn = HCURSOR (WINAPI*)(HCURSOR);

constexpr int kMaxSetCursorCallers = 8;  // modules whose SetCursor call can be redirected
constexpr unsigned long kResendUnchangedCursorMs = 500;  // an unchanged cursor is still sent again this often

// One entry per module whose SetCursor call is redirected: where its call goes through, and what was there before.
ImportSlotPatch set_cursor_patches_[kMaxSetCursorCallers];
int set_cursor_patch_count_ = 0;

extern "C" {
int lagb_cursor_on = 0;  // 1 while the feature is on and at least one module is patched
unsigned int lagb_cursor_stats[kCursorStatCount] = {};  // see CursorStat
}

// SetCursor returns the cursor that was set before. The game must get the answer it would have had, so this is the
// cursor the game last asked for, whether or not it was passed on.
HCURSOR cursor_game_believes_set_ = nullptr;

// What the game asked for during the frame being drawn. "By" is the asking module's position in set_cursor_patches_.
HCURSOR cursor_last_asked_ = nullptr;  // the last cursor asked for; null means "hide the cursor"
HCURSOR cursor_last_shown_ = nullptr;  // the last cursor asked for that was not "hide the cursor"
int cursor_last_asked_by_ = 0;
int cursor_last_shown_by_ = 0;
bool cursor_asked_this_frame_ = false;

// What was last passed on to Windows.
HCURSOR cursor_sent_ = nullptr;
bool cursor_sent_is_known_ = false;  // false until the first call has been made
unsigned long cursor_sent_at_ms_ = 0;

bool sending_cursor_now_ = false;  // our own call at Present is in progress: SetCursor calls pass straight on

// Stands in for SetCursor in one module. Caller is that module's position in set_cursor_patches_.
template <int Caller> HCURSOR WINAPI hooked_set_cursor(HCURSOR cursor) {
    HookGuard guard;
    // Passed straight on when the feature is off, during unload, and while our own call at Present is in progress
    // (another program's SetCursor hook, Windower's, calls SetCursor again through a patched module).
    if (!lagb_cursor_on || lagb_teardown_done || sending_cursor_now_) {
        cursor_game_believes_set_ = cursor;
        return reinterpret_cast<SetCursorFn>(set_cursor_patches_[Caller].original)(cursor);
    }
    HCURSOR previous = cursor_game_believes_set_;
    cursor_game_believes_set_ = cursor;
    cursor_last_asked_ = cursor;
    cursor_last_asked_by_ = Caller;
    if (cursor) {
        cursor_last_shown_ = cursor;
        cursor_last_shown_by_ = Caller;
    }
    cursor_asked_this_frame_ = true;
    ++lagb_cursor_stats[kCursorStatCallsHeldBack];
    return previous;
}

// Called once per frame from the Present hook, on the render thread: makes the frame's one SetCursor call, if any.
void send_frame_cursor() {
    if (!cursor_asked_this_frame_) {
        return;
    }
    cursor_asked_this_frame_ = false;
    // If the game showed a cursor at any point in the frame, that cursor is used, even if it hid it again afterwards.
    // Only when it never showed one is the "hide" passed on.
    HCURSOR cursor = cursor_last_shown_ ? cursor_last_shown_ : cursor_last_asked_;
    int caller = cursor_last_shown_ ? cursor_last_shown_by_ : cursor_last_asked_by_;
    cursor_last_shown_ = nullptr;
    unsigned long now_ms = GetTickCount();
    bool changed = !cursor_sent_is_known_ || cursor != cursor_sent_;
    if (!changed && now_ms - cursor_sent_at_ms_ < kResendUnchangedCursorMs) {
        return;
    }
    ++lagb_cursor_stats[kCursorStatCallsMade];
    cursor_sent_ = cursor;
    cursor_sent_is_known_ = true;
    cursor_sent_at_ms_ = now_ms;
    // The call goes through the module that asked, so Windower's own SetCursor hook still sees it.
    if (caller < set_cursor_patch_count_ && set_cursor_patches_[caller].original) {
        sending_cursor_now_ = true;
        reinterpret_cast<SetCursorFn>(set_cursor_patches_[caller].original)(cursor);
        sending_cursor_now_ = false;
    }
}

// Redirects the SetCursor call of every module in the list to hooked_set_cursor.
void patch_set_cursor_calls() {
    if (set_cursor_patch_count_ || lagb_teardown_done) {
        return;
    }
    static void* const hook_for_caller[kMaxSetCursorCallers] = {
        reinterpret_cast<void*>(&hooked_set_cursor<0>),
        reinterpret_cast<void*>(&hooked_set_cursor<1>),
        reinterpret_cast<void*>(&hooked_set_cursor<2>),
        reinterpret_cast<void*>(&hooked_set_cursor<3>),
        reinterpret_cast<void*>(&hooked_set_cursor<4>),
        reinterpret_cast<void*>(&hooked_set_cursor<5>),
        reinterpret_cast<void*>(&hooked_set_cursor<6>),
        reinterpret_cast<void*>(&hooked_set_cursor<7>)
    };
    // Only modules whose SetCursor calls come on the render thread: the counter in HookGuard is a plain counter, not
    // safe to share between threads.
    const char* module_names[] = { "FFXiMain.dll", "d3d8.dll", "Hook.dll", "dinput8.dll" };
    for (const char* module_name : module_names) {
        void** import_slot = import_slot_find(GetModuleHandleA(module_name), "user32.dll", "SetCursor");
        if (!import_slot || set_cursor_patch_count_ >= kMaxSetCursorCallers) {
            continue;
        }
        set_cursor_patches_[set_cursor_patch_count_].slot = import_slot;
        set_cursor_patches_[set_cursor_patch_count_].original = *import_slot;
        if (
            write_code(
                reinterpret_cast<std::uint8_t*>(import_slot),
                reinterpret_cast<const std::uint8_t*>(&hook_for_caller[set_cursor_patch_count_]),
                sizeof(void*))) {
            ++set_cursor_patch_count_;
        }
    }
}

// Puts every redirected SetCursor call back as it was.
void unpatch_set_cursor_calls() {
    for (int index = 0; index < set_cursor_patch_count_; ++index) {
        write_code(
            reinterpret_cast<std::uint8_t*>(set_cursor_patches_[index].slot),
            reinterpret_cast<const std::uint8_t*>(&set_cursor_patches_[index].original),
            sizeof(void*));
    }
    set_cursor_patch_count_ = 0;
}

// Turns the feature on or off. It can only be on while the Present hook is in place: without that hook nothing would
// make the frame's call, every SetCursor call would be swallowed and the cursor would never change.
void set_cursor_feature(bool on) {
    if (on) {
        if (!device_hooked()) {
            lagb_cursor_on = 0;
            unpatch_set_cursor_calls();
            return;
        }
        patch_set_cursor_calls();
        cursor_game_believes_set_ = GetCursor();
        cursor_sent_is_known_ = false;
        lagb_cursor_on = set_cursor_patch_count_ ? 1 : 0;
    } else {
        lagb_cursor_on = 0;
        // A call that was remembered but not yet made is dropped.
        cursor_asked_this_frame_ = false;
        cursor_last_shown_ = nullptr;
        cursor_sent_is_known_ = false;
        unpatch_set_cursor_calls();
    }
}
}  // namespace
