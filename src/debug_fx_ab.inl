// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- the effects layer's per-draw comparison (`fx ab`, `fx abrr N`) ----
// A/B of one layer draw: the frame is copied, the draw made by the client's path and copied, the frame put back, the
// draw made through the layer and composited at once and copied, the frame put back again (the client then makes its
// own draw as usual). Pixels the two renderings touched are compared.
// read by name from outside, so with C linkage, in a block: a lone extern "C" declaration with a value draws a
// warning
extern "C" {
// 0 off; otherwise every draw layer_draw accepts (or one a frame, lagb_fx3_ab_rr) is drawn by the client's path and
// then: 1 through the layer, 2 not at all (the copies tested alone), 3 by the client's own draw into the layer's
// target, 4 through the layer's vertex shader with the client's pixel pipeline
int lagb_fx3_ab = 0;
// N: only the accepted draw numbered (frames presented mod N) within its frame is compared, so an effect of up to N
// draws is covered without copying the frame for every draw; 0: every accepted draw
int lagb_fx3_ab_rr = 0;
// [0] tests, [1] pixels A touched, [2] B touched, [3] both, [4] 4x4 blocks (either touched) whose means differ by more
// than 2 steps, [5] failures (a copy of the frame that failed, a layer that could not be bound, a copy that could not
// be read), [6] pixels of the frame that changed between the layer's draw and its composite (it
// should still be the base there)
unsigned int lagb_fx3_ab_res[7] = {};
// accumulated over the tests since the last `fx ab` command: [0] sum of the block differences, [1] blocks either
// touched: the mean difference over the whole run, not the last test's
double lagb_fx3_ab_acc[2] = {};
}

