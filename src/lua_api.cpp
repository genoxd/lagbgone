// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the Lua interface (lua_api.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "lua_api.h"
#include "probe.h"
#include "step.h"
#include "skin.h"
#include "zone.h"
#include "layer.h"
#include "share.h"
#include "trim.h"
#include "shadow.h"
#include "glow.h"
#include "input.h"
namespace {
// ---- Lua ------------------------------------------------------------------------
extern "C" {
// 1 under Wine, where the zone batcher is validated and pays off; 0 on Windows, where it is neither
int lagb_on_wine = -1;
}

// quantum_'s two values and the client's logic rates they stand for (step.h: 1 = 60 Hz, kTicksPerSecond, 2 = 30 Hz)
constexpr int kHalfLogicHz = 30;
constexpr float kQuantumAtLogicHz = 1.0f;
constexpr float kQuantumAtHalfLogicHz = 2.0f;

// keynames on|off: whether the key-name cache answers the client's GetKeyNameText calls (input.h)
int lua_api_key_names(lua_State* L) {
    lagb_input_key_names = lua_toboolean(L, 1) ? 1 : 0;
    lua_pushboolean(L, true);
    return 1;
}
// The name the Lua picks its line by. Every numbered failure has the same name: the Lua shows it by its number.
const char* lua_api_start_cause_name(StartResult result) {
    switch (result) {
        case kStartUnknownGameVersion:
            return "unknown_game_version";
        case kStartGameStillStarting:
            return "game_still_starting";
        case kStartAnotherCopyLoaded:
            return "another_copy_loaded";
        case kStartUnloadUnfinished:
            return "unload_unfinished";
        default:
            return "failed_check";
    }
}
// The name the Lua reads the haze pass's check by (native.stats().haze_layer).
const char* lua_api_haze_layer_answer_name() {
    switch (haze_layer_answer_) {
        case kHazeLayerSupported:
            return "supported";
        case kHazeLayerRefused:
            return "refused";
        default:
            return "not_asked";
    }
}
// The name the Lua reads a failure's kind by (native.stats().failures).
const char* lua_api_failure_kind_name(FailureKind kind) {
    switch (kind) {
        case kFailureMatch:
            return "match";
        case kFailureGraphics:
            return "graphics";
        case kFailureSetup:
            return "setup";
        case kFailureOtherAddon:
            return "other_addon";
        default:
            return "note";
    }
}
// A start that failed: false, the cause's name and the result's number.
int lua_api_push_start_failure(lua_State* L, StartResult result) {
    lua_pushboolean(L, 0);
    lua_pushstring(L, lua_api_start_cause_name(result));
    lua_pushinteger(L, static_cast<lua_Integer>(result));
    return 3;
}
// The engine's start: true, or false with the cause's name and the result's number.
int lua_api_install(lua_State* L) {
    const StartResult result = install();
    if (result == kStartSucceeded) {
        lua_pushboolean(L, 1);
        return 1;
    }
    return lua_api_push_start_failure(L, result);
}

// The engine taken out again.
int lua_api_remove(lua_State* L) {
    (void)L;
    remove();
    return 0;
}
// enable on|off: the probe's read-back deferral; off behaves exactly like the client (probe.h)
int lua_api_read_back_deferral(lua_State* L) {
    probe_readback_deferred_ = lua_toboolean(L, 1) != 0;
    return 0;
}
// skin on|off: taken at the frame's end (skin_frame_request)
int lua_api_skin(lua_State* L) {
    InterlockedExchange(&skin_asked_, lua_toboolean(L, 1) ? 1 : 0);
    lua_pushboolean(L, true);
    return 1;
}
// Whether the client runs under Wine, found out once: ntdll exports wine_get_version there.
int lua_api_on_wine(lua_State* L) {
    if (lagb_on_wine < 0) {
        HMODULE ntdll = GetModuleHandleA("ntdll.dll");
        lagb_on_wine = (ntdll && GetProcAddress(ntdll, "wine_get_version")) ? 1 : 0;
    }
    lua_pushboolean(L, lagb_on_wine == 1);
    return 1;
}
// zonebatch on|off: taken at the frame's end (zone_batch_frame_request)
int lua_api_zone_batch(lua_State* L) {
    InterlockedExchange(&zone_batch_asked_, lua_toboolean(L, 1) ? 1 : 0);
    lua_pushboolean(L, true);
    return 1;
}
// The zone batcher's counters as a table, under the keys the Lua reads them by (zone.h says what each counts).
int lua_api_zone_batch_stats(lua_State* L) {
    lua_newtable(L);
    // the counters' keys, in the order of lagb_zone_batch_counts
    const char* counter_names[] = {
        "seen", "batched", "groups", "captured", "capture_failed", "unrecognised", "chunks", "vertices", "indices",
        "flushes", "pool_resets", "shader_failed", "dropped", "groups_one_chunk", "stale"
    };
    constexpr int kCounterPositions = sizeof(counter_names) / sizeof(counter_names[0]);
    static_assert(
        kCounterPositions * sizeof(unsigned int) == sizeof(lagb_zone_batch_counts), "one name for each counter");
    for (int position = 0; position < kCounterPositions; ++position) {
        lua_pushinteger(L, lagb_zone_batch_counts[position]);
        lua_setfield(L, -2, counter_names[position]);
    }
    const char* flush_cause_names[] = {
        "why_blend_dp", "why_blend_dip", "why_up", "why_clear_rt", "why_endscene", "why_present", "why_other"
    };
    constexpr int kFlushCauses = sizeof(flush_cause_names) / sizeof(flush_cause_names[0]);
    for (int cause = 0; cause < kFlushCauses; ++cause) {
        lua_pushinteger(L, lagb_zone_batch_flush_causes[cause]);
        lua_setfield(L, -2, flush_cause_names[cause]);
    }
    // the causes in the order of lagb_zone_batch_unrecognised
    const char* unrecognised_cause_names[] = { "unrec_fixed", "unrec_stride", "unrec_type", "unrec_program" };
    constexpr int kCausesShown = sizeof(unrecognised_cause_names) / sizeof(unrecognised_cause_names[0]);
    for (int cause = 0; cause < kCausesShown; ++cause) {
        lua_pushinteger(L, lagb_zone_batch_unrecognised[cause]);
        lua_setfield(L, -2, unrecognised_cause_names[cause]);
    }
    // bit k: a handle the batcher knows holds the client's k-point-light program (kept by the render thread)
    lua_pushinteger(L, zone_batch_programs_);
    lua_setfield(L, -2, "programs");
    lua_pushboolean(L, lagb_zonebatch != 0);
    lua_setfield(L, -2, "on");
    return 1;
}
// fx share on|off (nil leaves it): the switch, then the counters
int lua_api_effect_share(lua_State* L) {
    if (!lua_isnoneornil(L, 1)) {
        lagb_capshare = lua_toboolean(L, 1) ? 1 : 0;
    }
    lua_newtable(L);
    lua_pushboolean(L, lagb_capshare != 0);
    lua_setfield(L, -2, "on");
    lua_pushboolean(L, capture_surface_ != nullptr);
    lua_setfield(L, -2, "target");
    lua_pushboolean(L, capture_texture_ != nullptr);
    lua_setfield(L, -2, "texture");
    lua_pushboolean(L, capture_frame_texture_ != nullptr);
    lua_setfield(L, -2, "world");
    lua_pushinteger(L, static_cast<lua_Integer>(capture_copy_width_));
    lua_setfield(L, -2, "big_w");
    lua_pushinteger(L, static_cast<lua_Integer>(capture_copy_height_));
    lua_setfield(L, -2, "big_h");
    lua_pushinteger(L, static_cast<lua_Integer>(lagb_capshare_div));
    lua_setfield(L, -2, "div");
    // the counters' keys, in the order of the array
    static const char* names[] = {
        "copies", "shared", "by_draw", "by_switch", "redirected", "frames", "passed", "region", "fans", "batches",
        "models", "composed"
    };
    constexpr int kCounterPositions = sizeof(names) / sizeof(names[0]);
    static_assert(kCounterPositions * sizeof(unsigned int) == sizeof(lagb_capshare_stats), "one name for each counter");
    lua_pushboolean(L, lagb_capshare_batch != 0);
    lua_setfield(L, -2, "batch");
    for (int position = 0; position < kCounterPositions; ++position) {
        lua_pushinteger(L, static_cast<lua_Integer>(lagb_capshare_stats[position]));
        lua_setfield(L, -2, names[position]);
    }
    return 1;
}
// fx share batch on|off
int lua_api_effect_share_batch(lua_State* L) {
    lagb_capshare_batch = lua_toboolean(L, 1) ? 1 : 0;
    lua_pushboolean(L, true);
    return 1;
}
// fx cut on|off (nil leaves it): the sprite cut's switch; returns it
int lua_api_effect_cut(lua_State* L) {
    if (!lua_isnoneornil(L, 1)) {
        trim_on_ = lua_toboolean(L, 1) ? 1 : 0;
    }
    lua_pushboolean(L, trim_on_ != 0);
    return 1;
}
// fx haze on|off (nil leaves it): the haze pass's switch; returns it
int lua_api_effect_haze(lua_State* L) {
    if (!lua_isnoneornil(L, 1)) {
        haze_on_ = lua_toboolean(L, 1) ? 1 : 0;
    }
    lua_pushboolean(L, haze_on_ != 0);
    return 1;
}
// fx rect on|off (nil leaves it): the switch, then the counters
int lua_api_effect_rectangle(lua_State* L) {
    if (!lua_isnoneornil(L, 1)) {
        lagb_layer_rectangle = lua_toboolean(L, 1) ? 1 : 0;
    }
    lua_newtable(L);
    lua_pushboolean(L, lagb_layer_rectangle != 0);
    lua_setfield(L, -2, "on");
    lua_pushnumber(L, lagb_layer_rectangle_area);
    lua_setfield(L, -2, "area");
    // the counters in the order of lagb_layer_rectangle_counts
    static const char* names[] = {
        "rects", "whole", "unreadable", "behind", "primtype", "readfail", "draws", "stride", "empty", "forced",
        "clipped", "skipped"
    };
    constexpr int kCounters = sizeof(names) / sizeof(names[0]);
    static_assert(kCounters * sizeof(unsigned int) == sizeof(lagb_layer_rectangle_counts), "one name for each counter");
    for (int position = 0; position < kCounters; ++position) {
        lua_pushinteger(L, static_cast<lua_Integer>(lagb_layer_rectangle_counts[position]));
        lua_setfield(L, -2, names[position]);
    }
    return 1;
}
// fx share div N: returns the size asked for, brought inside 1 to 8, which the engine takes at the frame's end
// (capture_resize_apply). Without a number nothing is asked and nothing returned: the size in force is fxshare's div.
int lua_api_effect_share_divisor(lua_State* L) {
    constexpr int kSmallestDivisor = 1;
    constexpr int kLargestDivisor = 8;
    if (!lua_isnumber(L, 1)) {
        return 0;
    }
    const int divisor = static_cast<int>(lua_tointeger(L, 1));
    const LONG asked =
        divisor < kSmallestDivisor ? kSmallestDivisor : divisor > kLargestDivisor ? kLargestDivisor : divisor;
    InterlockedExchange(&capture_divisor_wanted_, asked);
    lua_pushinteger(L, asked);
    return 1;
}
// glow on|off: taken at the next frame's end (glow.h's lagb_glow_req)
int lua_api_glow(lua_State* L) {
    InterlockedExchange(&lagb_glow_req, lua_toboolean(L, 1) ? 1 : 0);
    lua_pushboolean(L, true);
    return 1;
}
// fx lowres div N (brought inside 1 to 8; without a number nothing changes): the effects layer is made at the frame's
// size over N. Returns the divisor as it stands.
int lua_api_effect_layer_divisor(lua_State* L) {
    if (lua_isnumber(L, 1)) {
        constexpr float kSmallestDivisor = 1.0f;
        constexpr float kLargestDivisor = 8.0f;
        float divisor = static_cast<float>(lua_tonumber(L, 1));
        divisor = divisor < kSmallestDivisor ? kSmallestDivisor : divisor > kLargestDivisor ? kLargestDivisor : divisor;
        if (divisor != lagb_layer_divisor) {
            lagb_layer_divisor = divisor;
            InterlockedExchange(&layer_divisor_changed_, 1);
        }
    }
    lua_pushnumber(L, lagb_layer_divisor);
    return 1;
}
// glow div N: returns the size asked for, which the engine takes at the frame's end (glow_divisor_apply)
int lua_api_glow_divisor(lua_State* L) {
    // the three sizes the glow is made at
    constexpr LONG kSmallestDivisor = 2;
    constexpr LONG kMiddleDivisor = 4;
    constexpr LONG kLargestDivisor = 8;
    int asked = static_cast<int>(lua_tointeger(L, 1));
    const LONG divisor =
        asked >= kLargestDivisor ? kLargestDivisor : asked >= kMiddleDivisor ? kMiddleDivisor : kSmallestDivisor;
    InterlockedExchange(&glow_divisor_asked_, divisor);
    lua_pushinteger(L, divisor);
    return 1;
}
// glow spread N (glow.h's lagb_glow_spread says what 0 and a number above it mean)
int lua_api_glow_spread(lua_State* L) {
    lagb_glow_spread = static_cast<float>(lua_tonumber(L, 1));
    lua_pushboolean(L, true);
    return 1;
}
// The glow's counters as a table (glow.h says what each counts), with the switch and the divisor.
int lua_api_glow_stats(lua_State* L) {
    lua_newtable(L);
    static const char* names[] = { "shrinks", "rings", "copies", "width", "height", "failures", "hooks", "client" };
    constexpr int kCounters = sizeof(names) / sizeof(names[0]);
    for (int position = 0; position < kCounters; ++position) {
        lua_pushinteger(L, lagb_glow_stats[position]);
        lua_setfield(L, -2, names[position]);
    }
    lua_pushboolean(L, lagb_glow != 0);
    lua_setfield(L, -2, "on");
    lua_pushinteger(L, lagb_glow_div);
    lua_setfield(L, -2, "div");
    return 1;
}
// fx lowres on|off, or the layer's mode as a number (layer.h's lagb_layer_mode)
int lua_api_effect_layer(lua_State* L) {
    lagb_layer_mode = lua_isnumber(L, 1) ? static_cast<int>(lua_tointeger(L, 1)) : (lua_toboolean(L, 1) ? 1 : 0);
    lua_pushboolean(L, true);
    return 1;
}
// bgacquire on|off: switching it on puts the DirectInput hook in first, and it stays off when that fails. Returns
// whether that went well.
int lua_api_background_acquire(lua_State* L) {
    bool on = lua_toboolean(L, 1) != 0;
    bool ok = true;
    if (on) {
        ok = direct_input_install();
    }
    lagb_input_background_acquire = (on && ok) ? 1 : 0;
    lua_pushboolean(L, ok);
    return 1;
}
// shadowbatch on|off (nil leaves it): asked for the frame's end. Returns the switch as it stands, then the counters.
int lua_api_shadow_batch(lua_State* L) {
    if (!lua_isnoneornil(L, 1)) {
        InterlockedExchange(&lagb_shadow_batch_asked, lua_toboolean(L, 1) ? 1 : 0);
    }
    lua_pushboolean(L, lagb_shadow_batch != 0);
    // the counters, in the order the Lua names them
    constexpr int kCounters = sizeof(lagb_shadow_batch_stats) / sizeof(lagb_shadow_batch_stats[0]);
    for (int position = 0; position < kCounters; ++position) {
        lua_pushinteger(L, static_cast<lua_Integer>(lagb_shadow_batch_stats[position]));
    }
    return 1 + kCounters;
}
// strafeband on|off, or the band in degrees (a number above 0 switches it on, 0 or less off). The band is clamped at
// 20 degrees: the bands of a sector's two boundaries overlap at 22.5. Returns the switch, the band and whether the
// strafe hook is in place.
int lua_api_strafe_band(lua_State* L) {
    constexpr float kWidestBandDegrees = 20.0f;
    if (lua_isnumber(L, 1)) {
        float degrees = static_cast<float>(lua_tonumber(L, 1));
        lagb_strafe_band = degrees > 0.0f ? 1 : 0;
        if (degrees > 0.0f) {
            lagb_strafe_band_deg = degrees < kWidestBandDegrees ? degrees : kWidestBandDegrees;
        }
    } else {
        lagb_strafe_band = lua_toboolean(L, 1) ? 1 : 0;
    }
    lua_pushboolean(L, lagb_strafe_band != 0);
    lua_pushnumber(L, lagb_strafe_band_deg);
    lua_pushboolean(L, strafe_hooked_);
    return 3;
}
// motionhold on|off, or the ticks of zero after which a zero motion result stands (a number above 0 switches it on, 0
// or less off). Returns the switch and the ticks.
int lua_api_motion_hold(lua_State* L) {
    if (lua_isnumber(L, 1)) {
        float ticks = static_cast<float>(lua_tonumber(L, 1));
        lagb_motion_hold = ticks > 0.0f ? 1 : 0;
        if (ticks > 0.0f) {
            lagb_motion_hold_ticks = ticks;
        }
    } else {
        lagb_motion_hold = lua_toboolean(L, 1) ? 1 : 0;
    }
    lua_pushboolean(L, lagb_motion_hold != 0);
    lua_pushnumber(L, lagb_motion_hold_ticks);
    return 2;
}
// cursor on|off (set_cursor_feature); returns the switch as it stands
int lua_api_cursor(lua_State* L) {
    set_cursor_feature(lua_toboolean(L, 1) != 0);
    lua_pushboolean(L, lagb_cursor_on != 0);
    return 1;
}
// The skinning's counters as a table, under the keys the Lua reads them by (skin.h says what each counts).
int lua_api_skin_stats(lua_State* L) {
    lua_newtable(L);
    const unsigned int* stats = reinterpret_cast<const unsigned int*>(&lagb_skin_stats);
    const char* names[] = {
        "meshes_built", "build_failed", "too_many_bones", "draws_gpu", "draws_fallback", "refreshes_gpu",
        "point_lights_seen", "shader_ok", "palette_uploads"
    };
    constexpr int kCounters = sizeof(names) / sizeof(names[0]);
    static_assert(kCounters * sizeof(unsigned int) == sizeof(lagb_skin_stats), "one name for each counter");
    for (int position = 0; position < kCounters; ++position) {
        lua_pushinteger(L, static_cast<lua_Integer>(stats[position]));
        lua_setfield(L, -2, names[position]);
    }
    lua_pushboolean(L, lagb_skin != 0);
    lua_setfield(L, -2, "on");
    lua_pushinteger(L, lagb_skin_audit[kSkinAuditSpotLights]);
    lua_setfield(L, -2, "spot_lights");
    lua_pushinteger(L, lagb_skin_audit[kSkinAuditNoNormalize]);
    lua_setfield(L, -2, "normalize_off");
    lua_pushinteger(L, lagb_skin_audit[kSkinAuditIncompatibleHandle]);
    lua_setfield(L, -2, "other_handle");
    lua_pushinteger(L, lagb_skin_watch[kSkinWatchIdentityCaptures]);
    lua_setfield(L, -2, "identity_palettes");
    lua_pushinteger(L, lagb_skin_watch[kSkinWatchScatteredCaptures]);
    lua_setfield(L, -2, "scattered_palettes");
    lua_pushinteger(L, lagb_skin_watch[kSkinWatchStaleDraws]);
    lua_setfield(L, -2, "stale_draws");
    lua_pushinteger(L, lagb_skin_watch[kSkinWatchClientDrawsOfMapped]);
    lua_setfield(L, -2, "client_draws_of_mapped");
    lua_pushinteger(L, lagb_skin_watch[kSkinWatchClaimsDroppedAtUpload]);
    lua_setfield(L, -2, "claims_dropped");
    lua_pushinteger(L, lagb_skin_watch[kSkinWatchClientDrawsAfterSkip]);
    lua_setfield(L, -2, "stale_client_draws");
    lua_pushinteger(L, lagb_skin_rel[kSkinReleaseModels]);
    lua_setfield(L, -2, "releases");
    lua_pushinteger(L, lagb_skin_rel[kSkinReleaseEntriesDropped]);
    lua_setfield(L, -2, "released_entries");
    lua_pushinteger(L, lagb_skin_rel[kSkinReleasePooledBuffers]);
    lua_setfield(L, -2, "buffer_releases");
    lua_pushinteger(L, lagb_skin_rel[kSkinReleaseClaimsDropped]);
    lua_setfield(L, -2, "claims_released");
    lua_pushinteger(L, skin_live_meshes_);
    lua_setfield(L, -2, "live_entries");
    lua_pushinteger(L, lagb_skin_vbmap[kSkinClaimsNow]);
    lua_setfield(L, -2, "vbmap_keyed");
    lua_pushinteger(L, lagb_skin_audit[kSkinAuditRebuiltSameResource]);
    lua_setfield(L, -2, "rebuilt");
    lua_pushinteger(L, lagb_skin_audit[kSkinAuditSpecular]);
    lua_setfield(L, -2, "specular");
    lua_pushinteger(L, lagb_skin_audit[kSkinAuditExponentialFog]);
    lua_setfield(L, -2, "vertex_fog");
    lua_pushinteger(L, lagb_skin_audit[kSkinAuditStage0TexcoordGeneration]);
    lua_setfield(L, -2, "stage0_texgen");
    lua_pushinteger(L, lagb_skin_audit[kSkinAuditLinearFog]);
    lua_setfield(L, -2, "vfog_draws");
    lua_pushinteger(L, lagb_skin_audit[kSkinAuditLightsDropped]);
    lua_setfield(L, -2, "lights_dropped");
    lua_pushinteger(L, skin_shader_variant_count_);
    lua_setfield(L, -2, "light_configs");
    return 1;
}
// probelag N: the flushes between a visibility test's copy and its read (probe.h), brought inside 1 and one less than
// the pass's sets; returns it
int lua_api_probe_lag(lua_State* L) {
    constexpr int kLeastLag = 1;
    int lag = static_cast<int>(lua_tointeger(L, 1));
    if (lag < kLeastLag) {
        lag = kLeastLag;
    }
    if (lag > kProbePassSets - 1) {
        lag = kProbePassSets - 1;
    }
    probe_lag_ = lag;
    lua_pushinteger(L, lag);
    return 1;
}
// probe defer on|off: each visibility test reads the switch; what is queued when it goes off is drawn at the frame's
// end, as any frame's queue is
int lua_api_probe_defer(lua_State* L) {
    probe_pass_on_ = lua_toboolean(L, 1) != 0;
    lua_pushboolean(L, true);
    return 1;
}

// pol on|off (nil leaves it): asked for the frame's end. Returns the POL budget's, the tick hooks' and the truncation
// stubs' counters as a table.
int lua_api_pol(lua_State* L) {
    if (lua_gettop(L) >= 1 && !lua_isnil(L, 1)) {
        InterlockedExchange(&lagb_pol_req, lua_toboolean(L, 1) ? 1 : 0);
    }
    lua_newtable(L);
    lua_pushinteger(L, pol_job_hooked_ ? 1 : 0);
    lua_setfield(L, -2, "on");
    lua_pushinteger(L, lobby_hooked_ ? 1 : 0);
    lua_setfield(L, -2, "ms");
    lua_pushinteger(L, lagb_pol[kPolStatTableFound]);
    lua_setfield(L, -2, "found");
    lua_pushinteger(L, lagb_pol[kPolStatHighestRetries]);
    lua_setfield(L, -2, "max_retries");
    lua_pushinteger(L, static_cast<lua_Integer>(static_cast<int>(lagb_pol[kPolStatLastErrorResult])));
    lua_setfield(L, -2, "last_code");
    lua_pushinteger(L, lagb_pol[kPolStatLongestRetryMs]);
    lua_setfield(L, -2, "longest_ms");
    lua_pushinteger(L, lagb_pol[kPolStatHolds]);
    lua_setfield(L, -2, "holds");
    lua_pushinteger(L, lagb_pol[kPolStatJobsAtBudget]);
    lua_setfield(L, -2, "fatal");
    lua_pushinteger(L, lagb_pol[kPolStatLobbyFound]);
    lua_setfield(L, -2, "lobby_found");
    lua_pushinteger(L, lagb_pol[kPolStatLobbyHighest]);
    lua_setfield(L, -2, "lobby_max");
    lua_pushinteger(L, lagb_pol[kPolStatLobbyLongestMs]);
    lua_setfield(L, -2, "lobby_longest_ms");
    lua_pushinteger(L, lagb_pol[kPolStatLobbyHolds]);
    lua_setfield(L, -2, "lobby_holds");
    lua_pushinteger(L, lagb_tick_undo[kTickHooksInstalled]);
    lua_setfield(L, -2, "tick_hooks");
    {
        unsigned int undos = lagb_tick_undo[kTickEffectColourStepsAtZero];
        for (int hook = kTickUndoShutdownFlush; hook <= kTickUndoCameraHold; ++hook) {
            undos += lagb_tick_undo[hook];
        }
        lua_pushinteger(L, undos);
        lua_setfield(L, -2, "tick_undos");
    }
    lua_pushinteger(L, clone_patched_ ? 1 : 0);
    lua_setfield(L, -2, "clone");
    lua_pushinteger(L, lagb_trunc[kTruncationStatSitesMatched]);
    lua_setfield(L, -2, "trunc_found");
    lua_pushinteger(L, lagb_trunc[kTruncationStatSitesPatched]);
    lua_setfield(L, -2, "trunc_patched");
    lua_pushinteger(L, lagb_trunc[kTruncationStatStubCalls]);
    lua_setfield(L, -2, "trunc_calls");
    lua_pushinteger(L, lagb_trunc[kTruncationStatStreamAnswers]);
    lua_setfield(L, -2, "trunc_stream");
    return 1;
}
// truestep on|off: taken at the frame's end (truestep_frame_request); the answer says what was asked. The engine's
// start (install) puts the frame step in itself.
int lua_api_truestep(lua_State* L) {
    InterlockedExchange(&truestep_asked_, lua_toboolean(L, 1) ? 1 : 0);
    lua_pushboolean(L, 1);
    return 1;
}

// logic 30|60: the pace whole-tick consumers advance at (quantum_: two ticks at 30, one at anything else)
int lua_api_logic(lua_State* L) {
    int logic_hz = static_cast<int>(lua_tointeger(L, 1));
    quantum_ = logic_hz == kHalfLogicHz ? kQuantumAtHalfLogicHz : kQuantumAtLogicHz;
    return 0;
}

// The Lua's word about a cutscene: whether one plays, its cap in fps (0 or less: none) and the fastcs setting
// (step.h's cutscene_active_, cutscene_fps_ and cutscene_fast_).
int lua_api_cutscene(lua_State* L) {
    cutscene_active_ = lua_toboolean(L, 1) != 0;
    int fps = static_cast<int>(lua_tointeger(L, 2));
    cutscene_fps_ = fps < 0 ? 0 : fps;
    cutscene_fast_ = lua_toboolean(L, 3) != 0;
    return 0;
}
// fps N: a cap of N frames per second; 0: no cap; any negative number: auto. Taken at the frame's end
// (frame_cap_frame_request).
int lua_api_fps(lua_State* L) {
    const int setting = static_cast<int>(lua_tointeger(L, 1));
    InterlockedExchange(&frame_cap_asked_, setting < 0 ? kFrameCapAuto : setting);
    return 0;
}

// The engine's state and counters as one table, under the keys the Lua reads them by.
int lua_api_stats(lua_State* L) {
    lua_newtable(L);
#define LAGB_STAT(name) \
    lua_pushinteger(L, static_cast<lua_Integer>(probe_readback_stats_.name)); \
    lua_setfield(L, -2, #name)
    LAGB_STAT(calls);
    LAGB_STAT(deferred);
    LAGB_STAT(synchronous);
    LAGB_STAT(lock_failures);
    LAGB_STAT(copy_failures);
    LAGB_STAT(states);
    LAGB_STAT(surfaces);
#undef LAGB_STAT
    lua_pushboolean(L, probe_readback_hooked_);
    lua_setfield(L, -2, "hooked");
    lua_pushinteger(L, static_cast<lua_Integer>(lagb_rehook[kRehooksAtEndStateBlock] + lagb_rehook[kRehooksAtPresent]));
    lua_setfield(L, -2, "rehooks");
    lua_pushinteger(
        L, static_cast<lua_Integer>(lagb_rehook[kRehookSlotsAtEndStateBlock] + lagb_rehook[kRehookSlotsAtPresent]));
    lua_setfield(L, -2, "rehook_slots");
    lua_pushboolean(L, probe_readback_deferred_);
    lua_setfield(L, -2, "enabled");
    // the failures kept, in the order they were reported: each its kind, its name and its site (0: the name has one)
    lua_newtable(L);
    const LONG failures_reported = failure_count_;
    const LONG failures_kept = failures_reported < kFailuresKept ? failures_reported : kFailuresKept;
    int failures_listed = 0;
    for (LONG index = 0; index < failures_kept; ++index) {
        const char* name = failures_[index].name;
        if (!name) {
            continue;
        }
        lua_newtable(L);
        lua_pushstring(L, lua_api_failure_kind_name(failures_[index].kind));
        lua_setfield(L, -2, "kind");
        lua_pushstring(L, name);
        lua_setfield(L, -2, "name");
        lua_pushinteger(L, static_cast<lua_Integer>(failures_[index].site));
        lua_setfield(L, -2, "site");
        lua_rawseti(L, -2, ++failures_listed);
    }
    lua_setfield(L, -2, "failures");
    lua_pushinteger(L, static_cast<lua_Integer>(failures_reported - failures_kept));
    lua_setfield(L, -2, "failures_not_kept");
    lua_pushstring(L, lua_api_haze_layer_answer_name());
    lua_setfield(L, -2, "haze_layer");
    lua_pushstring(L, dxvk_build_release());
    lua_setfield(L, -2, "dxvk_build");
    lua_pushboolean(L, truestep_on_);
    lua_setfield(L, -2, "truestep");
    lua_pushnumber(L, fraction_step_);
    lua_setfield(L, -2, "step");
    lua_pushnumber(L, whole_step_);
    lua_setfield(L, -2, "whole");
    lua_pushinteger(L, static_cast<lua_Integer>(quantum_ == kQuantumAtHalfLogicHz ? kHalfLogicHz : kTicksPerSecond));
    lua_setfield(L, -2, "logic_hz");
    lua_pushinteger(L, frame_cap_fps_);
    lua_setfield(L, -2, "fps_cap");
    lua_pushboolean(L, cutscene_active_);
    lua_setfield(L, -2, "cutscene");
    lua_pushinteger(L, cutscene_fps_);
    lua_setfield(L, -2, "cutscene_fps");
    lua_pushboolean(L, cutscene_fast_);
    lua_setfield(L, -2, "cutscene_fast");
    lua_pushinteger(L, static_cast<lua_Integer>(truestep_stats_.frames));
    lua_setfield(L, -2, "frames");
    lua_pushinteger(L, probe_ring_depth_);
    lua_setfield(L, -2, "probe_depth");
    lua_pushboolean(L, probe_pass_hooked_);
    lua_setfield(L, -2, "probe_pass");
    lua_pushboolean(L, probe_pass_on_);
    lua_setfield(L, -2, "probe_defer");
    lua_pushinteger(L, static_cast<lua_Integer>(probe_stats_.last_frame));
    lua_setfield(L, -2, "probe_last_frame");
    lua_pushinteger(L, static_cast<lua_Integer>(probe_pass_stats_.last_rounds));
    lua_setfield(L, -2, "probe_rounds");
    lua_pushinteger(L, static_cast<lua_Integer>(probe_pass_stats_.last_batched));
    lua_setfield(L, -2, "probe_batched");
    lua_pushinteger(L, static_cast<lua_Integer>(probe_pass_stats_.last_fallback));
    lua_setfield(L, -2, "probe_fallback");
    lua_pushinteger(L, static_cast<lua_Integer>(probe_pass_stats_.read_failures));
    lua_setfield(L, -2, "probe_read_failures");
    lua_pushinteger(L, probe_lag_);
    lua_setfield(L, -2, "probe_lag");
    lua_pushboolean(L, probe_pass_failed_);
    lua_setfield(L, -2, "probe_batch_failed");
    lua_pushinteger(L, frame_cap_setting_);
    lua_setfield(L, -2, "fps_mode");
    lua_pushinteger(L, site_sites_found_);
    lua_setfield(L, -2, "sites_found");
    lua_pushinteger(L, lagb_smooth_stats[kSmoothStatSitesPatched]);
    lua_setfield(L, -2, "smooth_found");
    lua_pushinteger(L, lagb_smooth_stats[kSmoothStatSitesListed]);
    lua_setfield(L, -2, "smooth_total");
    lua_pushinteger(L, lagb_smooth_stats[kSmoothStatTurnLoopCalls]);
    lua_setfield(L, -2, "turn_calls");
    lua_pushinteger(L, lagb_smooth_stats[kSmoothStatTurnLoopFractions]);
    lua_setfield(L, -2, "turn_frac");
    lua_pushboolean(L, caret_window_ != nullptr);
    lua_setfield(L, -2, "caret");
    lua_pushboolean(L, lagb_cursor_on != 0);
    lua_setfield(L, -2, "cursor_on");
    lua_pushinteger(L, static_cast<lua_Integer>(lagb_cursor_stats[kCursorStatCallsHeldBack]));
    lua_setfield(L, -2, "cursor_req");
    lua_pushinteger(L, static_cast<lua_Integer>(lagb_cursor_stats[kCursorStatCallsMade]));
    lua_setfield(L, -2, "cursor_calls");
    lua_pushinteger(L, site_sites_total_);
    lua_setfield(L, -2, "sites_total");
    lua_pushinteger(L, site_functions_found_);
    lua_setfield(L, -2, "site_fns_found");
    lua_pushinteger(L, kSiteFunctionCount);
    lua_setfield(L, -2, "site_fns_total");
    lua_pushboolean(L, stock_mode_);
    lua_setfield(L, -2, "stock_mode");
    lua_pushboolean(L, locked_);
    lua_setfield(L, -2, "locked");
    lua_pushinteger(L, cadence_frames_);
    lua_setfield(L, -2, "cadence");
    lua_pushnumber(L, real_ticks_ - delivered_ticks_);
    lua_setfield(L, -2, "drift");
    return 1;
}

// the engine's functions, by the names the Lua calls them
const luaL_Reg lua_api_functions_[] = {
    { "install", lua_api_install },
    { "remove", lua_api_remove },
    { "enable", lua_api_read_back_deferral },
    { "stats", lua_api_stats },
    { "glow", lua_api_glow },
    { "fxshare", lua_api_effect_share },
    { "fxsharediv", lua_api_effect_share_divisor },
    { "fxlayerdiv", lua_api_effect_layer_divisor },
    { "fxsharebatch", lua_api_effect_share_batch },
    { "fxhaze", lua_api_effect_haze },
    { "fxcut", lua_api_effect_cut },
    { "fxrect", lua_api_effect_rectangle },
    { "glowdiv", lua_api_glow_divisor },
    { "glowspread", lua_api_glow_spread },
    { "glowstats", lua_api_glow_stats },
    { "gbmode", lua_api_effect_layer },
    { "truestep", lua_api_truestep },
    { "pol", lua_api_pol },
    { "logic", lua_api_logic },
    { "fps", lua_api_fps },
    { "cutscene", lua_api_cutscene },
    { "probedefer", lua_api_probe_defer },
    { "probelag", lua_api_probe_lag },
    { "bgacquire", lua_api_background_acquire },
    { "skin", lua_api_skin },
    { "cursor", lua_api_cursor },
    { "motionhold", lua_api_motion_hold },
    { "strafeband", lua_api_strafe_band },
    { "shadowbatch", lua_api_shadow_batch },
    { "keynames", lua_api_key_names },
    { "zonebatch", lua_api_zone_batch },
    { "onwine", lua_api_on_wine },
    { "zonebatchstats", lua_api_zone_batch_stats },
    { "skinstats", lua_api_skin_stats },
    { nullptr, nullptr }
};
// Puts every function of the list, which ends at the entry without a name, into the table on top of the stack.
void lua_api_set_functions(lua_State* L, const luaL_Reg* list) {
    for (const luaL_Reg* function = list; function->name; ++function) {
        lua_pushcfunction(L, function->func);
        lua_setfield(L, -2, function->name);
    }
}
}  // namespace
