// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- the zone batcher's validation (`zonebatch validate on|off`, `zonebatch dump [diff]`) ----
// read by name from outside, so with C linkage, in a block: a lone extern "C" declaration with a value draws a warning
extern "C" {
int lagb_zonebatch_validate = 0;
// The counts of the comparisons, A being the frame of the client's draws of a run and B that of the groups: [0]
// comparisons, [1] pixels A drew, [2] pixels B drew, [3] pixels both drew, [4] pixels one side drew and the other did
// not (coverage mismatches), [5] pixels both drew with a channel more than 2 apart (colour mismatches), [6] the largest
// channel difference of each pixel both drew, summed until the sum passes 0xf0000000, [7] comparisons that could not
// be made, [8] pixels of A at the key colour (the clear happened), [9] the most colour mismatches of any one
// comparison, [10] runs begun under the validation (those that were neither compared nor counted at [7] ended without
// their groups drawn)
unsigned int lagb_zb_ab[16] = {};
// 1 writes the next compared pair as C:\lagbgone_ab_a.bmp / _b.bmp, 2 the next pair that differs
int lagb_zb_dump = 0;
}

namespace {
// the positions of lagb_zb_ab that `zonebatch validate` alone prints
enum ZoneBatchComparisonPosition {
    kZoneBatchComparisons = 0,
    kZoneBatchComparisonDrawnA = 1,
    kZoneBatchComparisonDrawnB = 2,
    kZoneBatchComparisonOneSideOnly = 4,
    kZoneBatchComparisonColourMismatches = 5,
    kZoneBatchComparisonFailures = 7,
    kZoneBatchComparisonWorstColourMismatches = 9,
    kZoneBatchComparisonRunsBegun = 10
};
// validation as it stood when the run began: switching it mid-run must not split a test
bool zone_batch_run_validate_ = false;
D3DCOLOR zone_batch_validate_key_ = 0;  // the colour the run's frame was cleared to

// The pixel comparison of the zone batcher's validation harness: two renderings of one draw, keyed by alternating
// colours.
void comparison_compare_into(unsigned int* res, D3DCOLOR key, D3DCOLOR other) {
    D3DLOCKED_RECT la, lb;
    if (FAILED(frame_copy_[0]->LockRect(&la, nullptr, D3DLOCK_READONLY))) {
        ++res[7];
        return;
    }
    if (FAILED(frame_copy_[1]->LockRect(&lb, nullptr, D3DLOCK_READONLY))) {
        frame_copy_[0]->UnlockRect();
        ++res[7];
        return;
    }
    ++res[0];
    for (UINT y = 0; y < frame_copy_height_; ++y) {
        const std::uint32_t* pa = reinterpret_cast<const std::uint32_t*>(
            static_cast<const std::uint8_t*>(la.pBits) + y * la.Pitch);
        const std::uint32_t* pb = reinterpret_cast<const std::uint32_t*>(
            static_cast<const std::uint8_t*>(lb.pBits) + y * lb.Pitch);
        for (UINT x = 0; x < frame_copy_width_; ++x) {
            std::uint32_t a = pa[x] & 0xffffffu, b = pb[x] & 0xffffffu;
            // background: proves the clear
            if (a == (key & 0xffffffu)) {
                ++res[8];
            }
            bool da = a != (key & 0xffffffu)
                && a != (other & 0xffffffu), db = b != (key & 0xffffffu)
                && b != (other & 0xffffffu);
            if (!da && !db) {
                continue;
            }
            if (da) {
                ++res[1];
            }
            if (db) {
                ++res[2];
            }
            if (da != db) {
                ++res[4];
                continue;
            }
            ++res[3];
            int dr =
                int((a >> 16) & 255) - int((b >> 16) & 255), dg =
                    int((a >> 8) & 255) - int((b >> 8) & 255), dbb = int(a & 255) - int(b & 255);
            if (dr < 0) {
                dr = -dr;
            }
            if (dg < 0) {
                dg = -dg;
            }
            if (dbb < 0) {
                dbb = -dbb;
            }
            int md = dr > dg ? dr : dg;
            if (dbb > md) {
                md = dbb;
            }
            if (res[6] < 0xf0000000u) {
                res[6] += static_cast<unsigned int>(md);
            }
            if (md > 2) {
                ++res[5];
            }
        }
    }
    frame_copy_[1]->UnlockRect();
    frame_copy_[0]->UnlockRect();
}
// The validation's pair written out as 24-bit BMPs, when `zonebatch dump` asked for it.
void zone_batch_write_bitmap(const char* path, const D3DLOCKED_RECT& lr) {
    write_bitmap(path, lr, frame_copy_width_, frame_copy_height_);
}
void zone_batch_comparison_dump() {
    if (lagb_zb_dump != 1) {
        return;
    }
    D3DLOCKED_RECT la, lb;
    if (FAILED(frame_copy_[0]->LockRect(&la, nullptr, D3DLOCK_READONLY))) {
        return;
    }
    if (FAILED(frame_copy_[1]->LockRect(&lb, nullptr, D3DLOCK_READONLY))) {
        frame_copy_[0]->UnlockRect();
        return;
    }
    zone_batch_write_bitmap("C:\\lagbgone_ab_a.bmp", la);
    zone_batch_write_bitmap("C:\\lagbgone_ab_b.bmp", lb);
    lagb_zb_dump = 0;
    frame_copy_[1]->UnlockRect();
    frame_copy_[0]->UnlockRect();
}
// The flush of a run under the validation. A: the client's draws of this run, on the frame cleared at its start; B: the
// groups on the same clear.
void zone_batch_validate_flush(IDirect3DDevice8* d) {
    IDirect3DSurface8* rt = nullptr;
    D3DSURFACE_DESC sd;
    if (SUCCEEDED(LAGB_ORIGINAL(GetSurfaceFn, kDeviceSlotGetRenderTarget)(d, &rt)) && rt) {
        bool fine = SUCCEEDED(rt->GetDesc(&sd))
            && sd.Width >= 640
            && (sd.Format == D3DFMT_X8R8G8B8 || sd.Format == D3DFMT_A8R8G8B8);
        if (
            fine
                && frame_copy_[0]
                && (frame_copy_width_ != sd.Width || frame_copy_height_ != sd.Height || frame_copy_format_ != sd.Format)
        ) {
            debug_frame_copies_release();
        }
        for (int k = 0; k < 2 && fine; ++k) {
            if ( !frame_copy_[k] && FAILED(d->CreateImageSurface(sd.Width, sd.Height, sd.Format, &frame_copy_[k]))) {
                frame_copy_[k] = nullptr;
                fine = false;
            }
        }
        if (fine) {
            frame_copy_width_ = sd.Width;
            frame_copy_height_ = sd.Height;
            frame_copy_format_ = sd.Format;
            D3DCOLOR key = zone_batch_validate_key_, other = key == 0xffff00ffu ? 0xff00ffffu : 0xffff00ffu;
            HRESULT h1 = LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)( d, rt, nullptr, 0, frame_copy_[0], nullptr);
            {
                IDirect3DSurface8* ds = nullptr;
                LAGB_ORIGINAL(GetSurfaceFn, kDeviceSlotGetDepthStencilSurface)(d, &ds);
                LAGB_ORIGINAL(ClearFn, kDeviceSlotClear)(
                    d, 0, nullptr, D3DCLEAR_TARGET | (ds ? D3DCLEAR_ZBUFFER : 0), key, 1.0f, 0);
                if (ds) {
                    ds->Release();
                }
            }
            zone_batch_draw_groups(d, true);
            HRESULT h2 = LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)( d, rt, nullptr, 0, frame_copy_[1], nullptr);
            if (SUCCEEDED(h1) && SUCCEEDED(h2)) {
                const unsigned int one_side_before = lagb_zb_ab[kZoneBatchComparisonOneSideOnly];
                const unsigned int colour_before = lagb_zb_ab[kZoneBatchComparisonColourMismatches];
                comparison_compare_into(lagb_zb_ab, key, other);
                const unsigned int colour_here = lagb_zb_ab[kZoneBatchComparisonColourMismatches] - colour_before;
                if (colour_here > lagb_zb_ab[kZoneBatchComparisonWorstColourMismatches]) {
                    lagb_zb_ab[kZoneBatchComparisonWorstColourMismatches] = colour_here;
                }
                // `zonebatch dump diff`: the first pair whose comparison found a mismatch is written out
                if (
                    lagb_zb_dump == 2
                        && (
                            lagb_zb_ab[kZoneBatchComparisonOneSideOnly] != one_side_before
                                || lagb_zb_ab[kZoneBatchComparisonColourMismatches] != colour_before)) {
                    lagb_zb_dump = 1;
                }
                zone_batch_comparison_dump();
            } else {
                ++lagb_zb_ab[kZoneBatchComparisonFailures];
            }
        } else {
            ++lagb_zb_ab[kZoneBatchComparisonFailures];
        }
        rt->Release();
    } else {
        ++lagb_zb_ab[kZoneBatchComparisonFailures];
    }
}
volatile LONG debug_zone_validation_asked_ = kDebugNotAsked;  // `zonebatch validate on|off` as the Lua asked it
int lua_api_zone_batch_validate(lua_State* L) {
    InterlockedExchange(&debug_zone_validation_asked_, lua_toboolean(L, 1) ? 1 : 0);
    lua_pushboolean(L, true);
    return 1;
}
// `zonebatch validate` alone: whether the validation is on, and what it has compared
int lua_api_zone_batch_validate_stats(lua_State* L) {
    lua_newtable(L);
    // as numbers, not integers: the pixel counts pass what a Lua integer of this engine holds within 300 comparisons
    lua_pushboolean(L, lagb_zonebatch_validate != 0);
    lua_setfield(L, -2, "on");
    lua_pushnumber(L, static_cast<lua_Number>(lagb_zb_ab[kZoneBatchComparisons]));
    lua_setfield(L, -2, "tests");
    lua_pushnumber(L, static_cast<lua_Number>(lagb_zb_ab[kZoneBatchComparisonDrawnA]));
    lua_setfield(L, -2, "drawn_a");
    lua_pushnumber(L, static_cast<lua_Number>(lagb_zb_ab[kZoneBatchComparisonDrawnB]));
    lua_setfield(L, -2, "drawn_b");
    lua_pushnumber(L, static_cast<lua_Number>(lagb_zb_ab[kZoneBatchComparisonOneSideOnly]));
    lua_setfield(L, -2, "coverage_mismatches");
    lua_pushnumber(L, static_cast<lua_Number>(lagb_zb_ab[kZoneBatchComparisonColourMismatches]));
    lua_setfield(L, -2, "colour_mismatches");
    lua_pushnumber(L, static_cast<lua_Number>(lagb_zb_ab[kZoneBatchComparisonFailures]));
    lua_setfield(L, -2, "failures");
    return 1;
}
int lua_api_zone_batch_dump(lua_State* L) {
    lagb_zb_dump = lua_toboolean(L, 1) ? 2 : 1;
    lua_pushboolean(L, true);
    return 1;
}
}  // namespace

