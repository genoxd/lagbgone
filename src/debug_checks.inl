// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- `debug tables`: the client is made to record its saved state tables again (state_tables_record_again, which
// the engine runs itself once a load); `debug tables forget`: the engine forgets every table it follows, and reads
// the device's state back after each apply, as it does when the client's list cannot be found ----
namespace {
int debug_tables_requested_ = 0;  // 1: record again; 2: forget
// -2: not asked yet; -1: the list was not found or cannot be walked; else the tables released
int debug_tables_count_ = -2;
}
// ---- `debug trimcheck`: the sprite cut's texture maps against what the card reads ----
// One texture a frame: the texture is drawn four times enlarged into a target of its own with the sprite's filter, its
// alpha as the colour, and read back. A pixel with alpha above 0 at a texel the map says cannot show is a miss: the cut
// could then leave out a pixel that adds something. The counts: textures checked, pixels read, misses.
namespace {
bool debug_trim_check_on_ = false;
IDirect3DBaseTexture8* debug_trim_check_done_[2048];
int debug_trim_check_done_count_ = 0;
unsigned debug_trim_check_count_ = 0, debug_trim_check_failures_ = 0;
unsigned long long debug_trim_check_pixels_ =
    0, debug_trim_check_misses_ =
        0, debug_trim_check_alpha_above_zero_ =
            0, debug_trim_check_compared_pixels_ =
                0, debug_trim_check_values_off_by_[4] = {}, debug_trim_check_differing_pixels_ = 0;
unsigned debug_trim_check_rectangles_ = 0, debug_trim_check_largest_difference_ = 0;
// The poses each rectangle is drawn in, whole and cut alike, through the world and projection matrices as a sprite's
// corners go through the game's: upright at whole pixels; at fractional pixels (scaled and moved by parts of a pixel);
// turned about its centre; in perspective (w running down the quad). The cut is made of the rectangle's own corners, as
// the game's sprite's are, so a band whose corners do not land where the whole quad's points do shows in a pose.
enum TrimCheckPose {
    kTrimCheckUpright = 0,
    kTrimCheckFractional = 1,
    kTrimCheckTurned = 2,
    kTrimCheckPerspective = 3,
    kTrimCheckPoses = 4
};
unsigned debug_trim_check_largest_by_pose_[kTrimCheckPoses] = {};
constexpr float kTrimCheckFractionalScale = 0.93f, kTrimCheckFractionalX = 0.37f, kTrimCheckFractionalY = 0.61f;
constexpr float kTrimCheckTurnedScale = 0.7f, kTrimCheckTurnedDegrees = 17.0f;
// the perspective pose: the quad at this share of the target's size, w from 1 - this / 2 to 1 + this / 2 down the
// target
constexpr float kTrimCheckPerspectiveScale = 0.6f, kTrimCheckPerspectiveW = 0.6f;
constexpr float kTrimCheckDegreesToRadians = 3.14159265f / 180.0f;
}
// A pose's world and projection matrices (row-major, as Direct3D's), for a target of width by height pixels whose
// upright projection puts a pixel's centre at a whole number.
void debug_trim_check_pose(int pose, float width, float height, float* world, float* projection) {
    const float upright[16] = {
        2.0f / width, 0, 0, 0, 0, -2.0f / height, 0, 0, 0, 0, 1, 0, -1.0f - 1.0f / width, 1.0f + 1.0f / height, 0, 1
    };
    const float centre_x = width * 0.5f, centre_y = height * 0.5f;
    const float identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    std::memcpy(world, identity, sizeof(identity));
    std::memcpy(projection, upright, sizeof(upright));
    // row 0 and row 1 the x and y axes, row 3 the move
    auto place = [&](float x_x, float x_y, float y_x, float y_y) {
        world[0] = x_x;
        world[1] = x_y;
        world[4] = y_x;
        world[5] = y_y;
        world[12] = centre_x - x_x * centre_x - y_x * centre_y;
        world[13] = centre_y - x_y * centre_x - y_y * centre_y;
    };
    if (pose == kTrimCheckFractional) {
        world[0] = world[5] = kTrimCheckFractionalScale;
        world[12] = kTrimCheckFractionalX;
        world[13] = kTrimCheckFractionalY;
    } else if (pose == kTrimCheckTurned) {
        const float c = kTrimCheckTurnedScale * std::cos(kTrimCheckTurnedDegrees * kTrimCheckDegreesToRadians);
        const float s = kTrimCheckTurnedScale * std::sin(kTrimCheckTurnedDegrees * kTrimCheckDegreesToRadians);
        place(c, s, -s, c);
    } else if (pose == kTrimCheckPerspective) {
        place(kTrimCheckPerspectiveScale, 0, 0, kTrimCheckPerspectiveScale);
        // w = 1 + kTrimCheckPerspectiveW (y - centre) / height: column 3 of the y row and of the move row
        projection[7] = kTrimCheckPerspectiveW / height;
        projection[15] = 1.0f - kTrimCheckPerspectiveW * centre_y / height;
    }
}
// The two reads of one rectangle in one pose, byte for byte, added to the counts; false when they cannot be read.
bool debug_trim_check_compare(IDirect3DSurface8* whole, IDirect3DSurface8* cut, UINT width, UINT height, int pose) {
    D3DLOCKED_RECT la, lb;
    if (!whole || !cut || FAILED(whole->LockRect(&la, nullptr, D3DLOCK_READONLY))) {
        return false;
    }
    if (FAILED(cut->LockRect(&lb, nullptr, D3DLOCK_READONLY))) {
        whole->UnlockRect();
        return false;
    }
    ++debug_trim_check_rectangles_;
    for (UINT y = 0; y < height; ++y) {
        const std::uint8_t* ra = static_cast<const std::uint8_t*>(la.pBits) + y * la.Pitch;
        const std::uint8_t* rb = static_cast<const std::uint8_t*>(lb.pBits) + y * lb.Pitch;
        for (UINT x = 0; x < width; ++x) {
            bool any = false;
            for (int ch = 0; ch < 4; ++ch) {
                const unsigned df = ra[x * 4 + ch] > rb[x * 4 + ch]
                    ? ra[x * 4 + ch] - rb[x * 4 + ch]
                    : rb[x * 4 + ch] - ra[x * 4 + ch];
                if (df) {
                    any = true;
                    ++debug_trim_check_values_off_by_[df > 3 ? 3 : df - 1];
                    if (df > debug_trim_check_largest_difference_) {
                        debug_trim_check_largest_difference_ = df;
                    }
                    if (df > debug_trim_check_largest_by_pose_[pose]) {
                        debug_trim_check_largest_by_pose_[pose] = df;
                    }
                }
            }
            if (any) {
                ++debug_trim_check_differing_pixels_;
            }
        }
        debug_trim_check_compared_pixels_ += width;
    }
    whole->UnlockRect();
    cut->UnlockRect();
    return true;
}
void debug_trim_check(IDirect3DDevice8* d) {
    if (!debug_trim_check_on_) {
        return;
    }
    // the texture picked and its map copied under the lock, which the check's own draws must not hold: restoring the
    // device's texture releases a reference, and a last reference's release takes the lock in its hook
    IDirect3DBaseTexture8* tex = nullptr;
    // the map's sums and cuts are copied too: the entry's own go with the texture
    TrimMap map_copy = {};
    std::vector<std::uint32_t> sums_copy;
    struct CutsCopy {
        GrowingArray<TrimCut>& cuts;
        ~CutsCopy() {
            cuts.release();
        }
    } cuts_copy = { map_copy.cuts };
    {
        TrimLock lock_;
        trim_maps_.walk(
            [&](std::uintptr_t key, TrimMap& map) {
                IDirect3DBaseTexture8* texture = reinterpret_cast<IDirect3DBaseTexture8*>(key);
                if (tex || !map.cuttable) { return; } for (int i = 0; i < debug_trim_check_done_count_; ++i) {
                    if (debug_trim_check_done_[i] == texture) { return; }
                } tex = texture;
                tex->AddRef();
                map_copy = map;
                sums_copy.assign(map.sums, map.sums + (map.width + 1) * (map.height + 1));
                map_copy.sums = sums_copy.data();
                map_copy.cuts = GrowingArray<TrimCut>();
                for (std::size_t i = 0; i < map.cuts.count(); ++i) {
                    if (TrimCut* copy = map_copy.cuts.push()) { *copy = map.cuts[i]; }
                }
            });
    }
    const TrimMap* m = &map_copy;
    if (!tex || debug_trim_check_done_count_ >= 2048) {
        return;
    }
    debug_trim_check_done_[debug_trim_check_done_count_++] = tex;
    const UINT W = m->width * 4, H = m->height * 4;
    IDirect3DSurface8* rt = nullptr;
    IDirect3DSurface8* old_rt = nullptr;
    IDirect3DSurface8* old_ds = nullptr;
    D3DVIEWPORT8 old_vp = {};
    if (FAILED(d->CreateRenderTarget(W, H, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, FALSE, &rt)) || !rt) {
        ++debug_trim_check_failures_;
        return;
    }
    SkinPassKeep k_;
    skin_pass_keep(k_);
    DeviceState st;
    device_state_save(st);
    layer_internal_ = true;
    d->GetRenderTarget(&old_rt);
    d->GetDepthStencilSurface(&old_ds);
    d->GetViewport(&old_vp);
    d->SetRenderTarget(rt, nullptr);
    d->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    const DWORD rs_on[][2] = {
        { D3DRS_STENCILENABLE, FALSE },
        { D3DRS_ALPHATESTENABLE, FALSE },
        { D3DRS_ALPHABLENDENABLE, FALSE },
        { D3DRS_ZENABLE, FALSE },
        { D3DRS_ZWRITEENABLE, FALSE },
        { D3DRS_LIGHTING, FALSE },
        { D3DRS_CULLMODE, D3DCULL_NONE },
        { D3DRS_FOGENABLE, FALSE },
        { D3DRS_COLORWRITEENABLE, 0xF }
    };
    for (const auto& r : rs_on) {
        LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, static_cast<D3DRENDERSTATETYPE>(r[0]), r[1]);
    }
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE | D3DTA_ALPHAREPLICATE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    d->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP);
    d->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_WRAP);
    d->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
    d->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
    d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    d->SetTexture(0, tex);
    d->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);
    d->SetPixelShader(0);
    struct V {
        float x, y, z, w, u, v;
    };
    const float w = static_cast<float>(W), h = static_cast<float>(H);
    const V q[4] = {
        { -0.5f, -0.5f, 0, 1, 0, 0 },
        { w - 0.5f, -0.5f, 0, 1, 1, 0 },
        { -0.5f, h - 0.5f, 0, 1, 0, 1 },
        { w - 0.5f, h - 0.5f, 0, 1, 1, 1 }
    };
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
    d->SetRenderTarget(old_rt, old_ds);
    d->SetViewport(&old_vp);
    if (old_rt) {
        old_rt->Release();
    }
    if (old_ds) {
        old_ds->Release();
    }
    device_state_restore(st);
    skin_pass_put_back(k_);
    layer_internal_ = false;
    const RECT all = { 0, 0, static_cast<LONG>(W), static_cast<LONG>(H) };
    IDirect3DSurface8* sys = debug_read(d, rt, all);
    D3DLOCKED_RECT lr;
    if (sys && SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
        const UINT SW = m->width + 1;
        ++debug_trim_check_count_;
        for (UINT y = 0; y < H; ++y) {
            const std::uint8_t* row = static_cast<const std::uint8_t*>(lr.pBits) + y * lr.Pitch;
            for (UINT x = 0; x < W; ++x) {
                ++debug_trim_check_pixels_;
                if (!row[x * 4 + 2]) {
                    continue;
                }
                ++debug_trim_check_alpha_above_zero_;
                const UINT tx = x / 4, ty = y / 4;
                if (
                    !(
                        m->sums[(ty + 1) * SW + tx + 1] - m->sums[ty * SW + tx + 1] - m->sums[(ty + 1) * SW + tx] +
                            m->sums[ty * SW + tx])) {
                    ++debug_trim_check_misses_;
                }
            }
        }
        sys->UnlockRect();
    } else {
        ++debug_trim_check_failures_;
    }
    if (sys) {
        sys->Release();
    }
    // The cut itself: every rectangle of this texture the client's sprites have used is drawn twice into the same
    // target in each pose, whole and as the cut makes it (through the cut's own code), with the sprite's stages and
    // each pixel multiplied by its alpha, and the two reads are compared byte for byte.
    {
        float keep[3][16];
        static const D3DTRANSFORMSTATETYPE kT[3] = { D3DTS_WORLD, D3DTS_VIEW, D3DTS_PROJECTION };
        for (int i = 0; i < 3; ++i) {
            d->GetTransform(kT[i], reinterpret_cast<D3DMATRIX*>(keep[i]));
        }
        SkinPassKeep k2;
        skin_pass_keep(k2);
        DeviceState s2;
        device_state_save(s2);
        layer_internal_ = true;
        IDirect3DSurface8* o_rt = nullptr;
        IDirect3DSurface8* o_ds = nullptr;
        D3DVIEWPORT8 o_vp = {};
        d->GetRenderTarget(&o_rt);
        d->GetDepthStencilSurface(&o_ds);
        d->GetViewport(&o_vp);
        d->SetRenderTarget(rt, nullptr);
        const float ident[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        d->SetTransform(D3DTS_VIEW, reinterpret_cast<const D3DMATRIX*>(ident));
        const DWORD rs2[][2] = {
            { D3DRS_STENCILENABLE, FALSE },
            { D3DRS_ALPHATESTENABLE, FALSE },
            { D3DRS_ALPHABLENDENABLE, TRUE },
            { D3DRS_SRCBLEND, D3DBLEND_SRCALPHA },
            { D3DRS_DESTBLEND, D3DBLEND_ZERO },
            { D3DRS_BLENDOP, D3DBLENDOP_ADD },
            { D3DRS_ZENABLE, FALSE },
            { D3DRS_ZWRITEENABLE, FALSE },
            { D3DRS_LIGHTING, FALSE },
            { D3DRS_CULLMODE, D3DCULL_NONE },
            { D3DRS_FOGENABLE, FALSE },
            { D3DRS_COLORWRITEENABLE, 0xF }
        };
        for (const auto& r : rs2) {
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(d, static_cast<D3DRENDERSTATETYPE>(r[0]), r[1]);
        }
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        d->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP);
        d->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_WRAP);
        d->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
        d->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
        d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        d->SetTexture(0, tex);
        d->SetVertexShader(0x152);
        d->SetPixelShader(0);
        TrimMap* mm = &map_copy;
        const std::size_t ncuts = mm->cuts.count();
        for (std::size_t ci = 0; ci < ncuts; ++ci) {
            const TrimCut c = mm->cuts[ci];
            std::uint8_t q[6 * 36];
            const float xs[2] =
                { c.x0 * 4.0f, c.x1 * 4.0f }, ys[2] =
                    { c.y0 * 4.0f, c.y1 * 4.0f }, us[2] =
                        { static_cast<float>(c.x0) / mm->width, static_cast<float>(c.x1) / mm->width }, vs[2] = {
                            static_cast<float>(c.y0) / mm->height, static_cast<float>(c.y1) / mm->height
                        };
            static const int kC[6][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
            for (int i = 0; i < 6; ++i) {
                const float pos[3] = {
                    xs[kC[i][0]], ys[kC[i][1]], 0.5f
                }, nrm[3] = { 0, 0, -1 }, uv[2] = { us[kC[i][0]], vs[kC[i][1]] };
                const DWORD col = 0xFFFFFFFF;
                std::memcpy(q + i * 36, pos, 12);
                std::memcpy(q + i * 36 + 12, nrm, 12);
                std::memcpy(q + i * 36 + 24, &col, 4);
                std::memcpy(q + i * 36 + 28, uv, 8);
            }
            for (int pose = 0; pose < kTrimCheckPoses; ++pose) {
                float world[16], projection[16];
                debug_trim_check_pose(pose, static_cast<float>(W), static_cast<float>(H), world, projection);
                d->SetTransform(D3DTS_WORLD, reinterpret_cast<const D3DMATRIX*>(world));
                d->SetTransform(D3DTS_PROJECTION, reinterpret_cast<const D3DMATRIX*>(projection));
                IDirect3DSurface8* got[2] = { nullptr, nullptr };
                for (int side = 0; side < 2; ++side) {
                    d->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
                    if (side == 0) {
                        d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, q, 36);
                    } else {
                        trim_build(q, D3DPT_TRIANGLELIST, 2, mm, device_most_primitives(d));
                        const UINT prims = static_cast<UINT>(trim_vertices_.count() / 3);
                        if (prims) {
                            d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, prims, &trim_vertices_[0], 36);
                        }
                    }
                    got[side] = debug_read(d, rt, all);
                }
                if (!debug_trim_check_compare(got[0], got[1], W, H, pose)) {
                    ++debug_trim_check_failures_;
                }
                if (got[0]) {
                    got[0]->Release();
                }
                if (got[1]) {
                    got[1]->Release();
                }
            }
        }
        d->SetRenderTarget(o_rt, o_ds);
        d->SetViewport(&o_vp);
        if (o_rt) {
            o_rt->Release();
        }
        if (o_ds) {
            o_ds->Release();
        }
        device_state_restore(s2);
        skin_pass_put_back(k2);
        for (int i = 0; i < 3; ++i) {
            d->SetTransform(kT[i], reinterpret_cast<const D3DMATRIX*>(keep[i]));
        }
        layer_internal_ = false;
        if (cache_.stream_known[0]) {
            LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(
                d, 0, cache_.stream_buffers[0], cache_.stream_strides[0]);
        }
    }
    rt->Release();
}
