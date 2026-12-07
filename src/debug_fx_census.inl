// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- the particle census (`fx census`, then `fx show`): one frame's matched draws keyed by texture 0, its size, the
// vertex shader, stage 0's colour op and the destination blend, to find a key that names one effect's draws ----
// kept with C linkage under their names, in a block: a lone extern "C" declaration with a value draws a warning
extern "C" {
int lagb_fx_census = 0;  // 1: the frame after the next Present is recorded; 2: a frame is recorded in lagb_fx_text
char lagb_fx_text[131072] = {};  // the census, a line a key (`fx dump` writes its summary here too)
}

namespace {
// One key's record. The table has room for the layer's own draws, which come after a zone's shader sprites (over 150
// in Al'Taieu).
struct EffectKey {
    void* texture;
    unsigned width, height, format, vertex_shader, colorop, destblend, calls, primitives, blendop;
    float cover;
    unsigned srcblend, blend, zwriteenable, zenable;
    unsigned colorarg1, colorarg2, alphaop, alphaarg1, alphaarg2, texturefactor, zbias, lighting, stage1_colorop,
        stage1_colorarg1, stage1_colorarg2, stage1_alphaop, stage1_alphaarg1, stage1_alphaarg2, stage1_texcoordindex,
        texture1;
    unsigned alphatestenable, alphafunc, zenable_detail, zfunc, fogtablemode, fogvertexmode, fogcolor;
    float fogstart, fogend;
    unsigned texture1_width, texture1_height, texture1_format, texture1_lockable;
    unsigned layer;
    float viewport_min_z, viewport_max_z;
    DWORD device_lighting, device_colorvertex, device_ambient, device_fvf, stride;
    float vertex_colour[4];
    unsigned vertex_colour_count;
    unsigned draw_number, return_address, vertex_buffer_usage, vertex_buffer_pool;
};
const int kEffectKeys = 512;
EffectKey effect_keys_[kEffectKeys];
int effect_key_count_ = 0;
bool effect_keys_live_ = false;
// the draw being recorded is one the layer looks at: recorded on its own, tagged, never merged into a usual key
bool effect_record_tag_ = false;
// the number within its frame of the last draw `fx range` let into layer_draw (debug_fx_range.inl): a tagged draw's own
unsigned effect_record_index_ = 0;
// the vertices n primitives of type t take
unsigned int primitive_vertices(D3DPRIMITIVETYPE t, UINT n) {
    switch (t) {
        case D3DPT_POINTLIST:
            return n;
        case D3DPT_LINELIST:
            return 2 * n;
        case D3DPT_LINESTRIP:
            return n + 1;
        case D3DPT_TRIANGLELIST:
            return 3 * n;
        case D3DPT_TRIANGLESTRIP:
        case D3DPT_TRIANGLEFAN:
            return n + 2;
        default:
            return n;
    }
}
// Screen coverage of a draw's triangles: each triangle's screen-space bounding box, clipped to the screen, in screens,
// through the cached world/view/projection. Read from the bound buffer at the draw; a census frame only.
void effect_cover(IDirect3DDevice8* d, UINT start, UINT n, float* cov) {
    *cov = 0.0f;
    if (
        !cache_.transform_known[256]
            || !cache_.transform_known[2]
            || !cache_.transform_known[3]
            || !client_viewport_known_) {
        return;
    }
    // through the interface, by the method's name and not by a slot's number
    IDirect3DVertexBuffer8* vb = nullptr;
    UINT stride = 0;
    if (!d || FAILED(d->GetStreamSource(0, &vb, &stride)) || !vb) {
        return;
    }
    const std::uint8_t* v = nullptr;
    UINT nv = n * 3;
    if (
        stride >= 12 && SUCCEEDED(vb->Lock(start * stride, nv * stride, const_cast<BYTE**>(&v), D3DLOCK_READONLY)) && v
    ) {
        float m[16];
        float wv[16];
        const float* W = cache_.transforms[256];
        const float* V = cache_.transforms[2];
        const float* P = cache_.transforms[3];
        auto mul = [](const float* a, const float* b, float* o) {
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) {
                    float s = 0;
                    for (int k = 0; k < 4; ++k) {
                        s += a[r * 4 + k] * b[k * 4 + c];
                    }
                    o[r * 4 + c] = s;
                }
            }
        };
        mul(W, V, wv);
        mul(wv, P, m);
        float sw = static_cast<float>(client_viewport_.Width), sh = static_cast<float>(client_viewport_.Height);
        for (UINT tri = 0; tri < n; ++tri) {
            float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
            bool ok = true;
            for (int c = 0; c < 3; ++c) {
                const float* p = reinterpret_cast<const float*>(v + (tri * 3 + c) * stride);
                float cx =
                    p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12], cy =
                        p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13], cw =
                            p[0] * m[3] + p[1] * m[7] + p[2] * m[11] + m[15];
                if (cw <= 0.001f) {
                    ok = false;
                    break;
                }
                float sx = (cx / cw * 0.5f + 0.5f) * sw, sy = (0.5f - cy / cw * 0.5f) * sh;
                if (sx < x0) {
                    x0 = sx;
                }
                if (sx > x1) {
                    x1 = sx;
                }
                if (sy < y0) {
                    y0 = sy;
                }
                if (sy > y1) {
                    y1 = sy;
                }
            }
            if (!ok) {
                continue;
            }
            float cx0 = x0 < 0 ? 0 : x0, cy0 = y0 < 0 ? 0 : y0, cx1 = x1 > sw ? sw : x1, cy1 = y1 > sh ? sh : y1;
            if (cx1 > cx0 && cy1 > cy0) {
                *cov += (cx1 - cx0) * (cy1 - cy0) / (sw * sh);
            }
        }
        vb->Unlock();
    }
    vb->Release();
}
// A texture's level 0: its size and format and, for a 32-bit one, whether it can be locked.
void effect_texture_stats(IDirect3DBaseTexture8* bt, EffectKey& k) {
    if (bt->GetType() != D3DRTYPE_TEXTURE) {
        return;
    }
    IDirect3DTexture8* tx = static_cast<IDirect3DTexture8*>(bt);
    D3DSURFACE_DESC dsc;
    if (FAILED(tx->GetLevelDesc(0, &dsc))) {
        return;
    }
    k.texture1_width = dsc.Width;
    k.texture1_height = dsc.Height;
    k.texture1_format = dsc.Format;
    if (dsc.Format != D3DFMT_A8R8G8B8 && dsc.Format != D3DFMT_X8R8G8B8) {
        return;
    }
    D3DLOCKED_RECT lr;
    if (FAILED(tx->LockRect(0, &lr, nullptr, D3DLOCK_READONLY))) {
        return;
    }
    k.texture1_lockable = 1;
    tx->UnlockRect(0);
}
// the tagged draw just recorded: the layer took it
void effect_record_accept() {
    if (
        effect_key_count_
            && effect_keys_[effect_key_count_ - 1].layer == 1
            && effect_keys_[effect_key_count_ - 1].draw_number == effect_record_index_) {
        effect_keys_[effect_key_count_ - 1].layer = 2;
    }
}
void effect_record(IDirect3DDevice8* d, UINT start, UINT n) {
    // tag: a layer draw recorded on its own (`fx range K K+1` with the census live), never merged into a usual key
    if (!effect_keys_live_) {
        return;
    }
    bool tag = effect_record_tag_;
    float cov = 0;
    effect_cover(d, start, n, &cov);
    void* tx = cache_.texture_known[0] ? cache_.textures[0] : nullptr;
    unsigned vs = cache_.vertex_shader_known ? cache_.vertex_shader : 0;
    unsigned op = cache_.stage_state_known[0][1] ? cache_.stage_states[0][1] : 0;
    unsigned dest =
        render_state_now(d, 20), src =
            render_state_now(d, 19), bl =
                render_state_now(d, 27), zw = render_state_now(d, 14), ze = render_state_now(d, 7);
    if (!tag) {
        for (int i = 0; i < effect_key_count_; ++i) {
            EffectKey& k = effect_keys_[i];
            if (
                k.texture == tx
                    && k.vertex_shader == vs
                    && k.colorop == op
                    && k.destblend == dest
                    && k.srcblend == src
                    && k.blend == bl
                    && k.zwriteenable == zw
                    && k.zenable == ze) {
                ++k.calls;
                k.primitives += n;
                k.cover += cov;
                return;
            }
        }
    }
    unsigned vbu = 0, vbp = 0;
    {
        IDirect3DVertexBuffer8* vb = nullptr;
        UINT st = 0;
        if (d && SUCCEEDED(d->GetStreamSource(0, &vb, &st)) && vb) {
            D3DVERTEXBUFFER_DESC vd;
            if (SUCCEEDED(vb->GetDesc(&vd))) {
                vbu = vd.Usage;
                vbp = vd.Pool;
            }
            vb->Release();
        }
    }
    if (effect_key_count_ >= kEffectKeys) {
        return;
    }
    EffectKey& k = effect_keys_[effect_key_count_++];
    std::memset(&k, 0, sizeof(k));
    k.layer = tag ? 1 : 0;
    k.draw_number = effect_record_index_;
    k.return_address = layer_caller_;
    k.vertex_buffer_usage = vbu;
    k.vertex_buffer_pool = vbp;
    if (client_viewport_known_) {
        k.viewport_min_z = client_viewport_.MinZ;
        k.viewport_max_z = client_viewport_.MaxZ;
    }
    // the device's own view of the lighting states and the vertex colours in the buffer, for a draw under study
    if (tag) {
        LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(d, D3DRS_LIGHTING, &k.device_lighting);
        LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(d, D3DRS_COLORVERTEX, &k.device_colorvertex);
        LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(d, D3DRS_AMBIENT, &k.device_ambient);
        LAGB_ORIGINAL(TokenOutFn, kDeviceSlotGetVertexShader)(d, &k.device_fvf);
        IDirect3DVertexBuffer8* vb = nullptr;
        UINT st = 0;
        if (SUCCEEDED(d->GetStreamSource(0, &vb, &st)) && vb) {
            k.stride = st;
            Mirror* m = mirror_find(vb, false, 0);
            unsigned nv = primitive_vertices(D3DPT_TRIANGLELIST, n);
            if (m && m->data && st >= 28) {
                unsigned cnt = 0;
                double acc[4] = { 0, 0, 0, 0 };
                for (unsigned i = 0; i < nv && i < 256; ++i) {
                    std::uint32_t off = (start + i) * st + 24;
                    if (off + 4 > m->cover) {
                        break;
                    }
                    DWORD c = *reinterpret_cast<const DWORD*>(m->data + off);
                    acc[0] += (c >> 16) & 255;
                    acc[1] += (c >> 8) & 255;
                    acc[2] += c & 255;
                    acc[3] += c >> 24;
                    ++cnt;
                }
                k.vertex_colour_count = cnt;
                for (int q = 0; q < 4; ++q) {
                    k.vertex_colour[q] = cnt ? static_cast<float>(acc[q] / cnt) : -1.0f;
                }
            }
            vb->Release();
        }
    }
    {
        DWORD v = 0;
        d->GetTextureStageState(0, D3DTSS_COLORARG1, &v);
        k.colorarg1 = v;
        d->GetTextureStageState(0, D3DTSS_COLORARG2, &v);
        k.colorarg2 = v;
        d->GetTextureStageState(0, D3DTSS_ALPHAOP, &v);
        k.alphaop = v;
        d->GetTextureStageState(0, D3DTSS_ALPHAARG1, &v);
        k.alphaarg1 = v;
        d->GetTextureStageState(0, D3DTSS_ALPHAARG2, &v);
        k.alphaarg2 = v;
        k.texturefactor = render_state_now(d, 60);
        k.zbias = render_state_now(d, 24);
        k.lighting = render_state_now(d, 28);
        d->GetTextureStageState(1, D3DTSS_COLOROP, &v);
        k.stage1_colorop = v;
        d->GetTextureStageState(1, D3DTSS_COLORARG1, &v);
        k.stage1_colorarg1 = v;
        d->GetTextureStageState(1, D3DTSS_COLORARG2, &v);
        k.stage1_colorarg2 = v;
        d->GetTextureStageState(1, D3DTSS_ALPHAOP, &v);
        k.stage1_alphaop = v;
        d->GetTextureStageState(1, D3DTSS_ALPHAARG1, &v);
        k.stage1_alphaarg1 = v;
        d->GetTextureStageState(1, D3DTSS_ALPHAARG2, &v);
        k.stage1_alphaarg2 = v;
        d->GetTextureStageState(1, D3DTSS_TEXCOORDINDEX, &v);
        k.stage1_texcoordindex = v;
        {
            IDirect3DBaseTexture8* t1 = nullptr;
            d->GetTexture(1, &t1);
            k.texture1 = reinterpret_cast<unsigned>(t1);
            if (t1) {
                effect_texture_stats(t1, k);
                t1->Release();
            }
        }
        k.alphatestenable = render_state_now(d, 15);
        k.alphafunc = render_state_now(d, 25);
        k.zenable_detail = render_state_now(d, 7);
        k.zfunc = render_state_now(d, 23);
        k.fogtablemode = render_state_now(d, 35);
        k.fogvertexmode = render_state_now(d, 140);
        k.fogcolor = render_state_now(d, 34);
        {
            DWORD s_ = render_state_now(d, 36), e_ = render_state_now(d, 37);
            std::memcpy(&k.fogstart, &s_, 4);
            std::memcpy(&k.fogend, &e_, 4);
        }
    }
    k.blendop = render_state_now(d, 171);
    k.texture = tx;
    k.vertex_shader = vs;
    k.colorop = op;
    k.destblend = dest;
    k.calls = 1;
    k.primitives = n;
    k.cover = cov;
    k.srcblend = src;
    k.blend = bl;
    k.zwriteenable = zw;
    k.zenable = ze;
    if (tx) {
        IDirect3DBaseTexture8* bt = static_cast<IDirect3DBaseTexture8*>(tx);
        if (bt->GetType() == D3DRTYPE_TEXTURE) {
            D3DSURFACE_DESC dsc;
            if (SUCCEEDED(static_cast<IDirect3DTexture8*>(bt)->GetLevelDesc(0, &dsc))) {
                k.width = dsc.Width;
                k.height = dsc.Height;
                k.format = dsc.Format;
            }
        }
    }
}
int lua_api_effect_census(lua_State* L) {
    if (lua_toboolean(L, 1)) {
        lagb_fx_census = 1;
        lua_pushboolean(L, true);
        return 1;
    }
    if (lagb_fx_census == 2) {
        lua_pushstring(L, lagb_fx_text);
        return 1;
    }
    lua_pushnil(L);
    return 1;
}
}  // namespace

