// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- `fx rect check N`: the next N rectangle paints read the layer's buffer back first and count the texels with
// content outside the rectangle ----
// kept with C linkage under its name, in a block: a lone extern "C" declaration with a value draws a warning
extern "C" {
int lagb_fx3_rect_check = 0;  // the paints still to be checked
}

namespace {
// the check's counts, by position in layer_rectangle_check_counts_
enum LayerRectangleCheckPosition {
    kLayerRectangleChecks = 0,
    kLayerRectangleChecksOut = 1,  // checks that found content outside
    kLayerRectangleTexelsOut = 2,  // texels outside, in all
    kLayerRectangleWorstOut = 3,  // the worst distance outside, in layer texels
    kLayerRectangleCheckFailures = 4,
    kLayerRectangleCheckCounts = 5
};
unsigned int layer_rectangle_check_counts_[kLayerRectangleCheckCounts] = {};
// `fx rect check`: the buffer read back before the paint; a texel with content outside the rectangle is a miss
void layer_rectangle_check(IDirect3DDevice8* d, float u0, float u1, float v0, float v1) {
    --lagb_fx3_rect_check;
    ++layer_rectangle_check_counts_[kLayerRectangleChecks];
    IDirect3DSurface8* sys = nullptr;
    if (!layer_surface_ || FAILED(d->CreateImageSurface(layer_width_, layer_height_, D3DFMT_A8R8G8B8, &sys)) || !sys) {
        ++layer_rectangle_check_counts_[kLayerRectangleCheckFailures];
        return;
    }
    RECT rc = { 0, 0, static_cast<LONG>(layer_width_), static_cast<LONG>(layer_height_) };
    POINT at = { 0, 0 };
    D3DLOCKED_RECT lr;
    if (
        FAILED(d->CopyRects(layer_surface_, &rc, 1, sys, &at)) || FAILED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))
    ) {
        ++layer_rectangle_check_counts_[kLayerRectangleCheckFailures];
        sys->Release();
        return;
    }
    int tx0 =
        static_cast<int>(std::floor(u0 * layer_width_)), tx1 =
            static_cast<int>(std::ceil(u1 * layer_width_)), ty0 = static_cast<int>(
                std::floor(v0 * layer_height_)), ty1 = static_cast<int>(std::ceil(v1 * layer_height_));
    unsigned out = 0, worst = 0;
    for (int y = 0; y < static_cast<int>(layer_height_); ++y) {
        const DWORD* row = reinterpret_cast<const DWORD*>(static_cast<const std::uint8_t*>(lr.pBits) + y * lr.Pitch);
        for (int x = 0; x < static_cast<int>(layer_width_); ++x) {
            if (x >= tx0 && x < tx1 && y >= ty0 && y < ty1) {
                continue;
            }
            if (!row[x]) {
                continue;
            }
            ++out;
            int dx =
                x < tx0 ? tx0 - x : x >= tx1 ? x - tx1 + 1 : 0, dy = y < ty0 ? ty0 - y : y >= ty1 ? y - ty1 + 1 : 0;
            unsigned dd = static_cast<unsigned>(dx > dy ? dx : dy);
            if (dd > worst) {
                worst = dd;
            }
        }
    }
    sys->UnlockRect();
    sys->Release();
    if (out) {
        ++layer_rectangle_check_counts_[kLayerRectangleChecksOut];
        layer_rectangle_check_counts_[kLayerRectangleTexelsOut] += out;
        if (worst > layer_rectangle_check_counts_[kLayerRectangleWorstOut]) {
            layer_rectangle_check_counts_[kLayerRectangleWorstOut] = worst;
        }
    }
}
int lua_api_effect_rectangle_check(lua_State* L) {
    lagb_fx3_rect_check = static_cast<int>(lua_tointeger(L, 1));
    lua_pushboolean(L, true);
    return 1;
}
// the check's counts, as the Lua names them
int lua_api_effect_rectangle_check_stats(lua_State* L) {
    lua_newtable(L);
    lua_pushinteger(L, lagb_fx3_rect_check);
    lua_setfield(L, -2, "pending");
    lua_pushinteger(L, static_cast<lua_Integer>(layer_rectangle_check_counts_[kLayerRectangleChecks]));
    lua_setfield(L, -2, "checks");
    lua_pushinteger(L, static_cast<lua_Integer>(layer_rectangle_check_counts_[kLayerRectangleChecksOut]));
    lua_setfield(L, -2, "checks_out");
    lua_pushinteger(L, static_cast<lua_Integer>(layer_rectangle_check_counts_[kLayerRectangleTexelsOut]));
    lua_setfield(L, -2, "texels_out");
    lua_pushinteger(L, static_cast<lua_Integer>(layer_rectangle_check_counts_[kLayerRectangleWorstOut]));
    lua_setfield(L, -2, "worst");
    lua_pushinteger(L, static_cast<lua_Integer>(layer_rectangle_check_counts_[kLayerRectangleCheckFailures]));
    lua_setfield(L, -2, "failures");
    return 1;
}
}  // namespace

// a rectangle paint about to be made (u0..u1, v0..v1: its texture span): checked while checks are asked for
void debug_effect_rectangle_check(IDirect3DDevice8* d, float u0, float u1, float v0, float v1) {
    if (lagb_fx3_rect_check > 0) {
        layer_rectangle_check(d, u0, u1, v0, v1);
    }
}
