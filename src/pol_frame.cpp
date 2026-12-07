// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the frame step (step.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "step.h"
#include "skin.h"
#include "zone.h"
#include "layer.h"
#include "share.h"
#include "glow.h"
namespace {
// ---- the tick hooks' removal, the POL budget's install, and what is asked of the engine once a frame ----------------
void tick_hooks_remove() {
    TickHook* all[] = {
        &flush_tick_hook_, &music_tick_hook_, &fade_tick_hook_, &mouse_tick_hook_, &watchdog_tick_hook_,
        &startup_pause_tick_hook_, &zone_tick_hook_, &camera_tick_hook_, &effect_colour_tick_hook_, &gamepad_tick_hook_,
        &effect_seconds_tick_hook_, &wheel_tick_hook_, &fishing_tick_hook_, &fishing_sibling_tick_hook_,
        &emote_tick_hook_, &macro_tick_hook_, &breadcrumb_tick_hook_, &game_master_trace_tick_hook_, &sprite_tick_hook_
    };
    for (TickHook* h : all) {
        tick_hook_remove(*h);
    }
    // the other parts' tick hooks, each taken out by its part
    layer_caller_hook_remove();
    glow_hooks_remove();
    haze_hook_remove();
    truncation_sites_remove();
    tag_gate_remove();
}
bool pol_install() {  // the two frame-counted budgets on the zoning path, gated by the 30 Hz pulse
    pol_find();
    if (!lagb_pol_on) {
        return true;
    }
    bool lobby_hook_wanted = lobby_function_ && !lobby_hooked_;
    LAGB_DEBUG_ONLY(if (debug_pol_mask_leaves_out(kDebugPolMaskLobbyTick)) { lobby_hook_wanted = false; });
    if (lobby_hook_wanted) {
        std::memcpy(lobby_saved_, lobby_function_, kPolSavedBytes);
        std::uint8_t jump[kRelativeBranchBytes] = { kX86JumpRelative, 0, 0, 0, 0 };
        std::uint8_t* thunk = register_saving_thunk(reinterpret_cast<void*>(&lobby_tick_hook), 0, true);
        if (!thunk) {
            engine_failure(kFailureSetup, "lobby tick hook");
            return false;
        }
        std::int32_t displacement = static_cast<std::int32_t>(
            reinterpret_cast<std::uintptr_t>(thunk) - (
                reinterpret_cast<std::uintptr_t>(lobby_function_) + kRelativeBranchBytes));
        std::memcpy(jump + 1, &displacement, kDisplacementBytes);
        if (write_code(lobby_function_, jump, kRelativeBranchBytes)) {
            entry_patch_note(lobby_function_, lobby_saved_, kRelativeBranchBytes);
            lobby_hooked_ = true;
        } else {
            engine_failure(kFailureSetup, "lobby tick hook");
            return false;
        }
    }
    bool poljob_hook_wanted = !pol_job_hooked_;
    LAGB_DEBUG_ONLY(if (debug_pol_mask_leaves_out(kDebugPolMaskPolJobRetries)) { poljob_hook_wanted = false; });
    if (poljob_hook_wanted) {
        void* trampoline = nullptr;
        if (
            !entry_hook(
                kPolJobSignature,
                sizeof(kPolJobSignature),
                kPolJobEntryBytes,
                reinterpret_cast<void*>(&pol_job_hook),
                kPolJobArguments,
                false,
                &pol_job_function_,
                pol_job_saved_,
                &trampoline,
                "POL job retry hook")) {
            return false;
        }
        pol_job_original_ = reinterpret_cast<PolJobFn>(trampoline);
        pol_job_hooked_ = true;
    }
    if (!tick_hooks_install()) {
        return false;
    }
    return true;
}
void pol_remove() {
    if (lobby_hooked_) {
        entry_unhook(lobby_function_, lobby_saved_, kRelativeBranchBytes);
        lobby_hooked_ = false;
    }
    if (pol_job_hooked_) {
        entry_unhook(pol_job_function_, pol_job_saved_, kPolJobEntryBytes);
        pol_job_hooked_ = false;
    }
    tick_hooks_remove();
}
// `pol on|off` as the Lua asked it (lagb_pol_req)
void pol_frame_request() {
    if (lagb_pol_req > kPolRequestNone) {
        const LONG wanted = InterlockedExchange(&lagb_pol_req, kPolRequestNone);
        if (wanted != lagb_pol_on) {
            if (wanted) {
                if (pol_install()) {
                    lagb_pol_on = 1;
                }
            } else {
                pol_remove();
                lagb_pol_on = 0;
            }
        }
    }
}
// whether the Lua has asked for anything engine_requests_take takes
inline bool engine_requests_waiting() {
    return lagb_pol_req > kPolRequestNone
        || truestep_asked_ != kTruestepNotAsked
        || frame_cap_asked_ != kFrameCapNotAsked
        || skin_asked_ != kSkinNotAsked
        || zone_batch_asked_ != kZoneBatchNotAsked;
}
// `pol`, `truestep`, `fps`, `skin` and `zonebatch` as the Lua asked them, each by its part. Not inlined: their calls
// stay out of h_Present, which makes this one only when something is asked.
__attribute__((noinline)) void engine_requests_take() {
    pol_frame_request();
    truestep_frame_request();
    frame_cap_frame_request();
    skin_frame_request();
    zone_batch_frame_request();
}
// the hooks asked for since the last frame go in or out, and the switches asked for are taken
void pol_frame_requests() {
    haze_hook_frame();
    glow_frame_request();
    glow_divisor_apply();
    if (engine_requests_waiting()) {
        engine_requests_take();
    }
}
// A job that is retrying: its count against the highest and the budget, and how long its retries have run.
void record_pol_retries(int job_index, const unsigned int* retries, DWORD now) {
    if (*retries > lagb_pol[kPolStatHighestRetries]) {
        lagb_pol[kPolStatHighestRetries] = *retries;
    }
    if (*retries >= kPolRetryBudget && pol_last_retries_[job_index] < kPolRetryBudget) {
        ++lagb_pol[kPolStatJobsAtBudget];
    }
    if (!pol_started_[job_index]) {
        pol_started_[job_index] = now;
    }
    DWORD run = now - pol_started_[job_index];
    if (run > lagb_pol[kPolStatLongestRetryMs]) {
        lagb_pol[kPolStatLongestRetryMs] = run;
    }
}
// The probe: what the client's POL jobs do this frame, into lagb_pol.
void probe_pol_jobs(std::uint8_t* table) {
    DWORD now = GetTickCount();
    // a debug build's slow-frame record reads the active jobs ([8]) and the frames with one ([2])
    LAGB_DEBUG_ONLY(unsigned int active = 0);
    for (int job_index = 0; job_index < kPolJobs; ++job_index) {
        std::uint8_t* job = table + kPolJobsOffset + job_index * kPolJobBytes;
        if (!job[kPolJobActiveOffset]) {
            pol_started_[job_index] = 0;
            pol_last_retries_[job_index] = 0;
            continue;
        }
        LAGB_DEBUG_ONLY(++active);
        int result = *reinterpret_cast<int*>(job + kPolJobResultOffset);
        unsigned int* retries = reinterpret_cast<unsigned int*>(job + kPolJobRetriesOffset);
        if (result < 0) {
            lagb_pol[kPolStatLastErrorResult] = static_cast<unsigned int>(result);
        }
        if (*retries) {
            record_pol_retries(job_index, retries, now);
        } else {
            pol_started_[job_index] = 0;
        }
        pol_last_retries_[job_index] = *retries;
    }
    LAGB_DEBUG_ONLY(lagb_pol[kPolStatActiveJobs] = active);
    LAGB_DEBUG_ONLY(if (active) { ++lagb_pol[kPolStatFramesActive]; });
}
void step_tables_frame();  // smoothing.cpp
void pol_frame() {  // once a frame: the probe
    // nothing is hooked once the teardown is asked: a frame during the unload's last resort would hook code it
    // restored; nor before install has put everything in (engine_started_)
    if (!lagb_teardown_req && engine_started_) {
        pol_frame_requests();
    }
    fallback_frame();
    /* the bytes come from the pacing stub; while it is not running they follow the clock from here */
    if (pacing_stalled()) {
        tick_bytes_update();
    }
    pol_find();
    lobby_frame();
    step_tables_frame();
    skin_flush_pending();
    if (!pol_table_) {
        return;
    }
    std::uint8_t* table = *pol_table_;
    if (!table) {
        return;
    }
    probe_pol_jobs(table);
}
}  // namespace
