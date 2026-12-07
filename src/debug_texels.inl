// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- how much of a sprite's rectangle adds nothing: the texels of each particle texture, read once ----
// Per texture three running-sum tables over its top level: texels with alpha 0, texels with alpha 0 or colour black,
// texels with colour black. A draw's share is taken over the texel rectangle its vertices' texture coordinates span and
// weighted with its screen box. Whether a texel's alpha or colour reaches the pixel is read from the draw's stage 0:
// the client has one sprite table that multiplies the texture's alpha in and one that takes the alpha from the vertex
// only.
namespace {
// sum: 3 tables of (w + 1) * (h + 1)
struct DebugTextureStat {
    IDirect3DBaseTexture8* texture;
    unsigned width, height, levels, format, mipfilter;
    std::uint32_t* sum;
    bool ok;
};
DebugTextureStat debug_texture_stats_[96] = {};
int debug_texture_stat_count_ = 0;
// the largest channel of each of the block's four colours; punch: index 3 is transparent black (DXT1's three-colour
// mode)
void debug_dxt_colours(const std::uint8_t* b, bool dxt1, std::uint8_t mx[4], bool* punch) {
    const unsigned c0 = b[0] | (b[1] << 8), c1 = b[2] | (b[3] << 8);
    int rgb[4][3];
    for (int k = 0; k < 2; ++k) {
        const unsigned c = k ? c1 : c0;
        rgb[k][0] = ((c >> 11) & 31) * 255 / 31;
        rgb[k][1] = ((c >> 5) & 63) * 255 / 63;
        rgb[k][2] = (c & 31) * 255 / 31;
    }
    *punch = dxt1 && c0 <= c1;
    for (int ch = 0; ch < 3; ++ch) {
        if (*punch) {
            rgb[2][ch] = (rgb[0][ch] + rgb[1][ch]) / 2;
            rgb[3][ch] = 0;
        } else {
            rgb[2][ch] = (2 * rgb[0][ch] + rgb[1][ch]) / 3;
            rgb[3][ch] = (rgb[0][ch] + 2 * rgb[1][ch]) / 3;
        }
    }
    for (int k = 0; k < 4; ++k) {
        int m = rgb[k][0];
        if (rgb[k][1] > m) {
            m = rgb[k][1];
        }
        if (rgb[k][2] > m) {
            m = rgb[k][2];
        }
        mx[k] = static_cast<std::uint8_t>(m);
    }
}
const DebugTextureStat* debug_texture_stat(IDirect3DBaseTexture8* tex) {
    for (int i = 0; i < debug_texture_stat_count_; ++i) {
        if (debug_texture_stats_[i].texture == tex) {
            return &debug_texture_stats_[i];
        }
    }
    if (debug_texture_stat_count_ >= 96 || !tex) {
        return nullptr;
    }
    DebugTextureStat& e = debug_texture_stats_[debug_texture_stat_count_++];
    e = {};
    e.texture = tex;
    if (tex->GetType() != D3DRTYPE_TEXTURE) {
        return &e;
    }
    IDirect3DTexture8* t = static_cast<IDirect3DTexture8*>(tex);
    D3DSURFACE_DESC dsc = {};
    D3DLOCKED_RECT lr = {};
    if (FAILED(t->GetLevelDesc(0, &dsc)) || !dsc.Width || !dsc.Height || dsc.Width > 2048 || dsc.Height > 2048) {
        return &e;
    }
    const unsigned w = dsc.Width, h = dsc.Height;
    const D3DFORMAT f = dsc.Format;
    e.levels = t->GetLevelCount();
    e.format = static_cast<unsigned>(f);
    e.mipfilter = cache_.stage_state_known[0][D3DTSS_MIPFILTER] ? cache_.stage_states[0][D3DTSS_MIPFILTER] : 99;
    const bool dxt1 = f == D3DFMT_DXT1, dxt3 = f == D3DFMT_DXT2
        || f == D3DFMT_DXT3, dxt5 = f == D3DFMT_DXT4
        || f == D3DFMT_DXT5;
    if (
        !(
            dxt1
                || dxt3
                || dxt5
                || f == D3DFMT_A8R8G8B8
                || f == D3DFMT_X8R8G8B8
                || f == D3DFMT_A1R5G5B5
                || f == D3DFMT_A4R4G4B4
                || f == D3DFMT_R5G6B5
                || f == D3DFMT_X1R5G5B5)) {
        return &e;
    }
    // alpha, largest colour channel
    std::uint8_t* a = static_cast<std::uint8_t*>(std::malloc(w * h * 2));
    if (!a) {
        return &e;
    }
    if (FAILED(t->LockRect(0, &lr, nullptr, D3DLOCK_READONLY)) || !lr.pBits) {
        std::free(a);
        return &e;
    }
    const std::uint8_t* bits = static_cast<const std::uint8_t*>(lr.pBits);
    if (dxt1 || dxt3 || dxt5) {
        for (unsigned by = 0; by < (h + 3) / 4; ++by) {
            for (unsigned bx = 0; bx < (w + 3) / 4; ++bx) {
                const std::uint8_t* b = bits + by * lr.Pitch + bx * (dxt1 ? 8 : 16);
                const std::uint8_t* cb = dxt1 ? b : b + 8;
                std::uint8_t mx[4];
                bool punch;
                debug_dxt_colours(cb, dxt1, mx, &punch);
                std::uint8_t al[8] = {};
                unsigned long long abits = 0;
                if (dxt5) {
                    al[0] = b[0];
                    al[1] = b[1];
                    for (int k = 2; k < 8; ++k) {
                        al[k] = al[0] > al[1] ? static_cast<std::uint8_t>(
                            ((8 - k) * al[0] + (k - 1) * al[1]) / 7
                        ) : k < 6 ? static_cast<std::uint8_t>((
                            (6 - k) * al[0] + (k - 1) * al[1]) / 5) : k == 6 ? 0 : 255;
                    }
                    for (int k = 0; k < 6; ++k) {
                        abits |= static_cast<unsigned long long>(b[2 + k]) << (8 * k);
                    }
                }
                const std::uint32_t idx = cb[4] | (cb[5] << 8) | (cb[6] << 16) | (
                    static_cast<std::uint32_t>(cb[7]) << 24);
                for (unsigned ty = 0; ty < 4; ++ty) {
                    for (unsigned tx = 0; tx < 4; ++tx) {
                        const unsigned x = bx * 4 + tx, y = by * 4 + ty;
                        if (x >= w || y >= h) {
                            continue;
                        }
                        const unsigned k = ty * 4 + tx, ci = (idx >> (2 * k)) & 3;
                        std::uint8_t alpha = 255;
                        if (dxt1) {
                            alpha = (punch && ci == 3) ? 0 : 255;
                        } else if (dxt3) {
                            alpha = static_cast<std::uint8_t>(((b[k / 2] >> ((k & 1) * 4)) & 15) * 17);
                        } else {
                            alpha = al[(abits >> (3 * k)) & 7];
                        }
                        a[(y * w + x) * 2] = alpha;
                        a[(y * w + x) * 2 + 1] = mx[ci];
                    }
                }
            }
        }
    } else {
        for (unsigned y = 0; y < h; ++y) {
            for (unsigned x = 0; x < w; ++x) {
                const std::uint8_t* px = bits + y * lr.Pitch;
                std::uint8_t alpha = 255;
                int m = 0;
                if (f == D3DFMT_A8R8G8B8 || f == D3DFMT_X8R8G8B8) {
                    const std::uint8_t* q = px + x * 4;
                    m = q[0] > q[1] ? q[0] : q[1];
                    if (q[2] > m) {
                        m = q[2];
                    }
                    if (f == D3DFMT_A8R8G8B8) {
                        alpha = q[3];
                    }
                    // 16-bit: only whether the colour is black matters here
                } else {
                    const unsigned c = px[x * 2] | (px[x * 2 + 1] << 8);
                    if (f == D3DFMT_A4R4G4B4) {
                        alpha = static_cast<std::uint8_t>((c >> 12) * 17);
                        m = (c & 0xfff) ? 255 : 0;
                    } else if (f == D3DFMT_R5G6B5) {
                        m = c ? 255 : 0;
                    } else {
                        if (f == D3DFMT_A1R5G5B5) {
                            alpha = (c & 0x8000) ? 255 : 0;
                        }
                        m = (c & 0x7fff) ? 255 : 0;
                    }
                }
                a[(y * w + x) * 2] = alpha;
                a[(y * w + x) * 2 + 1] = static_cast<std::uint8_t>(m);
            }
        }
    }
    t->UnlockRect(0);
    const unsigned W = w + 1;
    e.sum = static_cast<std::uint32_t*>(std::calloc(static_cast<size_t>(W) * (h + 1) * 3, sizeof(std::uint32_t)));
    if (!e.sum) {
        std::free(a);
        return &e;
    }
    for (unsigned y = 0; y < h; ++y) {
        for (unsigned x = 0; x < w; ++x) {
            const std::uint8_t alpha = a[(y * w + x) * 2], m = a[(y * w + x) * 2 + 1];
            const unsigned v[3] = { alpha == 0 ? 1u : 0u, (alpha == 0 || m == 0) ? 1u : 0u, m == 0 ? 1u : 0u };
            for (int k = 0; k < 3; ++k) {
                std::uint32_t* S = e.sum + static_cast<size_t>(k) * W * (h + 1);
                S[(y + 1) * W + x + 1] = v[k] + S[y * W + x + 1] + S[(y + 1) * W + x] - S[y * W + x];
            }
        }
    }
    std::free(a);
    e.width = w;
    e.height = h;
    e.ok = true;
    return &e;
}
}
void debug_particle_box(
    float x0,
    float y0,
    float x1,
    float y1,
    const std::uint8_t* verts,
    UINT nv,
    UINT stride,
    D3DPRIMITIVETYPE t,
    const float* wvp,
    IDirect3DBaseTexture8* tex,
    bool additive) {
    ++debug_particle_boxed_;
    if (!(x1 > x0 && y1 > y0)) {
        return;
    }
    debug_particle_area_ += static_cast<double>(x1 - x0) * (y1 - y0) * 0.25;
    debug_call_frame_.box += static_cast<double>(x1 - x0) * (y1 - y0) * 0.25;
    const DebugTextureStat* st = debug_texture_stat(tex);
    const bool read = st && st->ok && stride >= 36;
    // a modulate with the texture, or a select of it: a zero in the texel is a zero in the pixel
    auto from_tex = [](int op, int a1, int a2) {
        const DWORD o =
            cache_.stage_state_known[0][op] ? cache_.stage_states[0][op] : 0, x =
                cache_.stage_state_known[0][a1] ? cache_.stage_states[0][a1] & 15 : 0, y =
                    cache_.stage_state_known[0][a2] ? cache_.stage_states[0][a2] & 15 : 0;
        return ((o == 4 || o == 5 || o == 6) && (x == 2 || y == 2)) || (o == 2 && x == 2) || (o == 3 && y == 2);
    };
    const bool a_tex = from_tex(4, 5, 6), c_tex = from_tex(1, 2, 3);
    // Triangle by triangle: its area on the screen (the part of it inside the screen, by its box), and the share of the
    // texels its texture coordinates span that have alpha 0 / change nothing.
    const UINT tris = t == D3DPT_TRIANGLELIST ? nv / 3 : nv >= 3 ? nv - 2 : 0;
    if (t == D3DPT_TRIANGLELIST) {
        debug_call_frame_.list_draws += 1;
    } else {
        debug_call_frame_.strip_draws += 1;
    }
    for (UINT k = 0; k < tris; ++k) {
        const UINT ix[3] = {
            t == D3DPT_TRIANGLELIST ? k * 3 : t == D3DPT_TRIANGLEFAN ? 0 : k,
            t == D3DPT_TRIANGLELIST ? k * 3 + 1 : k + 1,
            t == D3DPT_TRIANGLELIST ? k * 3 + 2 : k + 2
        };
        float px[3], py[3], tu[3] = {}, tv[3] = {}, u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
        bool behind = false;
        for (int j = 0; j < 3; ++j) {
            const std::uint8_t* p = verts + ix[j] * stride;
            float v[3];
            std::memcpy(v, p, 12);
            const float cw = v[0] * wvp[12] + v[1] * wvp[13] + v[2] * wvp[14] + wvp[15];
            if (!(cw > 1e-6f)) {
                behind = true;
                break;
            }
            px[j] = (v[0] * wvp[0] + v[1] * wvp[1] + v[2] * wvp[2] + wvp[3]) / cw;
            py[j] = (v[0] * wvp[4] + v[1] * wvp[5] + v[2] * wvp[6] + wvp[7]) / cw;
            // format 0x152: position, normal, colour, then the texture coordinates at byte 28
            if (read) {
                float uv[2];
                std::memcpy(uv, p + 28, 8);
                tu[j] = uv[0];
                tv[j] = uv[1];
                if (uv[0] < u0) {
                    u0 = uv[0];
                }
                if (uv[0] > u1) {
                    u1 = uv[0];
                }
                if (uv[1] < v0) {
                    v0 = uv[1];
                }
                if (uv[1] > v1) {
                    v1 = uv[1];
                }
            }
        }
        if (behind) {
            debug_call_frame_.triangles_behind += 1;
            continue;
        }
        float bx0 = px[0], bx1 = px[0], by0 = py[0], by1 = py[0];
        for (int j = 1; j < 3; ++j) {
            if (px[j] < bx0) {
                bx0 = px[j];
            }
            if (px[j] > bx1) {
                bx1 = px[j];
            }
            if (py[j] < by0) {
                by0 = py[j];
            }
            if (py[j] > by1) {
                by1 = py[j];
            }
        }
        const double full = static_cast<double>(bx1 - bx0) * (by1 - by0);
        if (!(full > 0)) {
            continue;
        }
        const float cx0 =
            bx0 < -1 ? -1 : bx0, cx1 = bx1 > 1 ? 1 : bx1, cy0 = by0 < -1 ? -1 : by0, cy1 = by1 > 1 ? 1 : by1;
        if (!(cx1 > cx0 && cy1 > cy0)) {
            continue;
        }
        // in screens
        double area = 0.5 * std::fabs(
            static_cast<double>(px[1] - px[0]) * (py[2] - py[0]) - static_cast<double>(px[2] - px[0]) * (py[1] - py[0])
        ) * 0.25;
        area *= static_cast<double>(cx1 - cx0) * (cy1 - cy0) / full;
        debug_call_frame_.triangles += area;
        if (additive) {
            debug_call_frame_.box_additive += area;
        }
        if (a_tex) {
            debug_call_frame_.box_alpha_from_texture += area;
        }
        if (t == D3DPT_TRIANGLELIST) {
            debug_call_frame_.list_triangles += area;
        }
        if (!read) {
            debug_call_frame_.box_unread += area;
            continue;
        }
        // how far the texture is blown up on the screen: screen pixels per texel along one axis (the square root of the
        // area ratio); under 1 the texture is shrunk
        {
            const double texels = 0.5 * std::fabs(
                static_cast<double>(tu[1] - tu[0]) * (tv[2] - tv[0]) - static_cast<double>(tu[2] - tu[0]) * (tv[1] - tv[
                    0])) * st->width * st->height;
            const double pixels = 0.5 * std::fabs(
                static_cast<double>(px[1] - px[0]) * (py[2] - py[0]) - static_cast<double>(px[2] - px[0]) * (py[1] - py[
                    0])) * 0.25 * client_viewport_.Width * client_viewport_.Height;
            const double m = texels > 0 ? std::sqrt(pixels / texels) : 0.0;
            debug_call_frame_.magnification_bins[
                m < 1 ? 0 : m < 2 ? 1 : m < 4 ? 2 : m < 8 ? 3 : m < 16 ? 4 : 5] += area;
        }
        // coordinates that wrap: the whole texture
        if (!(u0 >= -0.001f && v0 >= -0.001f && u1 <= 1.001f && v1 <= 1.001f)) {
            u0 = v0 = 0;
            u1 = v1 = 1;
        }
        int tx0 =
            static_cast<int>(u0 * st->width), ty0 =
                static_cast<int>(v0 * st->height), tx1 =
                    static_cast<int>(u1 * st->width + 0.999f), ty1 = static_cast<int>(v1 * st->height + 0.999f);
        if (tx0 < 0) {
            tx0 = 0;
        }
        if (ty0 < 0) {
            ty0 = 0;
        }
        if (tx1 > static_cast<int>(st->width)) {
            tx1 = st->width;
        }
        if (ty1 > static_cast<int>(st->height)) {
            ty1 = st->height;
        }
        if (tx1 <= tx0 || ty1 <= ty0) {
            debug_call_frame_.box_unread += area;
            continue;
        }
        const unsigned W = st->width + 1;
        const double n = static_cast<double>(tx1 - tx0) * (ty1 - ty0);
        double sh[3];
        for (int q = 0; q < 3; ++q) {
            const std::uint32_t* S = st->sum + static_cast<size_t>(q) * W * (st->height + 1);
            sh[q] = (
                static_cast<double>(S[ty1 * W + tx1]) - S[ty0 * W + tx1] - S[ty1 * W + tx0] + S[ty0 * W + tx0]) / n;
        }
        // pixel alpha 0 (what an alpha test can reject); pixels that change nothing (alpha 0, or under an additive
        // blend colour 0)
        const double reject =
            a_tex ? sh[0] : 0.0, nothing =
                !additive ? reject : (a_tex && c_tex) ? sh[1] : a_tex ? sh[0] : c_tex ? sh[2] : 0.0;
        debug_call_frame_.box_alpha_zero += area * reject;
        debug_call_frame_.box_nothing += area * nothing;
        if (t == D3DPT_TRIANGLELIST) {
            debug_call_frame_.list_alpha_zero += area * reject;
        }
        // what cutting the rectangle down to the smallest rectangle around its texels with alpha above 0 would leave
        // out
        if (a_tex) {
            const std::uint32_t* S = st->sum;
            auto zeros = [&](int xa, int ya, int xb, int yb) {
                return static_cast<double>(S[yb * W + xb]) - S[ya * W + xb] - S[yb * W + xa] + S[ya * W + xa];
            };
            int ya = ty0, yb = ty1, xa = tx0, xb = tx1;
            while (ya < yb && zeros(tx0, ya, tx1, ya + 1) >= tx1 - tx0) {
                ++ya;
            }
            while (yb > ya && zeros(tx0, yb - 1, tx1, yb) >= tx1 - tx0) {
                --yb;
            }
            while (xa < xb && zeros(xa, ya, xa + 1, yb) >= yb - ya) {
                ++xa;
            }
            while (xb > xa && zeros(xb - 1, ya, xb, yb) >= yb - ya) {
                --xb;
            }
            {
                const double cut = area * (1.0 - static_cast<double>(xb - xa) * (yb - ya) / n);
                debug_call_frame_.box_trim += cut;
                if (t == D3DPT_TRIANGLELIST) {
                    debug_call_frame_.list_trim += cut;
                }
            }
        }
    }
}
