// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- the skinning A/B harness (`skin ab`): one actor draw a frame drawn both ways and compared pixel by pixel ----
// A/B pixel test of one skinned draw per frame (validation mode): the client's fixed-function draw against the skinning
// shader.
extern "C" {
int skin_comparison_mode = 0;  // 1 vertex colour, 2 stage-0 texture, 3 stage-1 texture, 4 as drawn
// 1: the pixel test picks only draws with stage-0 texture generation; 2: only meshes first seen after the command
// (comparison_from_ = the mesh count then)
int skin_comparison_filter = 0;
// [0] runs, [1] completed, [2] drawn A, [3] drawn B, [4] both, [5] coverage mismatches, [6] colour mismatches, [7] sum
// of max diffs, [8] format, [9] width, [10] height, [11] failures, [12] pixels of A at the other comparison's key
// colour (a stale read-back), [13] pixels of A at its own key colour (the clear happened), [14] the worst single
// draw's pixels one side only and [15] its colour mismatches, each per million of the pixels both sides drew of that
// draw, [16] actor draws the comparison could have taken, [17] actor draws it could not take (a mesh not valid, a
// shader handle the mesh's is not compatible with: the skinning leaves those to the client)
unsigned int skin_comparison_counts[18] = {};
// which state groups the reduced modes change: 1 depth, 2 fog, 4 blend/alpha test/stencil, 8 stage-0 alpha op, 16
// colour ops, 32 stage 2 off
unsigned int skin_comparison_mask = 63;
}

