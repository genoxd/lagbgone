// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- `fx bias N` and `fx rbias N`: the two depth tolerances of the layer's vertex shader (kLayerDepthTolerance and
// kLayerDepthToleranceGrowth in a release build) set by hand ----
// kept with C linkage under their names, in a block: a lone extern "C" declaration with a value draws a warning
extern "C" {
float lagb_fx3_bias = kLayerDepthTolerance;  // `fx bias`: c7.x, in view units
float lagb_fx3_rbias = kLayerDepthToleranceGrowth;  // `fx rbias`: c8.w, times the fragment's distance
}

namespace {
// where the two sit among a layer draw's constants c5 to c9, four floats a register
// (LayerDrawRecord::depth_fog_constants): c7.x and c8.w
constexpr int kLayerDepthToleranceAt = 8;
constexpr int kLayerDepthToleranceGrowthAt = 15;
int lua_api_layer_bias(lua_State* L) {
    lagb_fx3_bias = static_cast<float>(lua_tonumber(L, 1));
    lua_pushboolean(L, true);
    return 1;
}
int lua_api_layer_bias_growth(lua_State* L) {
    lagb_fx3_rbias = static_cast<float>(lua_tonumber(L, 1));
    lua_pushboolean(L, true);
    return 1;
}
}  // namespace

void debug_effect_depth_tolerances(float* constants) {
    constants[kLayerDepthToleranceAt] = lagb_fx3_bias;
    constants[kLayerDepthToleranceGrowthAt] = lagb_fx3_rbias;
}
