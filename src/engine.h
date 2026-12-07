// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone: what every part of the engine includes first. The engine is one translation unit (src/lagbgone.cpp includes
// every part's .cpp); each part's header declares what the other parts may use of it, and build.sh compiles each part
// on its own to refuse any other use.
#ifndef LAGB_ENGINE_H
#define LAGB_ENGINE_H

#include <windows.h>
#include <intrin.h>
#include <psapi.h>
#include <d3d8.h>

#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <algorithm>
#include <unordered_map>
#include <vector>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

// A debug build (build.sh debug) compiles src/debug.h and src/debug.inl, which hold every diagnostic and test hook.
// A release build compiles neither, and LAGB_DEBUG_ONLY(...) is nothing.
#if LAGB_DEBUG
#include "debug.h"
#else
#define LAGB_DEBUG_ONLY(...)
#endif

// Hooks in flight: every function of the engine that the client's code reaches through a patch (an entry jump, a jump
// or call written at a site, a method-table or import slot) holds a HookGuard (the plain count: a hook the render
// thread alone enters) or an EntryGuard (the interlocked count: any thread) before anything else; the two
// model-release hooks count lagb_rel_in_flight by hand, and the naked pacing_stub's one call, on_pacing, holds the
// HookGuard (a debug build's `debug unload hold` passes Present on before the guard, as a frame that never reaches
// the add-on). The unload restores the tables, then waits for all three counts to be zero, so the DLL is not freed
// under a running hook (engine_life.cpp defines them). Code emitted into the code page (the thunks, trampolines and
// stubs) is outside the image and never freed.
extern "C" {
// hooks in flight on the render thread (plain increments: the unload path only waits for zero)
extern volatile LONG lagb_in_hook;
// model-release hooks in flight on the client's loader thread (interlocked: another thread)
extern volatile LONG lagb_rel_in_flight;
// entry hooks on client functions in flight, any thread (interlocked)
extern volatile LONG lagb_entry_in_flight;
// the thread Present last ran on: a model release seen on another thread is queued for it
extern DWORD lagb_render_tid;
// Teardown is requested by the unload thread and performed by the render thread inside Present, or by the unload thread
// when no frame comes; the claim (teardown_claim) lets only one of them do it.
extern volatile LONG lagb_teardown_req;
extern volatile LONG lagb_teardown_done;
}

// a debug build also sums each hook's cycles under its trace id (DebugHookAccount in debug.h)
struct HookGuard {
    LAGB_DEBUG_ONLY(DebugHookAccount account);
    __attribute__((always_inline)) HookGuard() {
        ++lagb_in_hook;
        LAGB_DEBUG_ONLY(debug_hook_account_begin(account));
        LAGB_DEBUG_ONLY(debug_hook_in(__builtin_return_address(0), __builtin_frame_address(0)));
    }
    ~HookGuard() {
        LAGB_DEBUG_ONLY(debug_hook_out(current_hook_id_));
        LAGB_DEBUG_ONLY(debug_hook_account_end(account));
        --lagb_in_hook;
    }
};
// a hook entered from a patched client function: counted so the unload never unmaps the DLL while one is on a stack.
// The zone-change job runs the frame loop inside its call to the original, so a teardown at Present can come inside
// such a hook.
struct EntryGuard {
    __attribute__((always_inline)) EntryGuard() {
        InterlockedIncrement(&lagb_entry_in_flight);
        LAGB_DEBUG_ONLY(debug_entry_in(__builtin_return_address(0)));
    }
    ~EntryGuard() {
        LAGB_DEBUG_ONLY(debug_entry_out());
        InterlockedDecrement(&lagb_entry_in_flight);
    }
};

#endif
