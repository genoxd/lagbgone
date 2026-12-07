// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- render-target census (`rtcensus`): one frame's targets, their sizes and the draws on each ----
// For the question "what does an effect cost": the trace carries targets and draw calls but not sizes or
// primitive counts. 1 = record the next frame, 2 = recorded; the text is read by the Lua command.
namespace {
extern "C" {
int lagb_rtcensus = 0;
char lagb_rtcensus_text[4096] = {};
}
struct RenderTargetCensus {
    void* target;
    unsigned width, height, format, switches, draw_primitive_calls, draw_primitive_primitives,
        draw_indexed_primitive_calls, draw_indexed_primitive_primitives, draw_primitive_up_calls,
        draw_indexed_primitive_up_calls, viewport_width, viewport_height;
};
RenderTargetCensus render_target_census_[32];
int render_target_census_count_ = 0, render_target_census_current_ = -1;
bool render_target_census_live_ = false;
// what an entry of the order line records
enum CensusEvent {
    kCensusEventSwitch = 0,  // the client switched its render target
    kCensusEventEarlyComposite = 1,  // the effects layer went onto the frame before a switch
    kCensusEventLayerEnd = 2  // the layer's end of frame, before its last paint onto the frame
};
struct RenderTargetSequence {
    int kind;
    int target;
    unsigned dirty, layer, usual, viewport_width;
};
RenderTargetSequence render_target_sequence_[256];
int render_target_sequence_count_ = 0;
unsigned render_target_sequence_layer_ = 0, render_target_sequence_usual_ = 0;
void render_target_sequence_note(int kind, int target, unsigned dirty, unsigned vpw) {
    if (!render_target_census_live_ || render_target_sequence_count_ >= 256) {
        return;
    }
    render_target_sequence_[render_target_sequence_count_++] = {
        kind, target, dirty, render_target_sequence_layer_, render_target_sequence_usual_, vpw
    };
    render_target_sequence_layer_ = render_target_sequence_usual_ = 0;
}
void render_target_census_switch(IDirect3DSurface8* a) {
    if (!render_target_census_live_) {
        return;
    }
    int k = -1;
    for (int i = 0; i < render_target_census_count_; ++i) {
        if (render_target_census_[i].target == a) {
            k = i;
            break;
        }
    }
    if (k < 0) {
        if (render_target_census_count_ >= 32) {
            render_target_census_current_ = -1;
            return;
        }
        k = render_target_census_count_++;
        RenderTargetCensus& e = render_target_census_[k];
        std::memset(&e, 0, sizeof(e));
        e.target = a;
        D3DSURFACE_DESC dsc;
        if (a && SUCCEEDED(a->GetDesc(&dsc))) {
            e.width = dsc.Width;
            e.height = dsc.Height;
            e.format = dsc.Format;
        }
    }
    ++render_target_census_[k].switches;
    render_target_census_current_ = k;
}
void render_target_sequence_switch(IDirect3DSurface8* a, unsigned dirty, unsigned vpw) {
    if (!render_target_census_live_) {
        return;
    }
    int k = -1;
    for (int i = 0; i < render_target_census_count_; ++i) {
        if (render_target_census_[i].target == a) {
            k = i;
            break;
        }
    }
    render_target_sequence_note(kCensusEventSwitch, k, dirty, vpw);
}
// `rtcensus`: true asks for the next frame and returns true; false returns the text of the frame recorded, or nil
int lua_api_render_target_census(lua_State* L) {
    if (lua_toboolean(L, 1)) {
        lagb_rtcensus = 1;
        lua_pushboolean(L, true);
        return 1;
    }
    if (lagb_rtcensus == 2) {
        lua_pushstring(L, lagb_rtcensus_text);
        return 1;
    }
    lua_pushnil(L);
    return 1;
}
}  // namespace

