// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- `fx range LO HI`: only the draws layer_draw looks at that are numbered LO to HI-1 within their frame take the
// layer; the others are left to the client ----
// kept with C linkage under their names, in a block: a lone extern "C" declaration with a value draws a warning
extern "C" {
int lagb_fx3_lo = 0;
int lagb_fx3_hi = 100000;  // what `fx range` without an end sets too (lagbgone_debug.lua)
}

namespace {
int layer_index_ = 0;  // the draws layer_draw has numbered this frame
int lua_api_layer_range(lua_State* L) {
    lagb_fx3_lo = static_cast<int>(lua_tointeger(L, 1));
    lagb_fx3_hi = static_cast<int>(lua_tointeger(L, 2));
    lua_pushboolean(L, true);
    return 1;
}
}  // namespace

bool debug_effect_range_leaves_out() {
    int k = layer_index_++;
    if (k < lagb_fx3_lo || k >= lagb_fx3_hi) {
        return true;
    }
    effect_record_index_ = static_cast<unsigned>(k);
    return false;
}
void debug_effect_range_frame_end() {
    layer_index_ = 0;
}
