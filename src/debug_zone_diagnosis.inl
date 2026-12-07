// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- the zone batcher's diagnosis (`zonebatch mode N`, `zonebatch pick N`, `zonebatch programs`) ----
// read by name from outside, so with C linkage, in a block: a lone extern "C" declaration with a value draws a warning
extern "C" {
int lagb_zb_mode = 0;  // the diagnosis bits, by ZoneBatchMode
int lagb_zb_pick = -1;  // single-draw validation: test this ordinal only (-1 cycles)
// vertex buffers zone_batch_buffer_gone and zone_batch_buffer_dirty were given on another thread and handed to the
// drawing thread: a game test reads it to learn whether other threads release, make or write vertex buffers
volatile LONG zone_batch_handed_over_count = 0;
// the zone batcher's memory at the last frame's end, for a game test of its chunks: [0] vertices the chunk buffers
// hold room for, [1] of those, the vertices the copies wrote, [2] the vertices of the live copies, [3] the chunks open,
// [4] the indices the index ring holds
unsigned int lagb_zone_batch_memory[5] = {};
}

namespace {
// the bits of lagb_zb_mode
enum ZoneBatchMode {
    kZoneBatchModeOwnGroups = 1,  // every draw a group of its own
    kZoneBatchModeBlendedLeftOut = 4,  // blended zone draws left to the client, counted as not recognised
    // one zone draw a frame recorded, every other left to the client: the one lagb_zb_pick names, or each in turn
    kZoneBatchModeSingleDraw = 8,
    kZoneBatchModeEveryState = 16  // every state of a group applied and put back, not only those changed this frame
};
// single-draw validation: the ordinal of the zone draw recorded this frame; the zone draws of the last frame that had
// any
unsigned int zone_batch_single_cursor_ = 0, zone_batch_single_total_ = 0;

int lua_api_zone_batch_mode(lua_State* L) {
    lagb_zb_mode = static_cast<int>(lua_tointeger(L, 1));
    lua_pushboolean(L, true);
    return 1;
}
int lua_api_zone_batch_pick(lua_State* L) {
    lagb_zb_pick = static_cast<int>(lua_tointeger(L, 1));
    lua_pushboolean(L, true);
    return 1;
}
// the client's zone programs as the device holds them now: every programmable vertex shader handle (odd) of a zone
// program's size, with the program it matches (`zonebatch programs`; a read of the device, nothing cached)
// `zonebatch programs`: the device is asked for its vertex programs on the render thread, between frames, and the Lua
// reads the last reading after the frame. The handles asked are 1 to 0x7f, the odd ones: at most 64 readings.
constexpr DWORD kZoneProgramFirstHandle = 1, kZoneProgramHandleEnd = 0x80, kZoneProgramHandleStep = 2;
constexpr int kZoneProgramReadings = 64;
struct ZoneProgramReading {
    DWORD handle;
    unsigned int dwords;
    int lights;
};
ZoneProgramReading debug_zone_programs_[kZoneProgramReadings];
int debug_zone_program_count_ = 0;
volatile LONG debug_zone_programs_asked_ = 0;
// true: a reading is asked for (nothing returned); none: the last reading, a table each program
int lua_api_zone_batch_programs(lua_State* L) {
    if (lua_toboolean(L, 1)) {
        InterlockedExchange(&debug_zone_programs_asked_, 1);
        return 0;
    }
    lua_newtable(L);
    for (int n = 0; n < debug_zone_program_count_; ++n) {
        lua_newtable(L);
        lua_pushinteger(L, debug_zone_programs_[n].handle);
        lua_setfield(L, -2, "handle");
        lua_pushinteger(L, debug_zone_programs_[n].dwords);
        lua_setfield(L, -2, "dwords");
        lua_pushinteger(L, debug_zone_programs_[n].lights);
        lua_setfield(L, -2, "lights");
        lua_rawseti(L, -2, n + 1);
    }
    return 1;
}
}  // namespace

