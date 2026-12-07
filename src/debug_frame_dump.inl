// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- the frame written as pictures at Present (`fx frame`; `debug grab` and the recorders of debug_frame.inl ask for
// it too): the target the client left for its capture (capture_frame_target_), over 4 in each direction, as
// C:\lagbgone_frame.bmp; the client's capture target as C:\lagbgone_capture.bmp; the add-on's 256 x 256 copy as
// C:\lagbgone_copy.bmp ----
// kept with C linkage under its name, in a block: a lone extern "C" declaration with a value draws a warning
extern "C" {
int lagb_frame_dump = 0;  // 1: the pictures are written at the next Present
}

namespace {
int lua_api_frame_dump(lua_State* L) {
    lagb_frame_dump = 1;
    lua_pushboolean(L, true);
    return 1;
}
}  // namespace

void debug_frame_dump(IDirect3DDevice8* d) {
    if (!lagb_frame_dump || !capture_frame_target_) {
        return;
    }
    lagb_frame_dump = 0;
    debug_frame_full(d);
    D3DSURFACE_DESC fd;
    if (FAILED(capture_frame_target_->GetDesc(&fd))) {
        return;
    }
    IDirect3DSurface8* sys = nullptr;
    if (FAILED(d->CreateImageSurface(fd.Width, fd.Height, D3DFMT_A8R8G8B8, &sys)) || !sys) {
        return;
    }
    D3DLOCKED_RECT lr;
    if (
        SUCCEEDED(d->CopyRects(capture_frame_target_, nullptr, 0, sys, nullptr))
            && SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
        static std::uint8_t* small = nullptr;
        static UINT cap = 0;
        UINT w = fd.Width / 4, h = fd.Height / 4;
        if (cap < w * h * 4) {
            delete[] small;
            small = new std::uint8_t[w * h * 4];
            cap = w * h * 4;
        }
        for (UINT y = 0; y < h; ++y) {
            for (UINT x = 0; x < w; ++x) {
                std::memcpy(
                    small + (y * w + x) * 4,
                    static_cast<const std::uint8_t*>(lr.pBits) + (y * 4) * lr.Pitch + (x * 4) * 4,
                    4);
            }
        }
        D3DLOCKED_RECT sr;
        sr.Pitch = static_cast<INT>(w * 4);
        sr.pBits = small;
        write_bitmap("C:\\lagbgone_frame.bmp", sr, w, h);
        sys->UnlockRect();
    }
    sys->Release();
    if (capture_surface_) {
        IDirect3DSurface8* cs = nullptr;
        if (SUCCEEDED(d->CreateImageSurface(256, 256, D3DFMT_A8R8G8B8, &cs)) && cs) {
            D3DLOCKED_RECT cr;
            if (
                SUCCEEDED(d->CopyRects(capture_surface_, nullptr, 0, cs, nullptr))
                    && SUCCEEDED(cs->LockRect(&cr, nullptr, D3DLOCK_READONLY))) {
                write_bitmap("C:\\lagbgone_capture.bmp", cr, 256, 256);
                cs->UnlockRect();
            }
            cs->Release();
        }
    }
    if (capture_small_surface_) {
        IDirect3DSurface8* cs = nullptr;
        if (SUCCEEDED(d->CreateImageSurface(256, 256, D3DFMT_A8R8G8B8, &cs)) && cs) {
            D3DLOCKED_RECT cr;
            if (
                SUCCEEDED(d->CopyRects(capture_small_surface_, nullptr, 0, cs, nullptr))
                    && SUCCEEDED(cs->LockRect(&cr, nullptr, D3DLOCK_READONLY))) {
                write_bitmap("C:\\lagbgone_copy.bmp", cr, 256, 256);
                cs->UnlockRect();
            }
            cs->Release();
        }
    }
}
