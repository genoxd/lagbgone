// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone, zone batching (the client's opaque zone draws copied once into world-space chunks and drawn per frame as
// one indexed draw per group of equal state), as the other parts may use it.
#ifndef LAGB_ZONE_H
#define LAGB_ZONE_H
#include "core.h"

namespace {
// Why the recorded run went onto the frame: zone_batch_flush's why, and the position lagb_zone_batch_flush_causes
// counts it at.
enum ZoneBatchFlushCause {
    // a DrawPrimitive the batcher did not take that is not opaque, depth-tested and depth-written
    // (zone_batch_other_draw)
    kZoneBatchFlushDrawNotSafe = 0,
    // an indexed draw of that kind, and in a debug build any indexed draw while the validation holds the run
    // (zone_batch_indexed_draw)
    kZoneBatchFlushIndexedDrawNotSafe = 1,
    kZoneBatchFlushUserPointerDraw = 2,  // DrawPrimitiveUP, DrawIndexedPrimitiveUP
    // Clear, CopyRects, SetRenderTarget, a viewport with other values (zone_batch_viewport), and the effects layer
    // binding its own target
    kZoneBatchFlushDeviceChange = 3,
    kZoneBatchFlushEndScene = 4,
    kZoneBatchFlushPresent = 5,
    kZoneBatchFlushOrderKept = 6,  // inside the batcher: a zone draw under another viewport than the run's
    kZoneBatchFlushCauses = 7  // lagb_zone_batch_flush_causes's positions
};
// zone_batch_try's answers
enum ZoneBatchAnswer {
    kZoneDrawNotTaken = 0,  // the client draws it
    kZoneDrawReplaced = 1,  // recorded for the frame's groups: the client's draw is replaced
    // a debug build's validation (`zonebatch validate on`): recorded and left to the client
    kZoneDrawRecordedAndLeft = 2
};
// A zone draw: recorded for the frame's groups, and its answer.
int zone_batch_try(IDirect3DDevice8* device, D3DPRIMITIVETYPE primitive_type, UINT start_vertex, UINT primitive_count);
// the recorded run drawn as its groups and the client's state put back; why: a ZoneBatchFlushCause
void zone_batch_flush(IDirect3DDevice8* device, ZoneBatchFlushCause why = kZoneBatchFlushOrderKept);
// a DrawPrimitive the batcher did not take, and an indexed draw, while a run is open: the run goes onto the frame
// first unless the draw cannot cover it
void zone_batch_other_draw(IDirect3DDevice8* device);
void zone_batch_indexed_draw(IDirect3DDevice8* device);
// h_SetViewport, before the viewport reaches the device: a run is drawn under the viewport it was recorded under, so
// one with other values than the device holds sends the run onto the frame first
inline void zone_batch_viewport(IDirect3DDevice8* device, const void* viewport);
// the frame's end: what the batcher made given back after `zonebatch off`, or the copies and chunks that left; the
// counts published for the Lua interface, the next frame begun
void zone_batch_frame_end();
// the client freed a buffer, or made one at a freed one's address: its geometries go, their copies with them; any
// thread
void zone_batch_buffer_gone(void* buffer);
// the client wrote the buffer: copy again before the next draw; any thread
void zone_batch_buffer_dirty(void* buffer);
// a deleted shader's handle can be reused for another program
void zone_batch_handle_forget(DWORD handle);
// before Reset: default-pool objects go; the managed chunks survive
void zone_batch_device_lost();
// everything the batcher made given up (the unload)
void zone_batch_release_all();
// `zonebatch on|off` taken (pol_frame), as zone_batch_asked_ says
void zone_batch_frame_request();

// settings and counters of the Lua interface
constexpr int kZoneBatchCounts = 15;  // lagb_zone_batch_counts's positions
constexpr int kZoneBatchUnrecognisedCauses = 4;  // lagb_zone_batch_unrecognised's positions
extern "C" {
// Zone batching: 1 while the client's opaque zone draws are batched (the device hooks offer them, the state cache keeps
// the sums)
extern int lagb_zonebatch;
// per frame (last) unless marked: [0] zone draws seen, [1] batched, [2] groups issued, [3] parts captured (total), [4]
// capture failures (total), [5] not recognised, [6] chunks (now), [7] vertices of the live copies (now), [8] indices
// issued, [9] flushes, [10] times the pool was given back whole (total), [11] shader failures (total), [12] copies
// that left (total), [13] groups whose key without the chunk was new in their run, [14] parts copied again after
// their buffer was written
extern unsigned int lagb_zone_batch_counts[kZoneBatchCounts];
// flushes per frame by cause, at the positions of ZoneBatchFlushCause
extern unsigned int lagb_zone_batch_flush_causes[kZoneBatchFlushCauses];
// zone-looking draws not taken, a frame: [0] no vertex shader program, [1] stride not 48, [2] primitive type, [3]
// program not one of the client's zone programs
extern unsigned int lagb_zone_batch_unrecognised[kZoneBatchUnrecognisedCauses];
}
// `zonebatch on|off` as the Lua asked it (1 or 0), taken at the frame's end by the render thread
// (zone_batch_frame_request): switching it on rebuilds the state sums that thread's state hooks keep
constexpr LONG kZoneBatchNotAsked = -1;
extern volatile LONG zone_batch_asked_;
// bit k: a shader handle the batcher has seen on a zone draw, and whose deletion had not been taken at the last frame's
// end, holds the client's k-point-light program; kept by the render thread (a new handle's bit at once, the bits
// counted again at the frame's end after a handle's record went), for `zonebatch`
extern unsigned int zone_batch_programs_;
}  // namespace

#if LAGB_DEBUG
// the buffers zone_batch.cpp was told of on another thread than the drawing one and handed to it (debug only, defined
// in debug_zone_diagnosis.inl, read by name)
extern "C" volatile LONG zone_batch_handed_over_count;
namespace {
// read by the debug files: debug_zone_diagnosis.inl (programs, groups, applied state) and debug_zone_validate.inl
unsigned int zone_batch_read_program(IDirect3DDevice8* device, DWORD handle, DWORD* program);
int zone_batch_program_variant(const DWORD* program, unsigned int dwords);
void zone_batch_draw_groups(IDirect3DDevice8* device, bool count_stats);
extern IDirect3DIndexBuffer8* zone_batch_index_ring_;
extern unsigned int zone_batch_frame_counts_[15];
extern std::uint8_t zone_batch_render_states_set_[256];
extern std::uint8_t zone_batch_stage_states_set_[8][32];
extern std::uint8_t zone_batch_textures_set_[8];
// zone draws recorded for the frame so far (also h_DrawPrimitive's validation check)
extern int zone_batch_draw_count_;
// and zone_batch_parts_, zone_batch_draws_, zone_batch_states_ and zone_batch_groups_, of zone_batch.cpp's own types
// ZoneBatchPart, ZoneBatchDraw, ZoneBatchState, ZoneBatchGroup
}  // namespace
#endif
#endif
