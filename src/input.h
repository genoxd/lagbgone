// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone, the input part (DirectInput hooks, the key-name cache, one mouse-cursor change per frame), as the other
// parts may use it.
#ifndef LAGB_INPUT_H
#define LAGB_INPUT_H
#include "core.h"

namespace {
// the DirectInput hooks (`bgacquire`) put in, or taken out at the unload
bool direct_input_install();
void direct_input_remove();
// the key-name cache's import patches put in at install, taken out at the unload
void key_name_install();
void key_name_remove();
// the unload's second half (teardown_release), every hook out: the input part's tables given back
void input_release();
// the cursor feature switched on or off (`cursor on|off`); it can only be on while the Present hook is in place
void set_cursor_feature(bool on);
// once per frame from the Present hook, on the render thread: the frame's one SetCursor call, if any
void send_frame_cursor();
// every redirected SetCursor call put back as it was (the unload)
void unpatch_set_cursor_calls();

// settings and counters of the Lua interface
extern "C" {
// `bgacquire on`: Acquire on a foreground keyboard the client created after the hook is refused while its window is not
// the foreground window, as Windows does
extern int lagb_input_background_acquire;
// 1 while the key-name cache answers the client's GetKeyNameText calls (the default)
extern int lagb_input_key_names;
// 1 while the feature is on and at least one module is patched
extern int lagb_cursor_on;
}
// What lagb_cursor_stats counts, by position.
enum CursorStat {
    kCursorStatCallsHeldBack = 0,  // SetCursor calls of the game that were remembered instead of passed on
    kCursorStatCallsMade = 1,  // SetCursor calls made at Present
    kCursorStatCount = 2
};
extern "C" {
extern unsigned int lagb_cursor_stats[kCursorStatCount];  // see CursorStat
}
}  // namespace
#endif
