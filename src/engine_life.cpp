// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the core (core.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "core.h"
#include "probe.h"
#include "step.h"
#include "skin.h"
#include "zone.h"
#include "layer.h"
#include "share.h"
#include "shadow.h"
#include "glow.h"
#include "input.h"
// The hooks-in-flight counts and the render thread's id (engine.h says what each one counts), defined outside the
// unnamed namespace, where HookGuard and EntryGuard see them. Variables with C linkage are defined inside extern "C" {
// } blocks: a lone extern "C" declaration that gives a value draws a warning.
extern "C" {
volatile LONG lagb_in_hook = 0;
volatile LONG lagb_rel_in_flight = 0;
volatile LONG lagb_entry_in_flight = 0;
DWORD lagb_render_tid = 0;
}
// Teardown is requested by the unload thread and performed by the render thread inside Present, or by the unload thread
// when no frame comes; the claim (teardown_claim) lets only one of them do it.
extern "C" {
volatile LONG lagb_teardown_req = 0;
volatile LONG lagb_teardown_done = 0;
}
namespace {
// ---- the engine's start, its teardown and its unload ----------------------------------------------------------------
// the client's device, taken at install from the probe's shared surface and AddRef'd; released at teardown
IDirect3DDevice8* device_ = nullptr;
// The failures kept for the Lua side. Any thread may report one (the Lua's at the start, the render thread at a frame,
// the unload's), so a place in the list is taken with an interlocked count and an entry's name is written last: the
// Lua's read skips an entry that has no name yet. A failure the list holds is not added again (a part put in a second
// time reports the same ones).
Failure failures_[kFailuresKept];
volatile LONG failure_count_ = 0;
void engine_failure(FailureKind kind, const char* name, unsigned site) {
    const LONG reported = failure_count_;
    const LONG kept = reported < kFailuresKept ? reported : kFailuresKept;
    for (LONG index = 0; index < kept; ++index) {
        const char* kept_name = failures_[index].name;
        if (
            kept_name
                && failures_[index].kind == kind
                && failures_[index].site == site
                && std::strcmp(kept_name, name) == 0) {
            return;
        }
    }
    const LONG place = InterlockedIncrement(&failure_count_) - 1;
    if (place < kFailuresKept) {
        failures_[place].kind = kind;
        failures_[place].site = site;
        failures_[place].name = name;
    }
}
volatile LONG engine_started_ = 0;
bool device_hooks_install();
// re-applies hooks the Direct3D 8 runtime wrote over (native Windows d3d8.dll rewrites the state slots of its device
// table when a state block is recorded); returns the slots re-applied
int device_hooks_rehook();
extern "C" {
unsigned int lagb_rehook[kRehookStatCount] = {};  // see RehookStat
}

// The engine's start: the read-back patch first (without it nothing starts), then each part's hooks and pointers (a
// part that cannot be put in is left out and reports it), then the frame step; the render thread takes the Lua's
// requests from here on.
StartResult install() {
    if (readback_hooked()) {
        return kStartSucceeded;
    }
    if (lagb_teardown_done) {
        return kStartUnloadUnfinished;
    }
    const StartResult readback = probe_readback_install();
    if (readback != kStartSucceeded) {
        return readback;
    }
    // The deferred probe pass and the device hook it needs. Either failing
    // leaves the client's own probe in place; the read-back deferral above
    // still works.
    if (device_hooks_install()) {
        probe_install();
    }
    skin_refresh_hook_install();
    if (shadow_mask_pointer_install()) {
        skin_model_release_install();
        skin_pool_release_install();
    }
    pol_install();
    key_name_install();  // the key-name cache: import patches, restored at teardown
    // the honest frame step, on from the start: put in here, before the render thread may patch (engine_started_); a
    // later `truestep on|off` is taken at the frame's end (truestep_frame_request)
    const StartResult frame_step = truestep_install();
    if (frame_step != kStartSucceeded) {
        return frame_step;
    }
    InterlockedExchange(&engine_started_, 1);
    return kStartSucceeded;
}

void device_hooks_unhook();
void device_hooks_release();

extern bool mirrors_on_;

void blocks_free();
void mirrors_free();
// how long the unload waits for the render thread's teardown at its next Present
constexpr int kPresentWaitMilliseconds = 2500;
// how long it waits for every thread to leave the add-on's hooks
constexpr int kHooksWaitMilliseconds = 30000;
// how long it waits last, before it returns
constexpr int kUnloadEndWaitMilliseconds = 30;
// the teardown happens once: the first to claim it does it, Present or the unload thread's last resort
volatile LONG teardown_claimed_ = 0;
bool teardown_claim() {
    return InterlockedCompareExchange(&teardown_claimed_, 1, 0) == 0;
}
// The teardown's first half: every hook and patch out, the tables and code bytes as they were. Nothing is given up
// here, so a thread still inside a hook finds what it uses.
void teardown_unhook() {
    LAGB_DEBUG_ONLY(debug_sites_remove());
    dxvk_rules_restore();
    direct_input_remove();
    key_name_remove();
    unpatch_set_cursor_calls();
    skin_refresh_hook_remove();
    skin_release_hooks_remove();
    pol_remove();
    truestep_remove();
    probe_pass_remove();
    device_hooks_unhook();
    probe_readback_remove();
    // a debug build's `debug releases` counts the hooks entered from other threads from here on
    LAGB_DEBUG_ONLY(debug_teardown_unhooked());
}
// The second half: the device objects released, the memory freed. The render thread runs it straight after the first
// half (teardown_now), while a thread of the client's may still be inside an entry hook or a model-release hook; the
// unload thread's last resort runs it only once no thread is in a hook.
void teardown_release() {
    LAGB_DEBUG_ONLY(debug_teardown_releasing(true));
    capture_release();
    zone_batch_release_all();
    // while the skinning's notes still say what it has bound on the device: skin_meshes_release hands that back first
    skin_meshes_release();
    skin_set(false);
    skin_flush_pending();
    skin_releases_close();
    probe_pass_release();
    layer_target_release();
    glow_release();
    layer_depth_texture_release();
    shadow_mask_release();
    layer_shaders_release(device_);
    device_hooks_release();
    blocks_free();
    mirrors_free();
    layer_static_vertices_free();
    probe_records_release();
    step_release();
    input_release();
    if (device_) {
        device_->Release();
        device_ = nullptr;
    }
    LAGB_DEBUG_ONLY(debug_teardown_releasing(false));
    lagb_teardown_done = 1;
}
// The whole teardown, on the render thread (h_Present). A call that finds it claimed (by the unload thread's last
// resort) does nothing.
void teardown_now() {
    const bool claimed = teardown_claim();
    // a debug build's `debug releases` counts who asked for it and who found it claimed
    LAGB_DEBUG_ONLY(debug_teardown_asked(claimed));
    if (!claimed) {
        return;
    }
    teardown_unhook();
    teardown_release();
}
// whether the three in-flight counts say no thread is inside a hook
bool no_thread_in_hooks() {
    return lagb_in_hook == 0 && lagb_rel_in_flight == 0 && lagb_entry_in_flight == 0;
}
// waits, a millisecond at a time and kHooksWaitMilliseconds at most, for every thread to leave the hooks
void wait_for_hooks() {
    for (int waited = 0; waited < kHooksWaitMilliseconds && !no_thread_in_hooks(); ++waited) {
        Sleep(1);
    }
}
// The unload thread's teardown when no frame came: the hooks out, every thread out of them, then the objects. A thread
// still inside after the wait may be using the objects: they are kept, and so is the image (remove pins it).
void teardown_last_resort() {
    engine_failure(kFailureNote, "unload without a frame");
    teardown_unhook();
    wait_for_hooks();
    if (no_thread_in_hooks()) {
        teardown_release();
        return;
    }
    LAGB_DEBUG_ONLY(debug_teardown_kept_objects());
    lagb_teardown_done = 1;
}

// The engine's unload (the Lua's thread): the features off, the teardown asked of the render thread and waited for,
// done here as a last resort when no frame comes, and the image kept mapped when a thread is still inside a hook.
void remove() {
    // 1. the read-back deferral, the probe pass and the buffer mirrors off: from here on a read-back is answered the
    // client's way, a visibility test runs the client's own and a buffer lock goes to the device (every other feature
    // stays on until its hook goes out)
    probe_readback_deferred_ = false;
    probe_pass_on_ = false;
    mirrors_on_ = false;
    if (lagb_teardown_done) {
        return;
    }
    // 2. ask the render thread to tear down at its next Present and wait for it
    lagb_teardown_req = 1;
    bool present_hooked = device_hooked();
    // a debug build's count-only mode (`hooks count`) keeps a frame counter on Present, which tears down as well
    LAGB_DEBUG_ONLY(if (debug_count_only_on()) { present_hooked = true; });
    for (int waited = 0; present_hooked && waited < kPresentWaitMilliseconds && !lagb_teardown_done; ++waited) {
        Sleep(1);
    }
    // 3. let every thread leave the DLL's code before it goes: the device hooks (render thread), the model-release
    // hooks (loader thread) and the entry hooks on client functions. One of those, the zone-change job, runs the frame
    // loop inside its call to the original for seconds, so this can take a zone load
    wait_for_hooks();
    if (!lagb_teardown_done) {
        const bool claimed = teardown_claim();
        LAGB_DEBUG_ONLY(debug_teardown_asked(claimed));
        if (claimed) {
            teardown_last_resort();
        } else {
            // a Present took the teardown after the waits above and is still inside it
            wait_for_hooks();
        }
    }
    // still inside after 30 s: keep the image mapped rather than unmap it under a running thread; every patch is
    // already removed, the image is dead weight until the client restarts
    if (!no_thread_in_hooks()) {
        HMODULE this_module = nullptr;
        GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCSTR>(&remove),
            &this_module);
        // the engine stays mapped until the client restarts
        engine_failure(kFailureNote, "unload with a hook still running");
    }
    Sleep(kUnloadEndWaitMilliseconds);
}
}  // namespace