namespace {
// the three copies of the frame a test makes: the base, the client's draw, the layer's
IDirect3DSurface8* layer_comparison_copies_[3] = { nullptr, nullptr, nullptr };
UINT layer_comparison_width_ = 0, layer_comparison_height_ = 0;
D3DFORMAT layer_comparison_format_ = D3DFMT_UNKNOWN;
int layer_accepted_index_ = 0;  // the draws layer_draw has accepted this frame, which `fx abrr` picks from
// Kept a function of its own: merged into its caller by the compiler, a loop over the frame's pixels of the kind of
// the loops here runs several times slower (comparison_run, debug_skin_ab.inl).
__attribute__((noinline)) void layer_comparison_run(IDirect3DDevice8* d, LayerDrawRecord& r, UINT start) {
    // whatever the batchers hold goes onto the frame before the base copy: the bind below flushes them, and with
    // zone batching on that would draw the pending zone geometry between the base and the layer copies
    zone_batch_flush(d, kZoneBatchFlushDeviceChange);
    // the frame, not the layer's target: with other draws of the run already in the layer, the client's path would
    // be drawn into the quarter buffer with no depth test
    if (layer_dirty_) {
        layer_paint(d);
    } else if (layer_bound_) {
        layer_unbind(d);
    }
    IDirect3DSurface8* rt = nullptr;
    if (FAILED(LAGB_ORIGINAL(GetSurfaceFn, kDeviceSlotGetRenderTarget)(d, &rt)) || !rt) {
        ++lagb_fx3_ab_res[5];
        return;
    }
    D3DSURFACE_DESC sd;
    if (FAILED(rt->GetDesc(&sd)) || (sd.Format != D3DFMT_X8R8G8B8 && sd.Format != D3DFMT_A8R8G8B8)) {
        rt->Release();
        ++lagb_fx3_ab_res[5];
        return;
    }
    if (
        layer_comparison_copies_[0]
            && (
                layer_comparison_width_ != sd.Width
                    || layer_comparison_height_ != sd.Height
                    || layer_comparison_format_ != sd.Format)) {
        for (int k = 0; k < 3; ++k) {
            if (layer_comparison_copies_[k]) {
                layer_comparison_copies_[k]->Release();
            }
            layer_comparison_copies_[k] = nullptr;
        }
    }
    for (int k = 0; k < 3; ++k) {
        if (
            !layer_comparison_copies_[k]
                && FAILED(d->CreateImageSurface(sd.Width, sd.Height, sd.Format, &layer_comparison_copies_[k]))) {
            layer_comparison_copies_[k] = nullptr;
            rt->Release();
            ++lagb_fx3_ab_res[5];
            return;
        }
    }
    layer_comparison_width_ = sd.Width;
    layer_comparison_height_ = sd.Height;
    layer_comparison_format_ = sd.Format;
    ++lagb_fx3_ab_res[0];
    // the draw's blend factors, blend enable and depth states from the device into the cache where the cache does not
    // know them, as when the record of the tested draw read them here
    render_state_now(d, D3DRS_SRCBLEND);
    render_state_now(d, D3DRS_DESTBLEND);
    render_state_now(d, D3DRS_ALPHABLENDENABLE);
    render_state_now(d, D3DRS_ZFUNC);
    render_state_now(d, D3DRS_ZENABLE);
    render_state_now(d, D3DRS_ZWRITEENABLE);
    // base
    HRESULT h0 = LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(
        d, rt, nullptr, 0, layer_comparison_copies_[0], nullptr);
    // A: the client's path
    LAGB_ORIGINAL(DrawPrimitiveFn, kDeviceSlotDrawPrimitive)(d, r.primitive_type, start, r.primitive_count);
    HRESULT h1 = LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(
        d, rt, nullptr, 0, layer_comparison_copies_[1], nullptr);
    // back to base
    HRESULT h2 = LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(
        d, layer_comparison_copies_[0], nullptr, 0, rt, nullptr);
    // a copy that failed leaves the picture of an earlier test in its surface, and a layer that could not be bound
    // leaves the layer's side undrawn: neither is a comparison
    bool compared = SUCCEEDED(h0) && SUCCEEDED(h1) && SUCCEEDED(h2);
    // 2: the layer part skipped, which tests the copies alone
    //   // B: the layer, composited at once
    const bool layer_bound = lagb_fx3_ab != 2 && layer_bind(d);
    if (lagb_fx3_ab != 2 && !layer_bound) {
        compared = false;
    }
    if (layer_bound) {
        layer_internal_ = true;
        {
            UINT nv_ = 0, vstride_ = 0;
            int vwhy_ = 0;
            const std::uint8_t* verts_ = layer_draw_vertices(
                d, r.primitive_type, r.primitive_count, start, &nv_, &vstride_, &vwhy_);
            layer_rectangle_add(r, verts_, nv_, vstride_, vwhy_);
        }
        // 3: the client's own fixed-function draw into the layer's target
        if (lagb_fx3_ab == 3) {
            LAGB_ORIGINAL(DrawPrimitiveFn, kDeviceSlotDrawPrimitive)(d, r.primitive_type, start, r.primitive_count);
            layer_dirty_ = true;
            layer_internal_ = false;
            // 4: the layer's vertex shader with the client's pixel pipeline
        } else if (lagb_fx3_ab == 4) {
            LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(d, r.vertex_shader);
            LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(d, 0, r.transform_constants, 5);
            LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(d, 5, r.depth_fog_constants, 5);
            if (r.lit) {
                LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(
                    d, 10, r.lighting_constants, kLayerLightingConstantRows);
            }
            LAGB_ORIGINAL(DrawPrimitiveFn, kDeviceSlotDrawPrimitive)(d, r.primitive_type, start, r.primitive_count);
            LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(
                d, cache_.vertex_shader_known ? cache_.vertex_shader : 0x152);
            layer_dirty_ = true;
            layer_internal_ = false;
        } else {
            layer_draw_setup(d);
            r.start_vertex = start;
            layer_draw_issue(d, r);
            layer_draw_teardown(d);
            layer_dirty_ = true;
            layer_internal_ = false;
        }
        {  // the frame between the layer draw and the composite: it should still be the base
            layer_internal_ = true;
            IDirect3DSurface8* cur = nullptr;
            LAGB_ORIGINAL(GetSurfaceFn, kDeviceSlotGetRenderTarget)(d, &cur);
            LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(d, rt, nullptr, 0, layer_comparison_copies_[2], nullptr);
            layer_internal_ = false;
            if (cur) {
                cur->Release();
            }
            D3DLOCKED_RECT la, lb;
            unsigned long long ch = 0;
            if (SUCCEEDED(layer_comparison_copies_[0]->LockRect(&la, nullptr, D3DLOCK_READONLY))) {
                if (SUCCEEDED(layer_comparison_copies_[2]->LockRect(&lb, nullptr, D3DLOCK_READONLY))) {
                    for (UINT y = 0; y < sd.Height; ++y) {
                        const DWORD* pa = reinterpret_cast<const DWORD*>(
                            static_cast<const char*>(la.pBits) + y * la.Pitch);
                        const DWORD* pb = reinterpret_cast<const DWORD*>(
                            static_cast<const char*>(lb.pBits) + y * lb.Pitch);
                        for (UINT x = 0; x < sd.Width; ++x) {
                            if ((pa[x] ^ pb[x]) & 0xffffffu) {
                                ++ch;
                            }
                        }
                    }
                    layer_comparison_copies_[2]->UnlockRect();
                }
                layer_comparison_copies_[0]->UnlockRect();
            }
            lagb_fx3_ab_res[6] += static_cast<unsigned int>(ch);
        }
        layer_paint(d);
    }
    if (
        FAILED(
            LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(d, rt, nullptr, 0, layer_comparison_copies_[2], nullptr))
    ) {
        compared = false;
    }
    // back to base; the client draws it next
    LAGB_ORIGINAL(CopyRectsFn, kDeviceSlotCopyRects)(d, layer_comparison_copies_[0], nullptr, 0, rt, nullptr);
    rt->Release();
    if (!compared) {
        ++lagb_fx3_ab_res[5];
        return;
    }
    D3DLOCKED_RECT l0, l1, l2;
    if (FAILED(layer_comparison_copies_[0]->LockRect(&l0, nullptr, D3DLOCK_READONLY))) {
        ++lagb_fx3_ab_res[5];
        return;
    }
    if (FAILED(layer_comparison_copies_[1]->LockRect(&l1, nullptr, D3DLOCK_READONLY))) {
        layer_comparison_copies_[0]->UnlockRect();
        ++lagb_fx3_ab_res[5];
        return;
    }
    if (FAILED(layer_comparison_copies_[2]->LockRect(&l2, nullptr, D3DLOCK_READONLY))) {
        layer_comparison_copies_[0]->UnlockRect();
        layer_comparison_copies_[1]->UnlockRect();
        ++lagb_fx3_ab_res[5];
        return;
    }
    // Pixels touched are counted per pixel (the footprints); colours are compared per 4x4 block mean, the layer's own
    // resolution: per pixel, the quarter-size buffer's upscale puts many of a sharp sprite's pixels more than 2
    // steps off and hides the real differences.
    unsigned long long ta = 0, tb = 0, both = 0, bad = 0;
    double sdiff = 0;
    unsigned long long either = 0;
    for (UINT y = 0; y + 3 < sd.Height; y += 4) {
        const char* r0 = static_cast<const char*>(l0.pBits) + y * l0.Pitch;
        const char* r1 = static_cast<const char*>(l1.pBits) + y * l1.Pitch;
        const char* r2 = static_cast<const char*>(l2.pBits) + y * l2.Pitch;
        for (UINT x = 0; x + 3 < sd.Width; x += 4) {
            unsigned pa = 0, pb = 0, pboth = 0;
            int s0[3] = { 0, 0, 0 }, s1[3] = { 0, 0, 0 }, s2[3] = { 0, 0, 0 };
            for (UINT j = 0; j < 4; ++j) {
                const DWORD* p0 = reinterpret_cast<const DWORD*>(r0 + j * l0.Pitch) + x;
                const DWORD* p1 = reinterpret_cast<const DWORD*>(r1 + j * l1.Pitch) + x;
                const DWORD* p2 = reinterpret_cast<const DWORD*>(r2 + j * l2.Pitch) + x;
                for (UINT i = 0; i < 4; ++i) {
                    DWORD b = p0[i] & 0xffffffu, a = p1[i] & 0xffffffu, c = p2[i] & 0xffffffu;
                    bool da = a != b, db = c != b;
                    if (da) {
                        ++pa;
                    }
                    if (db) {
                        ++pb;
                    }
                    if (da && db) {
                        ++pboth;
                    }
                    s0[0] += (b >> 16) & 255;
                    s0[1] += (b >> 8) & 255;
                    s0[2] += b & 255;
                    s1[0] += (a >> 16) & 255;
                    s1[1] += (a >> 8) & 255;
                    s1[2] += a & 255;
                    s2[0] += (c >> 16) & 255;
                    s2[1] += (c >> 8) & 255;
                    s2[2] += c & 255;
                }
            }
            ta += pa;
            tb += pb;
            both += pboth;
            if (!pa && !pb) {
                continue;
            }
            ++either;
            int md = 0;
            for (int k = 0; k < 3; ++k) {
                double ma = s1[k] / 16.0, mb = s2[k] / 16.0;
                int d = static_cast<int>(std::fabs(ma - mb) + 0.5);
                if (d > md) {
                    md = d;
                }
            }
            sdiff += md;
            if (md > 2) {
                ++bad;
            }
        }
    }
    layer_comparison_copies_[0]->UnlockRect();
    layer_comparison_copies_[1]->UnlockRect();
    layer_comparison_copies_[2]->UnlockRect();
    lagb_fx3_ab_res[1] += static_cast<unsigned int>(ta);
    lagb_fx3_ab_res[2] += static_cast<unsigned int>(tb);
    lagb_fx3_ab_res[3] += static_cast<unsigned int>(both);
    lagb_fx3_ab_res[4] += static_cast<unsigned int>(bad);
    lagb_fx3_ab_acc[0] += sdiff;
    lagb_fx3_ab_acc[1] += static_cast<double>(either);
}
int lua_api_layer_comparison_frame_modulus(lua_State* L) {
    lagb_fx3_ab_rr = static_cast<int>(lua_tointeger(L, 1));
    lua_pushboolean(L, true);
    return 1;
}
volatile LONG debug_layer_comparison_asked_ = kDebugNotAsked;  // `fx ab MODE` as the Lua asked it
int lua_api_layer_comparison(lua_State* L) {
    InterlockedExchange(&debug_layer_comparison_asked_, static_cast<LONG>(lua_tointeger(L, 1)));
    lua_pushboolean(L, true);
    return 1;
}
}  // namespace

