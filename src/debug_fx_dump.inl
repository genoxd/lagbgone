// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- `fx dump`: the layer's buffer read back at the next composite after a draw into it, summarised into
// lagb_fx_text and written as C:\lagbgone_layer.bmp (its colour) and C:\lagbgone_layer_a.bmp (its alpha) ----
// kept with C linkage under its name, in a block: a lone extern "C" declaration with a value draws a warning
extern "C" {
// 1: at the next composite, read the small buffer back and summarise its alpha and colour into lagb_fx_text; 2: done
int lagb_fx3_dump = 0;
}

namespace {
int layer_scene_draws_ = 0;  // the layer's draws since the last composite that came to debug_effect_dump
void layer_dump(IDirect3DDevice8* d) {
    if (lagb_fx3_dump != 1 || !layer_texture_ || !layer_surface_ || !layer_scene_draws_) {
        return;
    }
    lagb_fx3_dump = 2;
    IDirect3DSurface8* sys = nullptr;
    if (FAILED(d->CreateImageSurface(layer_width_, layer_height_, D3DFMT_A8R8G8B8, &sys)) || !sys) {
        snprintf(lagb_fx_text, sizeof(lagb_fx_text), "dump: no system surface");
        return;
    }
    RECT rc = { 0, 0, static_cast<LONG>(layer_width_), static_cast<LONG>(layer_height_) };
    POINT at = { 0, 0 };
    HRESULT hr = d->CopyRects(layer_surface_, &rc, 1, sys, &at);
    D3DLOCKED_RECT lr;
    if (FAILED(hr) || FAILED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
        snprintf(lagb_fx_text, sizeof(lagb_fx_text), "dump: copy %08lx failed", static_cast<unsigned long>(hr));
        sys->Release();
        return;
    }
    // cr..cb: colour sums over the pixels with alpha
    unsigned long long n =
        0, a_any = 0, a_full = 0, a_mid = 0, rgb_any = 0, rgb_and_a = 0, sum_a = 0, sum_g = 0, cr = 0, cg = 0, cb = 0;
    for (unsigned y = 0; y < layer_height_; ++y) {
        const DWORD* row = reinterpret_cast<const DWORD*>(static_cast<const std::uint8_t*>(lr.pBits) + y * lr.Pitch);
        for (unsigned x = 0; x < layer_width_; ++x) {
            DWORD px = row[x];
            unsigned a = px >> 24, r = (px >> 16) & 255, g = (px >> 8) & 255, b = px & 255;
            ++n;
            sum_a += a;
            sum_g += g;
            if (a) {
                ++a_any;
                cr += r;
                cg += g;
                cb += b;
            }
            if (a >= 250) {
                ++a_full;
            }
            if (a > 8 && a < 250) {
                ++a_mid;
            }
            if (r | g | b) {
                ++rgb_any;
            }
            if ((r | g | b) && a) {
                ++rgb_and_a;
            }
        }
    }
    // the buffer's colour and alpha as images
    write_bitmap("C:\\lagbgone_layer.bmp", lr, layer_width_, layer_height_);
    write_bitmap("C:\\lagbgone_layer_a.bmp", lr, layer_width_, layer_height_, true);
    sys->UnlockRect();
    sys->Release();
    snprintf(
        lagb_fx_text,
        sizeof(lagb_fx_text),
        "buffer %ux%u: pixels with alpha %.1f%% (full %.1f%%, partial "
            "%.1f%%), with colour %.1f%%, with both %.1f%%; mean alpha %.1f, "
            "mean green %.1f; over the pixels with alpha: rgb %.1f %.1f %.1f",
        layer_width_,
        layer_height_,
        100.0 * a_any / n,
        100.0 * a_full / n,
        100.0 * a_mid / n,
        100.0 * rgb_any / n,
        100.0 * rgb_and_a / n,
        static_cast<double>(sum_a) / n,
        static_cast<double>(sum_g) / n,
        static_cast<double>(cr) / (a_any ? a_any : 1),
        static_cast<double>(cg) / (a_any ? a_any : 1),
        static_cast<double>(cb) / (a_any ? a_any : 1));
}
int lua_api_layer_dump(lua_State* L) {
    lagb_fx3_dump = 1;
    lua_pushboolean(L, true);
    return 1;
}
}  // namespace

void debug_effect_dump_count_draw() {
    ++layer_scene_draws_;
}
void debug_effect_dump(IDirect3DDevice8* d) {
    layer_dump(d);
    layer_scene_draws_ = 0;
}
