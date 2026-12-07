// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone: the engine, compiled as this one translation unit (every part's header, then every part's .cpp).
//
// The client decides whether an actor, a door, a lens flare or a tagged effect is hidden by drawing its box into a
// 16 x 16 render target, copying that target into a lockable surface and locking it to count the visible pixels. The
// lock blocks the main thread until the GPU has finished everything queued before the copy, so with N probes a frame
// the frame holds N full pipeline drains.
//
// The engine replaces the read-back (probe_readback.cpp). Each probe state gets a ring of four private 16 x 16
// system-memory surfaces. A call locks the copy queued one to three calls before (two to four deep as the frame rate
// rises: the GPU has finished it, so the lock returns at once), then queues the copy of this call's result into the
// next surface and returns the count it read. The answer is that many probe calls late.
//
// Nothing here runs at image teardown: no static destructors, no atexit (build.sh refuses both). The Lua side has
// every hook removed before the DLL is unloaded.

#include "engine.h"
#include "core.h"
#include "input.h"
#include "glow.h"
#include "trim.h"
#include "lua_api.h"
#include "zone.h"
#include "probe.h"
#include "skin.h"
#include "shadow.h"
#include "layer.h"
#include "share.h"
#include "step.h"

#include "probe_readback.cpp"
#include "engine_life.cpp"
#include "pacing_signatures.cpp"
#include "site_lists.cpp"
#include "patterns.cpp"
#include "dxvk_rules.cpp"
#include "probe_pass.cpp"
#include "state_cache.cpp"
#include "buffer_mirrors.cpp"
#include "skin_meshes.cpp"
#include "skin_shader.cpp"
#include "model_release.cpp"
#include "skin_draw.cpp"
#include "capture_share.cpp"
#include "haze_equation.cpp"
#include "haze.cpp"
#include "capture_fans.cpp"
#include "hooks_resources.cpp"
#include "layer_target.cpp"
#include "layer_shaders.cpp"
#include "layer_rect.cpp"
#include "layer_draw.cpp"
#include "shadow_batch.cpp"
#include "capture_quad.cpp"
#include "hooks_state.cpp"
#include "pol_budget.cpp"
#include "tick_counters.cpp"
#include "draw_caller.cpp"
#include "avatar_glow.cpp"
#include "patch_scan.cpp"
#include "step_truncations.cpp"
#include "haze_hook.cpp"
#include "pol_frame.cpp"
#include "hooks_frame.cpp"
#include "particle_match.cpp"
#include "trim.cpp"
#include "hooks_draw.cpp"
#include "zone_batch.cpp"
#include "input_hooks.cpp"
#include "cursor.cpp"
#include "hooks_table.cpp"
#include "truestep_state.cpp"
#include "frame_cap.cpp"
#include "smoothing.cpp"
#include "truestep_install.cpp"
#include "lua_api.cpp"

#include "pacing.cpp"

#if LAGB_DEBUG
#include "debug.inl"
#endif

// What the Lua's require("_lagbgone") runs: the table of the engine's functions (a debug build's with them).
extern "C" __declspec(dllexport) int luaopen__lagbgone(lua_State* L) {
    lua_newtable(L);
    lua_api_set_functions(L, lua_api_functions_);
    LAGB_DEBUG_ONLY(lua_api_set_functions(L, debug_functions_));
    return 1;
}