bool debug_layer_comparison_takes_draw(IDirect3DDevice8* d, void* record, UINT start) {
    int acc = layer_accepted_index_++;
    if (!lagb_fx3_ab) {
        return false;
    }
    if (lagb_fx3_ab_rr && acc != static_cast<int>(lagb_dev.present % static_cast<unsigned>(lagb_fx3_ab_rr))) {
        return false;
    }
    layer_comparison_run(d, *static_cast<LayerDrawRecord*>(record), start);
    return true;
}
void debug_layer_comparison_release() {
    for (int k = 0; k < 3; ++k) {
        if (layer_comparison_copies_[k]) {
            layer_comparison_copies_[k]->Release();
            layer_comparison_copies_[k] = nullptr;
        }
    }
    layer_comparison_width_ = layer_comparison_height_ = 0;
    layer_comparison_format_ = D3DFMT_UNKNOWN;
}
void debug_layer_comparison_frame_end() {
    layer_accepted_index_ = 0;
}
void debug_layer_comparison_request_take() {
    const LONG asked = InterlockedExchange(&debug_layer_comparison_asked_, kDebugNotAsked);
    if (asked != kDebugNotAsked) {
        lagb_fx3_ab = static_cast<int>(asked);
        std::memset(lagb_fx3_ab_res, 0, sizeof(lagb_fx3_ab_res));
        std::memset(lagb_fx3_ab_acc, 0, sizeof(lagb_fx3_ab_acc));
    }
}
