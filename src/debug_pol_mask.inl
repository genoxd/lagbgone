// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- `pol mask N`: which of the counter hooks the next `pol on` installs, for bisection ----
namespace {
// bit 0 POL retries, 1 lobby tick, 2 shutdown flush, 3 music task, 4 avatar fade, 5 mouse cursor, 6 watchdog, 7
// start-up pause, 8 indicator ramps, 9 camera hold, 10 effect colour step, 11 gamepad re-enumeration, 12 effect script
// seconds, 13 mouse-wheel zoom drain, 14 and 15 the fishing spot re-checks, 16 the emote holds, 17 the step truncation
// stubs, 18 the tag 0x64 gate, 19 the macro executor, 20 the camera breadcrumbs, 21 the GM position trace, 22 the
// network icon stepper. All 23 bits are set until `pol mask` changes them, as a release build installs every hook.
extern "C" {
unsigned int lagb_pol_mask = 0x7fffff;
}
// `pol mask N`: the mask the next `pol on` installs by
int lua_api_pol_mask(lua_State* L) {
    if (lua_isnumber(L, 1)) {
        lagb_pol_mask = static_cast<unsigned int>(lua_tointeger(L, 1));
    }
    return 0;
}
}  // namespace

bool debug_pol_mask_leaves_out(int bit) {
    return (lagb_pol_mask & (1u << bit)) == 0;
}
bool debug_pol_mask_leaves_out_tick_hook(int position) {
    int bit = kDebugPolMaskFirstTickHook + position;
    // the list's hooks take the bits in order, past the two the truncation stubs and the tag gate hold
    if (bit >= kDebugPolMaskTruncationStubs) {
        bit += kDebugPolMaskTagGate - kDebugPolMaskTruncationStubs + 1;
    }
    return debug_pol_mask_leaves_out(bit);
}