void debug_census_draw(DebugCensusDraw call, UINT primitives) {
    if (!render_target_census_live_ || render_target_census_current_ < 0) {
        return;
    }
    RenderTargetCensus& e = render_target_census_[render_target_census_current_];
    ++render_target_sequence_usual_;
    if (call == kDebugCensusDrawPrimitive) {
        ++e.draw_primitive_calls;
        e.draw_primitive_primitives += primitives;
    } else if (call == kDebugCensusDrawIndexedPrimitive) {
        ++e.draw_indexed_primitive_calls;
        e.draw_indexed_primitive_primitives += primitives;
    } else if (call == kDebugCensusDrawPrimitiveUserPointer) {
        ++e.draw_primitive_up_calls;
    } else {
        ++e.draw_indexed_primitive_up_calls;
    }
    if (!e.viewport_width && client_viewport_known_) {
        e.viewport_width = client_viewport_.Width;
        e.viewport_height = client_viewport_.Height;
    }
}
void debug_census_switch(IDirect3DSurface8* target, bool layer_held_draws) {
    render_target_census_switch(target);
    render_target_sequence_switch(
        target, layer_held_draws ? 1u : 0u, client_viewport_known_ ? client_viewport_.Width : 0);
}
void debug_census_layer_draw() {
    if (render_target_census_live_) {
        ++render_target_sequence_layer_;
    }
}
void debug_census_early_composite() {
    render_target_sequence_note(kCensusEventEarlyComposite, -1, 1, 0);
}
void debug_census_layer_end() {
    render_target_sequence_note(kCensusEventLayerEnd, -1, layer_dirty_ ? 1u : 0u, 0);
}
void debug_census_frame_end() {
    if (render_target_census_live_) {
        render_target_census_live_ = false;
        int n = 0;
        for (
            int i = 0; i < render_target_census_count_ && n < static_cast<int>(sizeof(lagb_rtcensus_text)) - 160; ++i) {
            const RenderTargetCensus& e = render_target_census_[i];
            n += snprintf(
                lagb_rtcensus_text + n,
                sizeof(lagb_rtcensus_text) - n,
                "rt %p %ux%u fmt %u: switches %u, DP %u (%u prims), DIP %u (%u prims), UP %u/%u, viewport %ux%u\n",
                e.target,
                e.width,
                e.height,
                e.format,
                e.switches,
                e.draw_primitive_calls,
                e.draw_primitive_primitives,
                e.draw_indexed_primitive_calls,
                e.draw_indexed_primitive_primitives,
                e.draw_primitive_up_calls,
                e.draw_indexed_primitive_up_calls,
                e.viewport_width,
                e.viewport_height);
        }
        n += snprintf(
            lagb_rtcensus_text + n,
            sizeof(lagb_rtcensus_text) - n,
            "order (target letter, * = layer buffer held draws, draws "
                "since the previous event layer/usual, viewport width):");
        for (
            int i = 0; i < render_target_sequence_count_ && n < static_cast<int>(sizeof(lagb_rtcensus_text)) - 40; ++i
        ) {
            const RenderTargetSequence& s = render_target_sequence_[i];
            if (s.kind == kCensusEventSwitch) {
                n += snprintf(
                    lagb_rtcensus_text + n,
                    sizeof(lagb_rtcensus_text) - n,
                    " %c%s(%u/%u,%u)",
                    s.target < 0 ? '?' : static_cast<char>('A' + s.target),
                    s.dirty ? "*" : "",
                    s.layer,
                    s.usual,
                    s.viewport_width);
            } else {
                n += snprintf(
                    lagb_rtcensus_text + n,
                    sizeof(lagb_rtcensus_text) - n,
                    " %s(%u/%u)",
                    s.kind == kCensusEventEarlyComposite ? "comp" : "END",
                    s.layer,
                    s.usual);
            }
        }
        n += snprintf(lagb_rtcensus_text + n, sizeof(lagb_rtcensus_text) - n, "\n");
        lagb_rtcensus = 2;
    } else if (lagb_rtcensus == 1) {
        render_target_census_count_ = 0;
        render_target_census_current_ = -1;
        render_target_sequence_count_ = 0;
        render_target_sequence_layer_ = render_target_sequence_usual_ = 0;
        render_target_census_live_ = true;
        lagb_rtcensus_text[0] = 0;
        IDirect3DSurface8* rt = nullptr;
        if (device_ && SUCCEEDED(device_->GetRenderTarget(&rt)) && rt) {
            render_target_census_switch(rt);
            rt->Release();
        }
    }
}