namespace {
// the positions of skin_comparison_counts the comparison's own bookkeeping names
enum SkinComparisonPosition {
    kSkinComparisonCoveredBoth = 4,
    kSkinComparisonOneSideOnly = 5,
    kSkinComparisonColourMismatches = 6,
    kSkinComparisonWorstOneSidePerMillion = 14,
    kSkinComparisonWorstColourPerMillion = 15,
    kSkinComparisonDrawsTakeable = 16,
    kSkinComparisonDrawsNotTakeable = 17
};
constexpr double kSkinComparisonPerMillion = 1000000.0;
// The mesh resources the refresh hook has been called for and the client has not released (a release moves the last
// entry into the freed place): the `new` filter takes the entries from the table's count at its command on.
struct MeshInformation {
    void* resource;
};
const int kMeshes = 2048;
MeshInformation meshes_[kMeshes];
int mesh_count_ = 0;
MeshInformation* mesh_find(void* res) {
    for (int i = 0; i < mesh_count_; ++i) {
        if (meshes_[i].resource == res) {
            return &meshes_[i];
        }
    }
    return nullptr;
}
int comparison_from_ = 0;
bool comparison_done_this_frame_ = false;
unsigned int comparison_seen_ = 0, comparison_pick_ = 0, comparison_total_last_ = 1;
// Kept a function of its own: merged into its caller by the compiler, its loop over the frame's pixels runs several
// times slower.
__attribute__((noinline)) void comparison_run(
    IDirect3DDevice8* d, SkinMesh& gm, int variant, D3DPRIMITIVETYPE t, UINT mi, UINT nv, UINT si, UINT n) {
    ++skin_comparison_counts[0];
    IDirect3DSurface8* rt = nullptr;
    if (FAILED(LAGB_ORIGINAL(GetSurfaceFn, kDeviceSlotGetRenderTarget)(d, &rt)) || !rt) {
        ++skin_comparison_counts[11];
        return;
    }
    D3DSURFACE_DESC sd;
    bool ok = SUCCEEDED(rt->GetDesc(&sd))
        && sd.Width >= 640
        && (sd.Format == D3DFMT_X8R8G8B8 || sd.Format == D3DFMT_A8R8G8B8);
    if (!ok) {
        rt->Release();
        ++skin_comparison_counts[11];
        return;
    }
    if (
        frame_copy_[0]
            && (frame_copy_width_ != sd.Width || frame_copy_height_ != sd.Height || frame_copy_format_ != sd.Format)) {
        debug_frame_copies_release();
    }
    for (int k = 0; k < 2; ++k) {
        if (
            !frame_copy_[k]
                && FAILED(device_->CreateImageSurface(sd.Width, sd.Height, sd.Format, &frame_copy_[k]))) {
            frame_copy_[k] = nullptr;
            debug_frame_copies_release();
            rt->Release();
            ++skin_comparison_counts[11];
            return;
        }
    }
    frame_copy_width_ = sd.Width;
    frame_copy_height_ = sd.Height;
    frame_copy_format_ = sd.Format;
    skin_comparison_counts[8] = sd.Format;
    skin_comparison_counts[9] = sd.Width;
    skin_comparison_counts[10] = sd.Height;
    static const D3DRENDERSTATETYPE rs_ids[8] = {
        D3DRS_ZFUNC,
        D3DRS_ZWRITEENABLE,
        D3DRS_FOGENABLE,
        D3DRS_ALPHABLENDENABLE,
        D3DRS_ALPHATESTENABLE,
        D3DRS_STENCILENABLE,
        D3DRS_TEXTUREFACTOR,
        D3DRS_CULLMODE
    };
    DWORD rs_old[8];
    for (int i = 0; i < 8; ++i) {
        rs_old[i] = 0;
        LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(d, rs_ids[i], &rs_old[i]);
    }
    static const D3DTEXTURESTAGESTATETYPE ts_ids[5] = {
        D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1
    };
    DWORD ts_old[4][5];
    for (int s = 0; s < 4; ++s) {
        for (int i = 0; i < 5; ++i) {
            ts_old[s][i] = 0;
            LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(d, s, ts_ids[i], &ts_old[s][i]);
        }
    }
    int mode = skin_comparison_mode;
    unsigned int mk = skin_comparison_mask;
    if (mode != 4) {  // the pixel pipeline reduced to the vertex output under test
        if (mk & 1) {
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, D3DRS_ZFUNC, D3DCMP_ALWAYS);
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, D3DRS_ZWRITEENABLE, FALSE);
        }
        if (mk & 2) {
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, D3DRS_FOGENABLE, FALSE);
        }
        if (mk & 4) {
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, D3DRS_ALPHABLENDENABLE, FALSE);
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, D3DRS_ALPHATESTENABLE, FALSE);
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, D3DRS_STENCILENABLE, FALSE);
        }
        if (mk & 8) {
            LAGB_ORIGINAL(
                SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            LAGB_ORIGINAL(
                SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        }
        if (mk & 32) {
            LAGB_ORIGINAL(
                SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 2, D3DTSS_COLOROP, D3DTOP_DISABLE);
        }
        if (!(mk & 16)) {
        } else if (mode == 1) {
            LAGB_ORIGINAL(
                SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            LAGB_ORIGINAL(
                SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
            LAGB_ORIGINAL(
                SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        } else if (mode == 2) {
            LAGB_ORIGINAL(
                SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            LAGB_ORIGINAL(
                SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            LAGB_ORIGINAL(
                SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        } else {
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, D3DRS_TEXTUREFACTOR, 0xffffffffu);
            LAGB_ORIGINAL(
                SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            LAGB_ORIGINAL(
                SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
            LAGB_ORIGINAL(
                SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 1, D3DTSS_COLOROP, D3DTOP_MODULATE);
            LAGB_ORIGINAL(
                SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            LAGB_ORIGINAL(
                SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, 1, D3DTSS_COLORARG2, D3DTA_CURRENT);
        }
    }
    // alternating, so a stale read-back shows
    const D3DCOLOR key =
        (skin_comparison_counts[0] & 1) ? 0xff00ffffu : 0xffff00ffu, other =
            (skin_comparison_counts[0] & 1) ? 0xffff00ffu : 0xff00ffffu;
    if (mk & 64) {  // footprint only: the frame as it stands, then draw A over it; changed pixels are A's
        HRESULT hb = LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(
            d, rt, nullptr, 0, frame_copy_[0], nullptr);
        LAGB_ORIGINAL(DrawIndexedPrimitiveFn, kDeviceSlotDrawIndexedPrimitive)(d, t, mi, nv, si, n);
        HRESULT ha = LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(
            d, rt, nullptr, 0, frame_copy_[1], nullptr);
        for (int i = 0; i < 8; ++i) {
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, rs_ids[i], rs_old[i]);
        }
        for (int s = 0; s < 4; ++s) {
            for (int i = 0; i < 5; ++i) {
                LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, s, ts_ids[i], ts_old[s][i]);
            }
        }
        rt->Release();
        if (FAILED(hb) || FAILED(ha)) {
            ++skin_comparison_counts[11];
            return;
        }
        D3DLOCKED_RECT la, lb;
        if (FAILED(frame_copy_[0]->LockRect(&la, nullptr, D3DLOCK_READONLY))) {
            ++skin_comparison_counts[11];
            return;
        }
        if (FAILED(frame_copy_[1]->LockRect(&lb, nullptr, D3DLOCK_READONLY))) {
            frame_copy_[0]->UnlockRect();
            ++skin_comparison_counts[11];
            return;
        }
        ++skin_comparison_counts[1];
        for (UINT y = 0; y < frame_copy_height_; ++y) {
            const std::uint32_t* pa = reinterpret_cast<const std::uint32_t*>(
                static_cast<const std::uint8_t*>(la.pBits) + y * la.Pitch);
            const std::uint32_t* pb = reinterpret_cast<const std::uint32_t*>(
                static_cast<const std::uint8_t*>(lb.pBits) + y * lb.Pitch);
            for (UINT x = 0; x < frame_copy_width_; ++x) {
                if ((pa[x] ^ pb[x]) & 0xffffffu) {
                    ++skin_comparison_counts[2];
                }
            }
        }
        frame_copy_[1]->UnlockRect();
        frame_copy_[0]->UnlockRect();
        return;
    }
    LAGB_ORIGINAL(ClearFn, kDeviceSlotClear)(d, 0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, key, 1.0f, 0);
    LAGB_ORIGINAL(DrawIndexedPrimitiveFn, kDeviceSlotDrawIndexedPrimitive)(d, t, mi, nv, si, n);
    HRESULT h1 = LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(d, rt, nullptr, 0, frame_copy_[0], nullptr);
    LAGB_ORIGINAL(ClearFn, kDeviceSlotClear)(d, 0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, key, 1.0f, 0);
    bool drew_b = skin_mesh_draw(d, gm, variant);
    if (drew_b) {
        LAGB_ORIGINAL(DrawIndexedPrimitiveFn, kDeviceSlotDrawIndexedPrimitive)(d, t, mi, nv, si, n);
    }
    HRESULT h2 = LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(d, rt, nullptr, 0, frame_copy_[1], nullptr);
    LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(d, cache_.vertex_shader);
    skin_vertex_shader_bound_ = -1;
    for (int s = 0; s < 2; ++s) {
        if (cache_.stream_known[s]) {
            LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(
                d, s, cache_.stream_buffers[s], cache_.stream_strides[s]);
        }
    }
    skin_vertex_buffer_bound_ = nullptr;
    for (int i = 0; i < 8; ++i) {
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, rs_ids[i], rs_old[i]);
    }
    for (int s = 0; s < 4; ++s) {
        for (int i = 0; i < 5; ++i) {
            LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(d, s, ts_ids[i], ts_old[s][i]);
        }
    }
    rt->Release();
    if (FAILED(h1) || FAILED(h2) || !drew_b) {
        ++skin_comparison_counts[11];
        return;
    }
    D3DLOCKED_RECT la, lb;
    if (FAILED(frame_copy_[0]->LockRect(&la, nullptr, D3DLOCK_READONLY))) {
        ++skin_comparison_counts[11];
        return;
    }
    if (FAILED(frame_copy_[1]->LockRect(&lb, nullptr, D3DLOCK_READONLY))) {
        frame_copy_[0]->UnlockRect();
        ++skin_comparison_counts[11];
        return;
    }
    ++skin_comparison_counts[1];
    const unsigned int both_before = skin_comparison_counts[kSkinComparisonCoveredBoth];
    const unsigned int one_side_before = skin_comparison_counts[kSkinComparisonOneSideOnly];
    const unsigned int colour_before = skin_comparison_counts[kSkinComparisonColourMismatches];
    for (UINT y = 0; y < frame_copy_height_; ++y) {
        const std::uint32_t* pa = reinterpret_cast<const std::uint32_t*>(
            static_cast<const std::uint8_t*>(la.pBits) + y * la.Pitch);
        const std::uint32_t* pb = reinterpret_cast<const std::uint32_t*>(
            static_cast<const std::uint8_t*>(lb.pBits) + y * lb.Pitch);
        for (UINT x = 0; x < frame_copy_width_; ++x) {
            std::uint32_t a = pa[x] & 0xffffffu, b = pb[x] & 0xffffffu;
            if (a == (other & 0xffffffu)) {
                ++skin_comparison_counts[12];
            }
            if (a == (key & 0xffffffu)) {
                ++skin_comparison_counts[13];
            }
            bool da = a != (key & 0xffffffu)
                && a != (other & 0xffffffu), db = b != (key & 0xffffffu)
                && b != (other & 0xffffffu);
            if (!da && !db) {
                continue;
            }
            if (da) {
                ++skin_comparison_counts[2];
            }
            if (db) {
                ++skin_comparison_counts[3];
            }
            if (da != db) {
                ++skin_comparison_counts[5];
                continue;
            }
            ++skin_comparison_counts[4];
            int ar =
                (a >> 16) & 255, ag =
                    (a >> 8) & 255, abl = a & 255, br = (b >> 16) & 255, bg = (b >> 8) & 255, bbl = b & 255;
            int dr = ar - br, dg = ag - bg, dbb = abl - bbl;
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
            if (skin_comparison_counts[7] < 0xf0000000u) {
                skin_comparison_counts[7] += static_cast<unsigned int>(md);
            }
            if (md > 2) {
                ++skin_comparison_counts[6];
            }
        }
    }
    // this draw on its own: the sums over every draw hide one draw that is wrong all over. A draw where one side
    // covered pixels and none were covered by both counts a whole million.
    const unsigned int both = skin_comparison_counts[kSkinComparisonCoveredBoth] - both_before;
    const unsigned int one_side = skin_comparison_counts[kSkinComparisonOneSideOnly] - one_side_before;
    const unsigned int colour = skin_comparison_counts[kSkinComparisonColourMismatches] - colour_before;
    const unsigned int one_side_per_million = both
        ? static_cast<unsigned int>(one_side * kSkinComparisonPerMillion / both)
        : (one_side ? static_cast<unsigned int>(kSkinComparisonPerMillion) : 0);
    const unsigned int colour_per_million = both
        ? static_cast<unsigned int>(colour * kSkinComparisonPerMillion / both)
        : 0;
    if (one_side_per_million > skin_comparison_counts[kSkinComparisonWorstOneSidePerMillion]) {
        skin_comparison_counts[kSkinComparisonWorstOneSidePerMillion] = one_side_per_million;
    }
    if (colour_per_million > skin_comparison_counts[kSkinComparisonWorstColourPerMillion]) {
        skin_comparison_counts[kSkinComparisonWorstColourPerMillion] = colour_per_million;
    }
    frame_copy_[1]->UnlockRect();
    frame_copy_[0]->UnlockRect();
}
// `skin ab MODE [MASK [FILTER]]` as the Lua asked it (pending: written, not yet taken)
volatile LONG debug_skin_comparison_pending_ = 0;
int debug_skin_comparison_mode_asked_ = 0, debug_skin_comparison_filter_asked_ = 0;
bool debug_skin_comparison_mask_given_ = false;
unsigned int debug_skin_comparison_mask_asked_ = 0;
// false: the switch asked before is not taken yet
int lua_api_skin_comparison(lua_State* L) {
    if (InterlockedCompareExchange(&debug_skin_comparison_pending_, 0, 0)) {
        lua_pushboolean(L, false);
        return 1;
    }
    debug_skin_comparison_mode_asked_ = static_cast<int>(lua_tointeger(L, 1));
    debug_skin_comparison_mask_given_ = lua_gettop(L) >= 2;
    debug_skin_comparison_mask_asked_ = static_cast<unsigned int>(lua_tointeger(L, 2));
    debug_skin_comparison_filter_asked_ = lua_gettop(L) >= 3 ? static_cast<int>(lua_tointeger(L, 3)) : 0;
    InterlockedExchange(&debug_skin_comparison_pending_, 1);
    lua_pushboolean(L, true);
    return 1;
}
}  // namespace

bool debug_skin_comparison_draw(IDirect3DDevice8* d, D3DPRIMITIVETYPE t, UINT mi, UINT nv, UINT si, UINT n) {
    if (skin_comparison_mode && lagb_skin_validate && !lagb_skin && cache_.vertex_shader_known && cache_.stream_known[0]) {
        SkinClaim* vm = skin_claim_find(cache_.stream_buffers[0]);
        // a position buffer the skinning has claimed: an actor's draw
        const bool actor_draw = vm && vm->variant < 2 && vm->mesh;
        bool want = actor_draw && vm->mesh->valid && skin_handle_compatible(d, cache_.vertex_shader, vm->mesh->handle);
        if (actor_draw) {
            ++skin_comparison_counts[want ? kSkinComparisonDrawsTakeable : kSkinComparisonDrawsNotTakeable];
        }
        if (want && skin_comparison_filter == 1) {
            DWORD t0 = 0;
            LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(d, 0, D3DTSS_TEXCOORDINDEX, &t0);
            want = (t0 & 0xffff0000u) != 0;
        } else if (want && skin_comparison_filter == 2) {
            MeshInformation* mi_ = mesh_find(vm->mesh->resource);
            want = mi_ && static_cast<int>(mi_ - meshes_) >= comparison_from_;
        }
        if (want) {
            unsigned int k = comparison_seen_++;
            if (!comparison_done_this_frame_ && k == comparison_pick_ % comparison_total_last_) {
                comparison_done_this_frame_ = true;
                comparison_run(d, *vm->mesh, vm->variant, t, mi, nv, si, n);
                return true;
            }
        }
    }
    return false;
}
void debug_skin_comparison_frame_end() {
    comparison_done_this_frame_ = false;
    comparison_total_last_ = comparison_seen_ ? comparison_seen_ : 1;
    comparison_seen_ = 0;
    ++comparison_pick_;
}
void debug_skin_comparison_mesh_seen(void* resource) {
    MeshInformation* mi = mesh_find(resource);
    if (!mi && mesh_count_ < kMeshes) {
        mi = &meshes_[mesh_count_++];
        mi->resource = resource;
    }
}
void debug_skin_comparison_mesh_released(void* resource) {
    for (int i = 0; i < mesh_count_; ++i) {
        if (meshes_[i].resource == resource) {
            meshes_[i] = meshes_[--mesh_count_];
            break;
        }
    }
}
void debug_skin_comparison_request_take() {
    if (!InterlockedCompareExchange(&debug_skin_comparison_pending_, 0, 0)) {
        return;
    }
    skin_comparison_mode = debug_skin_comparison_mode_asked_;
    if (debug_skin_comparison_mask_given_) {
        skin_comparison_mask = debug_skin_comparison_mask_asked_;
    }
    skin_comparison_filter = debug_skin_comparison_filter_asked_;
    if (skin_comparison_filter == 2) {
        comparison_from_ = mesh_count_;
    }
    std::memset(skin_comparison_counts, 0, sizeof(skin_comparison_counts));
    InterlockedExchange(&debug_skin_comparison_pending_, 0);
}
