// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- the engine functions only a debug build has: the test commands of lua/lagbgone_debug.lua call them ----
namespace {
// `unhook`: every feature off and the teardown asked of the render thread at its next frame, as the unload does, with
// the add-on left loaded; true once the teardown has happened
int lua_api_unhook(lua_State* L) {
    probe_readback_deferred_ = false;
    probe_pass_on_ = false;
    mirrors_on_ = false;
    lagb_teardown_req = 1;
    lua_pushboolean(L, lagb_teardown_done != 0);
    return 1;
}
}  // namespace

const luaL_Reg debug_functions_[] = {
    { "debug", lua_api_debug },
    { "unhook", lua_api_unhook },
    { "rtcensus", lua_api_render_target_census },
    { "hooksmode", lua_api_hooks_mode },
    { "polmask", lua_api_pol_mask },
    { "traceon", lua_api_trace_on },
    { "cpu", lua_api_cpu },
    { "skinvalidate", lua_api_skin_validate },
    { "skinvalidatestats", lua_api_skin_validate_stats },
    { "skinunreproduced", lua_api_skin_unreproduced },
    { "skinanimationmode", lua_api_skin_animation_mode },
    { "skinab", lua_api_skin_comparison },
    { "zonebatchvalidate", lua_api_zone_batch_validate },
    { "zonebatchvalidatestats", lua_api_zone_batch_validate_stats },
    { "zonebatchdump", lua_api_zone_batch_dump },
    { "zonebatchmode", lua_api_zone_batch_mode },
    { "zonebatchpick", lua_api_zone_batch_pick },
    { "zonebatchprograms", lua_api_zone_batch_programs },
    { "shadowcompare", lua_api_shadow_compare },
    { "shadowcomparestats", lua_api_shadow_compare_stats },
    { "fx3ab", lua_api_layer_comparison },
    { "fx3abrr", lua_api_layer_comparison_frame_modulus },
    { "fx3range", lua_api_layer_range },
    { "fxcensus", lua_api_effect_census },
    { "fx3bias", lua_api_layer_bias },
    { "fx3rbias", lua_api_layer_bias_growth },
    { "fx3dump", lua_api_layer_dump },
    { "framedump", lua_api_frame_dump },
    { "fxrectcheck", lua_api_effect_rectangle_check },
    { "fxrectcheckstats", lua_api_effect_rectangle_check_stats },
    { nullptr, nullptr }
};