bool debug_zone_run_validated() {
    return zone_batch_run_validate_;
}
void debug_zone_validate_run_begin(IDirect3DDevice8* d) {
    zone_batch_run_validate_ = lagb_zonebatch_validate != 0;
    // the run starts on a cleared frame so the client's draws and the groups can be compared whole
    if (zone_batch_run_validate_) {
        ++lagb_zb_ab[kZoneBatchComparisonRunsBegun];
        IDirect3DSurface8* ds = nullptr;
        LAGB_ORIGINAL(GetSurfaceFn, kDeviceSlotGetDepthStencilSurface)(d, &ds);
        DWORD cf = D3DCLEAR_TARGET | (ds ? D3DCLEAR_ZBUFFER : 0);
        if (ds) {
            ds->Release();
        }
        zone_batch_validate_key_ = (lagb_zb_ab[0] & 1) ? 0xff00ffffu : 0xffff00ffu;
        LAGB_ORIGINAL(ClearFn, kDeviceSlotClear)(d, 0, nullptr, cf, zone_batch_validate_key_, 1.0f, 0);
    }
}
bool debug_zone_validate_passes_draw() {
    return zone_batch_run_validate_;
}
bool debug_zone_validate_draw(IDirect3DDevice8* d) {
    if (!zone_batch_run_validate_) {
        return false;
    }
    zone_batch_validate_flush(d);
    return true;
}
void debug_zone_validation_request_take() {
    const LONG asked = InterlockedExchange(&debug_zone_validation_asked_, kDebugNotAsked);
    if (asked != kDebugNotAsked) {
        lagb_zonebatch_validate = static_cast<int>(asked);
        std::memset(lagb_zb_ab, 0, sizeof(lagb_zb_ab));
    }
}
