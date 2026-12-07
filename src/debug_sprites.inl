// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- `debug sprites on` / `debug sprites`: the draws of the slowest frame, one by one ----
// While on, every DrawPrimitive the client makes is noted: where in the client the call came from (the return address
// of its draw wrapper's caller, written as an address in FFXiMain.dll loaded at 0x10000000), its texture, its blend and
// depth states, the area of its triangles on the screen (fixed-function draws whose vertices the engine can read), and
// what became of it: the effects layer took it, the sprite cut made it smaller, or it was drawn whole (with the cut's
// reason). The notes of the last four frames are kept. When a frame is the slowest since `debug sprites on`, the two
// frames before it and the frame itself are set aside, and then the frame after it (the card works through a frame's
// draws while the next frames are put together, so its wait can show a frame late). `debug sprites` writes the four to
// C:\lagb_haze\sprites.txt and turns the notes off.
namespace {
// the client's draws since the load, as `debug sprites` notes them a frame: one count for each DebugCensusDraw, then
// their primitives (debug_draw_counted)
constexpr int kDebugDrawCountPrimitives = 4;
constexpr int kDebugDrawCounts = 5;
unsigned debug_draw_counts_[kDebugDrawCounts] = {};
struct DebugSprite {
    unsigned caller, vertex_shader, format;
    IDirect3DBaseTexture8* texture;
    float area, box[4], trim_area, trim_gone;
    unsigned short texture_width, texture_height, prims, left_whole_not_flat, behind;
    std::uint8_t type, blend, srcblend, destblend, blendop, zwriteenable, zenable, zfunc, alphatestenable, alphafunc,
        alpharef, light, fog, cull, why, taken, stage0_colour_states[3], stage0_alpha_states[3], stage1_colorop,
        stage1_alphaop, magfilter, minfilter, vertices;
};
struct DebugSpriteFrame {
    std::vector<DebugSprite> draws;
    double ms = 0, wait = 0, hooks = 0;
    unsigned count = 0, device_counts[kDebugDrawCounts] = {};
    bool haze = false;
};
// four each, made by `debug sprites on` and freed by `debug sprites` (no object here may need a destructor at the
// image's teardown)
bool debug_sprites_on_ = false;
DebugSpriteFrame* debug_sprite_frames_ = nullptr;
DebugSpriteFrame* debug_slowest_sprite_frame_ = nullptr;
int debug_sprite_frame_index_ = 0, debug_slowest_sprite_frame_after_pending_ = 0;
double debug_slowest_sprite_frame_ms_ = 0;
unsigned debug_sprite_frame_ = 0, debug_sprite_device_counts_[kDebugDrawCounts] = {};
DebugSprite* debug_sprite_current_ = nullptr;
// The frames around the slowest one, one line each (needs `cpu on`): the frame's length, the time inside the real
// Present, inside the other driver calls, inside all of our hooks, inside the probe flush before Present and in its
// read-back lock, inside the Present hook as a whole, the particle draws, and the three hooks with the most time. at:
// the clock (seconds since 1970) at the frame's end
struct DebugPace {
    double at;
    float ms, present, driver, hooks, probe, lock, present_hook_ms, top_ms[3];
    unsigned count;
    unsigned short particle_draws, top_id[3];
};
DebugPace debug_pace_ring_[128], debug_pace_before_[128], debug_pace_after_[64];
int debug_pace_index_ = 0, debug_pace_before_count_ = 0, debug_pace_after_count_ = 0, debug_pace_after_left_ = 0;
void debug_sprite_arm() {
    if (!debug_sprite_frames_) {
        debug_sprite_frames_ = new DebugSpriteFrame[4];
        debug_slowest_sprite_frame_ = new DebugSpriteFrame[4];
    }
    for (int k = 0; k < 4; ++k) {
        debug_sprite_frames_[k] = DebugSpriteFrame();
        debug_sprite_frames_[k].draws.reserve(4096);
        debug_slowest_sprite_frame_[k] = DebugSpriteFrame();
    }
    std::memcpy(debug_sprite_device_counts_, debug_draw_counts_, sizeof(debug_sprite_device_counts_));
    std::memset(debug_pace_ring_, 0, sizeof(debug_pace_ring_));
    debug_pace_index_ = 0;
    debug_pace_before_count_ = 0;
    debug_pace_after_count_ = 0;
    debug_pace_after_left_ = 0;
    debug_sprite_frame_index_ = 0;
    debug_slowest_sprite_frame_after_pending_ = 0;
    debug_slowest_sprite_frame_ms_ = 0;
    debug_sprite_frame_ = 0;
    debug_sprite_current_ = nullptr;
    debug_sprites_on_ = true;
}
// the frame's end; s: seconds since the frame before it ended. True: it is the slowest so far
bool debug_sprite_frame(double s, double wait_ms, double hooks_ms, bool haze) {
    if (!debug_sprites_on_) {
        return false;
    }
    bool best = false;
    DebugSpriteFrame& f = debug_sprite_frames_[debug_sprite_frame_index_];
    f.ms = s * 1e3;
    f.wait = wait_ms;
    f.hooks = hooks_ms;
    f.haze = haze;
    f.count = debug_sprite_frame_++;
    for (int k = 0; k < kDebugDrawCounts; ++k) {
        f.device_counts[k] = debug_draw_counts_[k] - debug_sprite_device_counts_[k];
        debug_sprite_device_counts_[k] = debug_draw_counts_[k];
    }
    if (f.ms > debug_slowest_sprite_frame_ms_) {
        debug_slowest_sprite_frame_ms_ = f.ms;
        for (int k = 0; k < 3; ++k) {
            debug_slowest_sprite_frame_[k] = debug_sprite_frames_[(debug_sprite_frame_index_ + 2 + k) % 4];
        }
        debug_slowest_sprite_frame_[3] = DebugSpriteFrame();
        debug_slowest_sprite_frame_after_pending_ = 1;
        best = true;
    } else if (debug_slowest_sprite_frame_after_pending_) {
        debug_slowest_sprite_frame_[3] = f;
        debug_slowest_sprite_frame_after_pending_ = 0;
    }
    debug_sprite_frame_index_ = (debug_sprite_frame_index_ + 1) % 4;
    debug_sprite_frames_[debug_sprite_frame_index_].draws.clear();
    debug_sprite_current_ = nullptr;
    return best;
}
void debug_pace_frame(DebugPace p, bool best) {
    if (!debug_sprites_on_) {
        return;
    }
    {
        FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        p.at = static_cast<double>(
            (static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime) / 1e7 - 11644473600.0;
    }
    p.count = debug_sprite_frame_ - 1;
    debug_pace_ring_[debug_pace_index_] = p;
    debug_pace_index_ = (debug_pace_index_ + 1) % 128;
    if (best) {
        for (int k = 0; k < 128; ++k) {
            debug_pace_before_[k] = debug_pace_ring_[(debug_pace_index_ + k) % 128];
        }
        debug_pace_before_count_ = 128;
        debug_pace_after_count_ = 0;
        debug_pace_after_left_ = 64;
    } else if (debug_pace_after_left_ > 0) {
        debug_pace_after_[debug_pace_after_count_++] = p;
        --debug_pace_after_left_;
    }
}
int debug_sprite_write() {  // the number of draws written, -1 when the file could not be made
    debug_sprites_on_ = false;
    debug_sprite_current_ = nullptr;
    if (!debug_slowest_sprite_frame_) {
        return -1;
    }
    FILE* f = fopen("C:/lagb_haze/sprites.txt", "w");
    if (!f) {
        return -1;
    }
    HMODULE mod = GetModuleHandleA("FFXiMain.dll");
    MODULEINFO mi = {};
    if (mod) {
        GetModuleInformation(GetCurrentProcess(), mod, &mi, sizeof(mi));
    }
    const unsigned lo = static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(mi.lpBaseOfDll)), size = mi.SizeOfImage;
    int total = 0;
    fprintf(f, "slowest frame since `debug sprites on`: %.3f ms\n", debug_slowest_sprite_frame_ms_);
    static const char* const kRel[4] = { "-2", "-1", "0", "+1" };
    for (int k = 0; k < 4; ++k) {
        const DebugSpriteFrame& fr = debug_slowest_sprite_frame_[k];
        fprintf(
            f,
            "FRAME %s number %u ms %.3f wait_ms %.3f hooks_ms %.3f "
                "haze %d dp %u dip %u dpup %u dipup %u prims %u notes %u\n",
            kRel[k],
            fr.count,
            fr.ms,
            fr.wait,
            fr.hooks,
            fr.haze ? 1 : 0,
            fr.device_counts[0],
            fr.device_counts[1],
            fr.device_counts[2],
            fr.device_counts[3],
            fr.device_counts[4],
            static_cast<unsigned>(fr.draws.size()));
        for (std::size_t i = 0; i < fr.draws.size(); ++i) {
            const DebugSprite& r = fr.draws[i];
            const unsigned c = (r.caller >= lo && r.caller - lo < size) ? r.caller - lo + 0x10000000u : r.caller;
            fprintf(
                f,
                "D %u caller %08x type %u prims %u vs %x tex %p %ux%u fmt %u blend %u src %u dst "
                    "%u op %u zwrite %u zenable %u zfunc %u atest %u afunc %u aref %u light %u fog %u "
                    "cull %u c0 %u,%u,%u a0 %u,%u,%u c1 %u a1 %u mag %u min %u verts %u area %.5f box "
                    "%.3f %.3f %.3f %.3f qarea %.5f qgone %.5f triwhole %u behind %u why %u taken %u\n",
                static_cast<unsigned>(i),
                c,
                r.type,
                r.prims,
                r.vertex_shader,
                static_cast<void*>(r.texture),
                r.texture_width,
                r.texture_height,
                r.format,
                r.blend,
                r.srcblend,
                r.destblend,
                r.blendop,
                r.zwriteenable,
                r.zenable,
                r.zfunc,
                r.alphatestenable,
                r.alphafunc,
                r.alpharef,
                r.light,
                r.fog,
                r.cull,
                r.stage0_colour_states[0],
                r.stage0_colour_states[1],
                r.stage0_colour_states[2],
                r.stage0_alpha_states[0],
                r.stage0_alpha_states[1],
                r.stage0_alpha_states[2],
                r.stage1_colorop,
                r.stage1_alphaop,
                r.magfilter,
                r.minfilter,
                r.vertices,
                r.area,
                r.box[0],
                r.box[1],
                r.box[2],
                r.box[3],
                r.trim_area,
                r.trim_gone,
                r.left_whole_not_flat,
                r.behind,
                r.why,
                r.taken);
            ++total;
        }
    }
    for (int k = 0; k < debug_pace_before_count_ + debug_pace_after_count_; ++k) {
        const DebugPace& q = k < debug_pace_before_count_
            ? debug_pace_before_[k]
            : debug_pace_after_[k - debug_pace_before_count_];
        if (q.ms <= 0) {
            continue;
        }
        fprintf(
            f,
            "PACE %d at %.6f number %u ms %.3f present %.3f driver %.3f hooks %.3f probe "
                "%.3f lock %.3f presenthook %.3f particles %u top %u %.3f %u %.3f %u %.3f\n",
            k - (debug_pace_before_count_ - 1),
            q.at,
            q.count,
            q.ms,
            q.present,
            q.driver,
            q.hooks,
            q.probe,
            q.lock,
            q.present_hook_ms,
            q.particle_draws,
            q.top_id[0],
            q.top_ms[0],
            q.top_id[1],
            q.top_ms[1],
            q.top_id[2],
            q.top_ms[2]);
    }
    fclose(f);
    delete[] debug_sprite_frames_;
    delete[] debug_slowest_sprite_frame_;
    debug_sprite_frames_ = nullptr;
    debug_slowest_sprite_frame_ = nullptr;
    return total;
}
}
void debug_draw_counted(DebugCensusDraw call, UINT primitives) {
    ++debug_draw_counts_[call];
    debug_draw_counts_[kDebugDrawCountPrimitives] += primitives;
}
void debug_sprite(IDirect3DDevice8* d, D3DPRIMITIVETYPE t, UINT start, UINT n) {
    debug_sprite_current_ = nullptr;
    if (!debug_sprites_on_ || lagb_in_hook != 1) {
        return;
    }
    std::vector<DebugSprite>& v = debug_sprite_frames_[debug_sprite_frame_index_].draws;
    if (v.size() >= 8192) {
        return;
    }
    DebugSprite r = {};
    r.caller = layer_caller_;
    r.type = static_cast<std::uint8_t>(t);
    r.prims = static_cast<unsigned short>(n > 0xFFFF ? 0xFFFF : n);
    r.why = 255;
    r.area = -1.0f;
    DWORD vsh = cache_.vertex_shader_known ? cache_.vertex_shader : 0;
    if (!cache_.vertex_shader_known) {
        LAGB_ORIGINAL(TokenOutFn, kDeviceSlotGetVertexShader)(d, &vsh);
    }
    r.vertex_shader = vsh;
    auto rs = [&](unsigned k) {
        return static_cast<std::uint8_t>(render_state_now(d, k) & 255);
    };
    r.blend = rs(27);
    r.srcblend = rs(19);
    r.destblend = rs(20);
    r.blendop = rs(171);
    r.zwriteenable = rs(14);
    r.zenable = rs(7);
    r.zfunc = rs(23);
    r.alphatestenable = rs(15);
    r.alphafunc = rs(25);
    r.alpharef = rs(24);
    r.light = rs(137);
    r.fog = rs(28);
    r.cull = rs(22);
    // 255: the engine's record does not hold it
    auto ts = [&](int s, int k) {
        return static_cast<std::uint8_t>((cache_.stage_state_known[s][k] ? cache_.stage_states[s][k] : 255) & 255);
    };
    r.stage0_colour_states[0] = ts(0, 1);
    r.stage0_colour_states[1] = ts(0, 2);
    r.stage0_colour_states[2] = ts(0, 3);
    r.stage0_alpha_states[0] = ts(0, 4);
    r.stage0_alpha_states[1] = ts(0, 5);
    r.stage0_alpha_states[2] = ts(0, 6);
    r.stage1_colorop = ts(1, 1);
    r.stage1_alphaop = ts(1, 4);
    r.magfilter = ts(0, 16);
    r.minfilter = ts(0, 17);
    r.texture = cache_.texture_known[0] ? cache_.textures[0] : nullptr;
    if (r.texture && r.texture->GetType() == D3DRTYPE_TEXTURE) {
        D3DSURFACE_DESC dsc = {};
        if (SUCCEEDED(static_cast<IDirect3DTexture8*>(r.texture)->GetLevelDesc(0, &dsc))) {
            r.texture_width = static_cast<unsigned short>(dsc.Width);
            r.texture_height = static_cast<unsigned short>(dsc.Height);
            r.format = static_cast<unsigned>(dsc.Format);
        }
    }
    // a fixed-function draw of untransformed positions: clip = position x world x view x projection
    if (
        !(vsh & 1)
            && (vsh & 0xE) == 2
            && cache_.transform_known[256]
            && cache_.transform_known[2]
            && cache_.transform_known[3]) {
        UINT nv = 0, stride = 0;
        int why = 0;
        const std::uint8_t* src = layer_draw_vertices(d, t, n, start, &nv, &stride, &why);
        if (src) {
            const float* W = cache_.transforms[256];
            const float* V = cache_.transforms[2];
            const float* P = cache_.transforms[3];
            float wv[16], m[16];
            for (int a = 0; a < 4; ++a) {
                for (int k = 0; k < 4; ++k) {
                    float x = 0;
                    for (int j = 0; j < 4; ++j) {
                        x += W[a * 4 + j] * V[j * 4 + k];
                    }
                    wv[a * 4 + k] = x;
                }
            }
            for (int a = 0; a < 4; ++a) {
                for (int k = 0; k < 4; ++k) {
                    float x = 0;
                    for (int j = 0; j < 4; ++j) {
                        x += wv[a * 4 + j] * P[j * 4 + k];
                    }
                    m[a * 4 + k] = x;
                }
            }
            const UINT tris = t == D3DPT_TRIANGLELIST ? nv / 3 : nv >= 3 ? nv - 2 : 0;
            double sum = 0;
            float B[4] = { 2, 2, -2, -2 };
            // each triangle's area on the screen, in screens: the part of it inside the screen, by its box (as
            // debug_particle_box counts it)
            for (UINT k = 0; k < tris; ++k) {
                const UINT ix[3] = {
                    t == D3DPT_TRIANGLELIST ? k * 3 : t == D3DPT_TRIANGLEFAN ? 0 : k,
                    t == D3DPT_TRIANGLELIST ? k * 3 + 1 : k + 1,
                    t == D3DPT_TRIANGLELIST ? k * 3 + 2 : k + 2
                };
                float px[3], py[3];
                bool behind = false;
                for (int j = 0; j < 3; ++j) {
                    float p[3];
                    std::memcpy(p, src + ix[j] * stride, 12);
                    const float cw = p[0] * m[3] + p[1] * m[7] + p[2] * m[11] + m[15];
                    if (!(cw > 1e-6f)) {
                        behind = true;
                        break;
                    }
                    px[j] = (p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12]) / cw;
                    py[j] = (p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13]) / cw;
                }
                if (behind) {
                    if (r.behind < 0xFFFF) {
                        ++r.behind;
                    }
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
                sum += 0.5 * std::fabs(
                    static_cast<double>(px[1] - px[0]) * (py[2] - py[0]) - static_cast<double>(px[2] - px[0]) * (py[1] -
                        py[0])) * 0.25 * static_cast<double>(cx1 - cx0) * (cy1 - cy0) / full;
                if (cx0 < B[0]) {
                    B[0] = cx0;
                }
                if (cy0 < B[1]) {
                    B[1] = cy0;
                }
                if (cx1 > B[2]) {
                    B[2] = cx1;
                }
                if (cy1 > B[3]) {
                    B[3] = cy1;
                }
            }
            r.area = static_cast<float>(sum);
            std::memcpy(r.box, B, sizeof(B));
            r.vertices = 1;
        }
    }
    v.push_back(r);
    debug_sprite_current_ = &v.back();
}
void debug_sprite_taken() {
    if (debug_sprite_current_) {
        debug_sprite_current_->taken = 1;
    }
}
namespace {
bool debug_one_copy_ = false;
}
bool debug_one_copy() {
    return debug_one_copy_;
}
bool debug_freeze() {
    return debug_freeze_way_ != 0;
}
// the sprite cut's texture reads since `debug trimreads`
namespace {
bool debug_trim_off_ = false;
unsigned long long debug_trim_read_start_ = 0, debug_trim_read_cycles_ = 0, debug_trim_read_longest_ = 0;
unsigned debug_trim_read_count_ = 0;
}
void debug_trim_read(bool begin) {
    if (begin) {
        debug_trim_read_start_ = __rdtsc();
        return;
    }
    const unsigned long long c = __rdtsc() - debug_trim_read_start_;
    debug_trim_read_cycles_ += c;
    ++debug_trim_read_count_;
    if (c > debug_trim_read_longest_) {
        debug_trim_read_longest_ = c;
    }
}
// the second frame of `debug pair2` is drawn whole
bool debug_trim_off() {
    return debug_trim_off_ || (debug_alternate_ == 4 && debug_alternate_parity_) || debug_layer_none();
}
void debug_trim_whole(int why) {
    if (why >= 0 && why < 14) {
        debug_call_frame_.trim_why[why] += 1;
    }
    if (debug_sprite_current_) {
        if (why == 13) {
            if (debug_sprite_current_->left_whole_not_flat < 0xFFFF) {
                ++debug_sprite_current_->left_whole_not_flat;
            }
        } else {
            debug_sprite_current_->why = static_cast<std::uint8_t>(why);
        }
    }
}
// the rectangle's area on the screen, in screens, and how much of it the cut left out
void debug_trim_cut_draw() {
    debug_call_frame_.trim_draws += 1;
}
void debug_probe_tests_flushed(unsigned count) {
    debug_call_frame_.probe_tests += count;
}
void debug_trim_quad(const float* p00, const float* pu, const float* pv, float kept) {
    if (!cache_.transform_known[256] || !cache_.transform_known[2] || !cache_.transform_known[3]) {
        return;
    }
    const float* W = cache_.transforms[256];
    const float* V = cache_.transforms[2];
    const float* P = cache_.transforms[3];
    float wv[16], m[16];
    for (int r = 0; r < 4; ++r) {
        for (int k = 0; k < 4; ++k) {
            float a = 0;
            for (int j = 0; j < 4; ++j) {
                a += W[r * 4 + j] * V[j * 4 + k];
            }
            wv[r * 4 + k] = a;
        }
    }
    for (int r = 0; r < 4; ++r) {
        for (int k = 0; k < 4; ++k) {
            float a = 0;
            for (int j = 0; j < 4; ++j) {
                a += wv[r * 4 + j] * P[j * 4 + k];
            }
            m[r * 4 + k] = a;
        }
    }
    float x[3], y[3];
    for (int i = 0; i < 3; ++i) {
        const float v[3] = {
            p00[0] + (i == 1 ? pu[0] : i == 2 ? pv[0] : 0),
            p00[1] + (i == 1 ? pu[1] : i == 2 ? pv[1] : 0),
            p00[2] + (i == 1 ? pu[2] : i == 2 ? pv[2] : 0)
        };
        const float cw = v[0] * m[3] + v[1] * m[7] + v[2] * m[11] + m[15];
        if (!(cw > 1e-6f)) {
            return;
        }
        x[i] = (v[0] * m[0] + v[1] * m[4] + v[2] * m[8] + m[12]) / cw;
        y[i] = (v[0] * m[1] + v[1] * m[5] + v[2] * m[9] + m[13]) / cw;
    }
    double area = std::fabs(
        static_cast<double>(x[1] - x[0]) * (y[2] - y[0]) - static_cast<double>(x[2] - x[0]) * (y[1] - y[0])) * 0.25;
    {
        const float x3 = x[1] + x[2] - x[0], y3 = y[1] + y[2] - y[0];
        float bx0 = x3, bx1 = x3, by0 = y3, by1 = y3;
        for (int i = 0; i < 3; ++i) {
            if (x[i] < bx0) {
                bx0 = x[i];
            }
            if (x[i] > bx1) {
                bx1 = x[i];
            }
            if (y[i] < by0) {
                by0 = y[i];
            }
            if (y[i] > by1) {
                by1 = y[i];
            }
        }
        // the part inside the screen, by the rectangle's box
        const double full = static_cast<double>(bx1 - bx0) * (by1 - by0);
        const float cx0 =
            bx0 < -1 ? -1 : bx0, cx1 = bx1 > 1 ? 1 : bx1, cy0 = by0 < -1 ? -1 : by0, cy1 = by1 > 1 ? 1 : by1;
        area = (full > 0 && cx1 > cx0 && cy1 > cy0) ? area * static_cast<double>(cx1 - cx0) * (cy1 - cy0) / full : 0.0;
    }
    debug_call_frame_.trim_quads += 1;
    debug_call_frame_.trim_area += area;
    debug_call_frame_.trim_gone += area * (1.0 - kept);
    if (debug_sprite_current_) {
        debug_sprite_current_->trim_area += static_cast<float>(area);
        debug_sprite_current_->trim_gone += static_cast<float>(area * (1.0 - kept));
    }
}
bool debug_particle(IDirect3DDevice8* d, D3DPRIMITIVETYPE t, UINT n) {
    DWORD vsh = cache_.vertex_shader_known ? cache_.vertex_shader : 0;
    if (!cache_.vertex_shader_known) {
        LAGB_ORIGINAL(TokenOutFn, kDeviceSlotGetVertexShader)(d, &vsh);
    }
    // the sprite and mesh format; the haze fans and the sky band come through the same site with other formats
    if (vsh != 0x152) {
        return false;
    }
    ++debug_particle_draws_;
    debug_particle_triangles_ += n;
    const DebugPending& q = debug_pending_draw_;
    DebugCallFrame& f = debug_call_frame_;
    for (int i = 0; i < kDebugCallCount; ++i) {
        f.pending_calls[i] += q.calls[i];
        f.pending_repeats[i] += q.repeats[i];
        f.pending_ms[i] += q.ms[i];
    }
    for (unsigned i = 0; i < q.render_state_count; ++i) {
        f.render_state_calls[q.render_states[i] & 255] += 1;
        f.render_state_repeats[q.render_states[i] & 255] += q.render_state_same[i];
    }
    f.render_states_lost += q.render_states_lost;
    // a plain sprite: does it continue a run the previous draw was part of (same texture, blend and stage operations,
    // nothing drawn in between)
    if (t == D3DPT_TRIANGLELIST) {
        const DWORD key[5] = {
            render_state_now(d, 19),
            render_state_now(d, 20),
            cache_.stage_state_known[0][1] ? cache_.stage_states[0][1] : 0,
            cache_.stage_state_known[0][4] ? cache_.stage_states[0][4] : 0,
            cache_.stage_state_known[1][1] ? cache_.stage_states[1][1] : 0
        };
        IDirect3DBaseTexture8* tex = cache_.texture_known[0] ? cache_.textures[0] : nullptr;
        f.lists += 1;
        if (
            !(
                debug_sprite_sequence_ + 1 == debug_draw_sequence_
                    && tex == debug_sprite_texture_
                    && !std::memcmp(key, debug_sprite_key_, sizeof(key)))) {
            f.runs += 1;
        }
        debug_sprite_sequence_ = debug_draw_sequence_;
        debug_sprite_texture_ = tex;
        std::memcpy(debug_sprite_key_, key, sizeof(key));
    }
    return debug_particle_drop_ || (debug_alternate_ == 2 && debug_alternate_parity_);
}
// `debug sprites on` (the notes started) and `debug sprites` (written and given up) as the Lua asked them: the notes'
// arrays are the draw hook's, so they are made, written and freed on the render thread, between frames
constexpr LONG kDebugSpritesArm = 1, kDebugSpritesWrite = 2;
volatile LONG debug_sprites_asked_ = 0;
void debug_sprites_request_take() {
    const LONG asked = InterlockedExchange(&debug_sprites_asked_, 0);
    if (asked == kDebugSpritesArm) {
        debug_sprite_arm();
    } else if (asked == kDebugSpritesWrite) {
        debug_sprite_write();
    }
}