bool debug_zone_single_draw_leaves_out() {
    if (!(lagb_zb_mode & kZoneBatchModeSingleDraw)) {
        return false;
    }
    // zone_batch_record has counted the draw already: its ordinal in the frame is one less
    const unsigned int ordinal = zone_batch_frame_counts_[kZoneBatchCountDrawsSeen] - 1;
    return ordinal != zone_batch_single_cursor_ || zone_batch_draw_count_ != 0;
}
bool debug_zone_blended_left_out() {
    if (!(lagb_zb_mode & kZoneBatchModeBlendedLeftOut)) {
        return false;
    }
    ++zone_batch_frame_counts_[kZoneBatchCountNotRecognised];
    return true;
}
unsigned int debug_zone_own_group_word() {
    if (!(lagb_zb_mode & kZoneBatchModeOwnGroups)) {
        return 0u;
    }
    return static_cast<unsigned int>(zone_batch_draw_count_ + 1);
}
bool debug_zone_apply_every_state(
    IDirect3DDevice8* d, const void* group, DWORD* rs_now, DWORD (*tss_now)[32], IDirect3DBaseTexture8** tex_now) {
    if (!(lagb_zb_mode & kZoneBatchModeEveryState)) {
        return false;
    }
    const ZoneBatchGroup& G = *static_cast<const ZoneBatchGroup*>(group);
    const ZoneBatchState& S = zone_batch_states_[G.state];
    for (int k = 0; k < 256; ++k) {
        if (S.render_states[k] != 0xffffffffu && S.render_states[k] != rs_now[k]) {
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
                d, static_cast<D3DRENDERSTATETYPE>(k), S.render_states[k]);
            rs_now[k] = S.render_states[k];
            zone_batch_render_states_set_[k] = 1;
        }
    }
    for (int st = 0; st < 8; ++st) {
        for (int k = 0; k < 32; ++k) {
            if (S.stage_states[st][k] != 0xffffffffu && S.stage_states[st][k] != tss_now[st][k]) {
                LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
                    d, st, static_cast<D3DTEXTURESTAGESTATETYPE>(k), S.stage_states[st][k]);
                tss_now[st][k] = S.stage_states[st][k];
                zone_batch_stage_states_set_[st][k] = 1;
            }
        }
    }
    for (int i = 0; i < 8; ++i) {
        if (G.textures[i] != tex_now[i]) {
            LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(d, i, G.textures[i]);
            tex_now[i] = G.textures[i];
            zone_batch_textures_set_[i] = 1;
        }
    }
    return true;
}
void debug_zone_restore_every_state(IDirect3DDevice8* d) {
    if (!(lagb_zb_mode & kZoneBatchModeEveryState)) {
        return;
    }
    for (int k = 0; k < 256; ++k) {
        if (zone_batch_render_states_set_[k] && cache_.render_state_known[k]) {
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
                d, static_cast<D3DRENDERSTATETYPE>(k), cache_.render_states[k]);
        }
    }
    for (int st = 0; st < 8; ++st) {
        for (int k = 0; k < 32; ++k) {
            if (zone_batch_stage_states_set_[st][k] && cache_.stage_state_known[st][k]) {
                LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
                    d, st, static_cast<D3DTEXTURESTAGESTATETYPE>(k), cache_.stage_states[st][k]);
            }
        }
    }
}
void debug_zone_memory_frame_end() {
    unsigned int room = 0, written = 0, open = 0;
    for (int i = 0; i < zone_batch_count(zone_batch_chunks_); ++i) {
        const ZoneBatchChunk& chunk = zone_batch_chunks_[i];
        if (chunk.vertex_buffer) {
            room += chunk.capacity;
            written += chunk.used;
            open += chunk.open ? 1u : 0u;
        }
    }
    lagb_zone_batch_memory[0] = room;
    lagb_zone_batch_memory[1] = written;
    lagb_zone_batch_memory[2] = zone_batch_frame_counts_[kZoneBatchCountVerticesStored];
    lagb_zone_batch_memory[3] = open;
    lagb_zone_batch_memory[4] = zone_batch_index_ring_capacity_;
}
void debug_zone_single_draw_frame_end() {
    if (zone_batch_frame_counts_[kZoneBatchCountDrawsSeen]) {
        zone_batch_single_total_ = zone_batch_frame_counts_[kZoneBatchCountDrawsSeen];
    }
    if (lagb_zb_pick >= 0) {
        zone_batch_single_cursor_ = static_cast<unsigned int>(lagb_zb_pick);
    } else if (++zone_batch_single_cursor_ >= zone_batch_single_total_) {
        zone_batch_single_cursor_ = 0;
    }
}
void debug_zone_programs_request_take(IDirect3DDevice8* d) {
    if (!InterlockedExchange(&debug_zone_programs_asked_, 0)) {
        return;
    }
    int count = 0;
    for (DWORD handle = kZoneProgramFirstHandle; handle < kZoneProgramHandleEnd; handle += kZoneProgramHandleStep) {
        DWORD program[kZoneBatchProgramMaxDwords];
        const unsigned int dwords = zone_batch_read_program(d, handle, program);
        if (dwords) {
            debug_zone_programs_[count++] = { handle, dwords, zone_batch_program_variant(program, dwords) };
        }
    }
    debug_zone_program_count_ = count;
}