// a draw h_DrawPrimitive is about to pass to the client
void debug_effect_census_draw(IDirect3DDevice8* d, D3DPRIMITIVETYPE t, UINT start, UINT n) {
    // the census reads n * 3 vertices: a list's count
    if (effect_keys_live_ && t == D3DPT_TRIANGLELIST) {
        effect_record(d, start, n);
    }
}
// a draw layer_draw looks at: while a frame is recorded, recorded on its own, tagged with its number
void debug_effect_census_layer_draw(IDirect3DDevice8* d, UINT start, UINT n) {
    if (effect_keys_live_) {
        effect_record_tag_ = true;
        effect_record(d, start, n);
        effect_record_tag_ = false;
    }
}
// layer_draw has accepted the draw it recorded last
void debug_effect_census_layer_took() {
    if (effect_keys_live_) {
        effect_record_accept();
    }
}
void debug_effect_census_frame_end() {
    if (effect_keys_live_) {
        effect_keys_live_ = false;
        int n = 0;
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i < effect_key_count_ && n < static_cast<int>(sizeof(lagb_fx_text)) - 400; ++i) {
                const EffectKey& k = effect_keys_[i];
                if (!k.blend && !k.layer) {
                    continue;
                }
                if ((pass == 0) != (k.layer == 2)) {
                    continue;
                }
                n += snprintf(
                    lagb_fx_text + n,
                    sizeof(lagb_fx_text) - n,
                    "%s%u ret %08x vb %x/%u tex %p %ux%u fmt %u vpz %.3f..%.3f dev lit %lu cv "
                        "%lu amb %08lx fvf %lx stride %lu vs %x src %u ble %u bop %u vcol %.0f %.0f "
                        "%.0f a %.0f (%u) s0 %u(%u,%u)/%u(%u,%u) s1 %u(%u,%u)/%u(%u,%u) tci1 %u "
                        "tex1 %08x %ux%u fmt %u%s tf %08x atest %u/%u zbias %u z %u/%u light %u fog table %u "
                        "vertex %u colour %08x range %.0f..%.0f dest %u zw %u: %u calls, %u prims, %.2f screens\n",
                    k.layer == 2 ? "A " : k.layer ? "L " : "",
                    k.draw_number,
                    k.return_address,
                    k.vertex_buffer_usage,
                    k.vertex_buffer_pool,
                    k.texture,
                    k.width,
                    k.height,
                    k.format,
                    static_cast<double>(k.viewport_min_z),
                    static_cast<double>(k.viewport_max_z),
                    static_cast<unsigned long>(k.device_lighting),
                    static_cast<unsigned long>(k.device_colorvertex),
                    static_cast<unsigned long>(k.device_ambient),
                    static_cast<unsigned long>(k.device_fvf),
                    static_cast<unsigned long>(k.stride),
                    k.vertex_shader,
                    k.srcblend,
                    k.blend,
                    k.blendop,
                    static_cast<double>(k.vertex_colour[0]),
                    static_cast<double>(k.vertex_colour[1]),
                    static_cast<double>(k.vertex_colour[2]),
                    static_cast<double>(k.vertex_colour[3]),
                    k.vertex_colour_count,
                    k.colorop,
                    k.colorarg1,
                    k.colorarg2,
                    k.alphaop,
                    k.alphaarg1,
                    k.alphaarg2,
                    k.stage1_colorop,
                    k.stage1_colorarg1,
                    k.stage1_colorarg2,
                    k.stage1_alphaop,
                    k.stage1_alphaarg1,
                    k.stage1_alphaarg2,
                    k.stage1_texcoordindex,
                    k.texture1,
                    k.texture1_width,
                    k.texture1_height,
                    k.texture1_format,
                    k.texture1_lockable ? " (lockable)" : "",
                    k.texturefactor,
                    k.alphatestenable,
                    k.alphafunc,
                    k.zbias,
                    k.zenable_detail,
                    k.zfunc,
                    k.lighting,
                    k.fogtablemode,
                    k.fogvertexmode,
                    k.fogcolor,
                    static_cast<double>(k.fogstart),
                    static_cast<double>(k.fogend),
                    k.destblend,
                    k.zwriteenable,
                    k.calls,
                    k.primitives,
                    static_cast<double>(k.cover));
            }
        }
        lagb_fx_census = 2;
    } else if (lagb_fx_census == 1) {
        effect_key_count_ = 0;
        effect_keys_live_ = true;
        lagb_fx_text[0] = 0;
    }
}
