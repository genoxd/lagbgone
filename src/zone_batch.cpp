// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the zone batcher (zone.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "zone.h"
#include "skin.h"
namespace {
// ---- zone batching -------------------------------------------------------------
extern "C" {
// Zone batching: the client's opaque zone draws (its own vs_1_1 programs, one DrawPrimitive per part with
// per-part constants) are copied once into world-space chunks and drawn per frame as one indexed draw per
// group of equal state, through derived shaders with the part constants hoisted.
int lagb_zonebatch = 0;
// by position, ZoneBatchCount below (zone.h lists them)
unsigned int lagb_zone_batch_counts[kZoneBatchCounts] = {};
// flushes per frame by cause, at the positions of ZoneBatchFlushCause (zone.h)
unsigned int lagb_zone_batch_flush_causes[kZoneBatchFlushCauses] = {};
// zone-looking draws not taken, a frame: [0] no vertex shader program, [1] stride not 48, [2] primitive type, [3]
// program not one of the client's zone programs
unsigned int lagb_zone_batch_unrecognised[kZoneBatchUnrecognisedCauses] = {};
}
#include "zone_vs.h"
// the client's zone vertices: 48 bytes, the chunk's copy adds the slot after them (ZoneBatchVertex)
constexpr unsigned int kZoneBatchClientVertexBytes = 48;
// a vertex program's handle has this bit set; a fixed-function vertex format's does not
constexpr DWORD kZoneBatchProgramHandleBit = 1;
constexpr unsigned int kZoneBatchMaxVertices = 65535;  // the most a 16-bit index reaches
constexpr unsigned int kZoneBatchCornersPerTriangle = 3;
constexpr unsigned int kZoneBatchStripExtraVertices = 2;  // a strip of n triangles has n + 2 vertices
// a new group's state snapshot is looked for among the run's last this many
constexpr int kZoneBatchStatesSearched = 8;
// zone_batch_hash_words: the start value and the multiplier of each word
constexpr unsigned int kZoneBatchHashStart = 2166136261u;
constexpr unsigned int kZoneBatchHashMultiplier = 16777619u;
// the device state the groups are recorded and drawn under (the cache's sizes are core.h's kStateCache*)
constexpr int kZoneBatchStageStates = 32;  // per stage, of the cache's 64
// a snapshot's state the cache did not know, a shader not yet set
constexpr unsigned int kZoneBatchStateUnknown = 0xffffffffu;
// what the device holds where the cache does not know it
constexpr unsigned int kZoneBatchDeviceStateUnknown = 0xfffffffeu;
// the vertex shader constants: four floats a register; the group's shared c0-c19, the slot table's stride and base
// in c19; the part's own c0-c4 and point lights c11-c14 (into the slot table); the group key's c5-c10 and c15-c18;
// eight pixel shader constants (core.h's kFloatsPerConstant and kKeptPixelConstants)
constexpr int kZoneBatchGroupConstants = 20;
constexpr int kZoneBatchSlotTableRegister = 19;
constexpr int kZoneBatchPartConstants = 5;
constexpr int kZoneBatchPointLightRegister = 11;
constexpr int kZoneBatchPointLightConstants = 4;
constexpr int kZoneBatchKeyConstantsFirst = 5;
constexpr int kZoneBatchKeyConstantsFirstCount = 6;
constexpr int kZoneBatchKeyConstantsSecond = 15;
constexpr int kZoneBatchKeyConstantsSecondCount = 4;
// a client program read back may come up to six dwords short of its full length (the reported size cuts the last
// instruction)
constexpr unsigned int kZoneBatchProgramShortDwords = 6;
// zone draws recorded for the frame so far: the draw hooks flush the open run only while it holds any
int zone_batch_draw_count_ = 0;
// The client's zone pass: one DrawPrimitive per part from static 48-byte vertex buffers through its own vs_1_1
// programs (kZoneClientVs: five, one per count of point lights on the part, 0 to 4), with the part's WVP in c0-c3, the
// sun in object space in c4 and point lights in c11-c14. Each geometry (buffer, start, count) is copied verbatim into a
// chunk with a slot number in a sixth register, once per simultaneous use (a tree drawn at 50 places needs 50 copies
// with 50 slots), and the frame's draws are issued at the next operation that must see them as one indexed draw per
// group of equal state, through the client's own programs patched to take the per-part constants from c[a0 + slot *
// stride] (kZoneVs). Every instruction and every input is the client's, so the pixels are the client's bit for bit;
// only the order changes: opaque groups merge regardless of order (depth-tested and depth-written, so the order decides
// equal-depth ties only), blended zone draws keep their order after them and merge with neighbours only.
// 52 bytes: the client's 48 and the slot
struct ZoneBatchVertex {
    float shader_input0[3];
    float shader_input3[3];
    DWORD colour;
    float uv[2];
    float shader_input15[3];
    float slot;
};
// The two kinds of copy, by the registers a part's own constants take in the slot table: kind 0 (the program without
// point lights) c0-c4, kind 1 c0-c4 and c11-c14.
enum ZoneBatchKind { kZoneBatchKindNoPointLights = 0, kZoneBatchKindPointLights = 1 };
constexpr int kZoneBatchKinds = 2;
const int kZoneBatchStride[kZoneBatchKinds] = {
    kZoneBatchPartConstants, kZoneBatchPartConstants + kZoneBatchPointLightConstants
};
// the slot table's first register, above those a group's draws share (c5-c19)
const int kZoneBatchConstantBase = 24;
// The vertex shader constant registers the device has, which the slot table may fill: what both supported layers
// report (D3D9Adapter::GetDeviceCaps sets MaxVertexShaderConst to caps::MaxFloatConstantsVS, 256, in d8vk 1.0 and
// DXVK 2.5.1).
constexpr int kZoneBatchSlotTableRegisters = 256;
// the copies a chunk holds, one slot each: as many strides as the registers above the base hold (46 and 25)
const int kZoneBatchSlots[kZoneBatchKinds] = {
    (kZoneBatchSlotTableRegisters - kZoneBatchConstantBase) / kZoneBatchStride[0],
    (kZoneBatchSlotTableRegisters - kZoneBatchConstantBase) / kZoneBatchStride[1]
};
// an open chunk's first buffer, in vertices (1,277,952 bytes), unless its first copy is larger
const unsigned int kZoneBatchChunkVertices = 24576;
// A chunk: one managed vertex buffer of copies of one kind, a slot each. One chunk a kind is open and takes the new
// copies, its buffer made larger when one does not fit; it closes when its slots are used or a copy would pass the
// 16-bit index reach, and is made again at a frame's end at the size its copies fill (zone_batch_chunk_trim). A copy
// that leaves leaves its vertices dead in the chunk; a chunk with no live copy, or more than half of its vertices dead,
// goes at a frame's end (zone_batch_chunks_upkeep).
struct ZoneBatchChunk {
    IDirect3DVertexBuffer8* vertex_buffer;  // null: a free record, which the next chunk made takes
    unsigned int capacity;  // the vertices the buffer holds
    unsigned int used;  // the vertices its copies have written
    unsigned int dead;  // of those, the vertices of copies that left
    int kind;
    int slots;  // the slots given to copies
    int live_copies;
    bool open;
};
GrowingArray<ZoneBatchChunk> zone_batch_chunks_;  // as many as the copies fill
int zone_batch_open_chunk_[kZoneBatchKinds] = { -1, -1 };  // each kind's open chunk (-1: none)
// The pool: the geometries the client's zone draws come from and their copies in the chunks, as many as the zone's
// files hold (nothing in the client's code bounds them). A geometry leaves when its buffer dies
// (zone_batch_buffer_gone), its copies with it; a copy leaves too when its chunk goes. One copy of a geometry:
struct ZoneBatchPart {
    int next;  // the geometry's next copy; once it left, the next dead copy; once its record is free, the next free one
    int chunk;  // the chunk it lies in
    int slot;  // its slot there
    unsigned int first;  // its first vertex in the chunk's buffer
    unsigned int vertex_count;
    std::uint16_t* indices;  // its triangles, as indices into the chunk's buffer
    unsigned int index_count;
    bool stale;  // the client wrote the buffer since the copy was made: copied again before its next draw
};
GrowingArray<ZoneBatchPart> zone_batch_parts_;
// the copies that left, linked through next: their indices are freed and their records free once no run is open, since
// a draw the run recorded may still use them (zone_batch_free_dead_copies)
int zone_batch_dead_parts_ = -1;
int zone_batch_free_parts_ = -1;  // the free records, linked through next
struct ZoneBatchGeometry {
    void* vertex_buffer;
    unsigned int start;  // the draw's first vertex in the buffer
    unsigned int count;  // its primitives
    D3DPRIMITIVETYPE type;
    int first[kZoneBatchKinds];  // its first copy of each kind (-1: none)
    int last[kZoneBatchKinds];
    int cursor[kZoneBatchKinds];  // the next copy of each kind the run has not drawn yet
    unsigned int flush_id;  // the run (zone_batch_flush_id_) the cursors belong to
    int next_of_buffer;  // the buffer's next geometry; on the free list, the next free one
};
GrowingArray<ZoneBatchGeometry> zone_batch_geometries_;
int zone_batch_free_geometries_ = -1;  // the places of dead geometries, linked through next_of_buffer
// by buffer address: the buffer's first geometry, the others linked through next_of_buffer
GrowingTable<int> zone_batch_buffers_;
unsigned int zone_batch_flush_id_ = 1;
// The run: its draws, its groups and the state snapshots they were recorded under, as many as it records (nothing in
// the client's code bounds the zone draws of a frame), emptied where the run ends (zone_batch_discard_pending) with
// their memory kept for the next.
// the part's constants at the draw: c0-c4, c11-c14
struct ZoneBatchDraw {
    int part;  // the copy drawn
    int next;  // the group's next draw (-1: the last)
    float part_constants[(kZoneBatchPartConstants + kZoneBatchPointLightConstants) * kFloatsPerConstant];
};
GrowingArray<ZoneBatchDraw> zone_batch_draws_;  // zone_batch_draw_count_ of them
// render and stage states as they stood, shared by the groups recorded under them
struct ZoneBatchState {
    unsigned int render_state_sum;
    unsigned int stage_state_sum;
    DWORD render_states[kStateCacheRenderStates];
    DWORD stage_states[kStateCacheStages][kZoneBatchStageStates];
};
GrowingArray<ZoneBatchState> zone_batch_states_;
struct ZoneBatchGroup {
    unsigned int key;  // the group key, the chunk in it
    unsigned int key_without_chunk;  // the census's key
    int variant;  // which of the client's zone programs its draws came through
    int chunk;
    int count;  // its draws
    int first_draw;  // linked through ZoneBatchDraw::next
    int last_draw;
    int state;  // its snapshot in zone_batch_states_
    int next_drawn;  // the group drawn after this one (zone_batch_draw_order)
    bool blended;
    DWORD pixel_shader;
    float pixel_constants[kKeptPixelConstants * kFloatsPerConstant];
    float shared_constants[kZoneBatchGroupConstants * kFloatsPerConstant];
    IDirect3DBaseTexture8* textures[kStateCacheStages];
    unsigned int index_count;  // its draws' indices together
    unsigned int first_index;  // where they start in the index ring
};
GrowingArray<ZoneBatchGroup> zone_batch_groups_;
int zone_batch_last_group_ = -1;
// the run's opaque groups by key: the group's index
GrowingTable<int> zone_batch_group_hash_;
// census: the keys without the chunk the run has seen (1)
GrowingTable<int> zone_batch_key_hash_;
// a ring: discarded at the first flush of a frame, appended to after
IDirect3DIndexBuffer8* zone_batch_index_ring_ = nullptr;
unsigned int zone_batch_index_ring_capacity_ = 0;  // in indices
unsigned int zone_batch_index_ring_at_ = 0;  // where the next run's indices go
bool zone_batch_index_ring_fresh_ = false;
DWORD zone_batch_shader_[kZoneVsN] = {};
bool zone_batch_shader_failed_[kZoneVsN] = {};
// a client's shader handle the batcher has seen, with the zone program it is (-1: none)
struct ZoneBatchHandle {
    DWORD handle;
    int variant;
};
// The handles seen, as many as the client keeps alive (not established from its code: they grow). The first
// zone_batch_handle_count_ are the live ones; a deleted handle's place takes the last live one, and the places after
// the live ones are kept for the next handles.
GrowingArray<ZoneBatchHandle> zone_batch_handles_;
int zone_batch_handle_count_ = 0;
unsigned int zone_batch_programs_ = 0;
// a handle's record went: zone_batch_programs_ is counted again at the frame's end (zone_batch_frame_end)
bool zone_batch_programs_stale_ = false;
volatile LONG zone_batch_asked_ = kZoneBatchNotAsked;
unsigned int zone_batch_frame_counts_[kZoneBatchCounts] = {};
// What zone_batch_frame_counts_ counts and lagb_zone_batch_counts publishes, by position (zone.h describes them)
enum ZoneBatchCount {
    kZoneBatchCountDrawsSeen = 0,
    kZoneBatchCountDrawsBatched = 1,
    kZoneBatchCountGroupsIssued = 2,
    kZoneBatchCountPartsCaptured = 3,
    kZoneBatchCountCaptureFailures = 4,
    kZoneBatchCountNotRecognised = 5,
    kZoneBatchCountChunksMade = 6,
    kZoneBatchCountVerticesStored = 7,
    kZoneBatchCountIndicesIssued = 8,
    kZoneBatchCountFlushes = 9,
    kZoneBatchCountPoolResets = 10,
    kZoneBatchCountShaderFailures = 11,
    kZoneBatchCountPartsDropped = 12,
    kZoneBatchCountKeysWithoutChunk = 13,
    kZoneBatchCountPartsRecaptured = 14
};
// what zone_batch_frame_unrecognised_ and lagb_zone_batch_unrecognised count, by position
enum ZoneBatchUnrecognised {
    kZoneBatchUnrecognisedNoProgram = 0,
    kZoneBatchUnrecognisedStride = 1,
    kZoneBatchUnrecognisedPrimitive = 2,
    kZoneBatchUnrecognisedProgram = 3  // a program, not one of the zone programs
};
unsigned int zone_batch_frame_flush_causes_[kZoneBatchFlushCauses] = {};
unsigned int zone_batch_frame_unrecognised_[kZoneBatchUnrecognisedCauses] = {};
// the viewport generation (zone_batch_viewport_generation_) when the run began: a run holds one viewport
unsigned int zone_batch_run_viewport_generation_ = 0;
// what a flush changed, to put back
std::uint8_t zone_batch_render_states_set_[kStateCacheRenderStates];
std::uint8_t zone_batch_stage_states_set_[kStateCacheStages][kZoneBatchStageStates];
std::uint8_t zone_batch_textures_set_[kStateCacheStages];
float zone_batch_pixel_constants_now_[kKeptPixelConstants * kFloatsPerConstant];
float zone_batch_pixel_constants_before_[kKeptPixelConstants * kFloatsPerConstant];

// a growing array's count, as the int the batcher indexes with
template <typename Element> int zone_batch_count(const GrowingArray<Element>& array) {
    return static_cast<int>(array.count());
}
// `count` 32-bit words of `data` taken into a hash (FNV-1a over words), from `hash` on
unsigned int zone_batch_hash_words(const void* data, unsigned int count, unsigned int hash = kZoneBatchHashStart) {
    const unsigned int* words = static_cast<const unsigned int*>(data);
    for (unsigned int word = 0; word < count; ++word) {
        hash ^= words[word];
        hash *= kZoneBatchHashMultiplier;
    }
    return hash;
}
// a deleted shader's handle can be reused for another program: its record goes (the drawing thread;
// zone_batch_handle_forget below hands another thread's deletion over). Inlined into h_DeleteVertexShader, which makes
// no call for it.
__attribute__((always_inline)) inline void zone_batch_forget_handle(DWORD handle) {
    for (int place = 0; place < zone_batch_handle_count_; ++place) {
        if (zone_batch_handles_[place].handle == handle) {
            zone_batch_handles_[place] = zone_batch_handles_[--zone_batch_handle_count_];
            zone_batch_programs_stale_ = true;
            return;
        }
    }
}
// the sizes in bytes between which a vertex program can be one of the client's zone programs (81 to 182 dwords)
const DWORD kZoneBatchProgramMinBytes = 64;
const DWORD kZoneBatchProgramMaxBytes = 1024;
const unsigned int kZoneBatchProgramMaxDwords = kZoneBatchProgramMaxBytes / sizeof(DWORD);
// The vertex program the device holds under `handle`, read into `program` (kZoneBatchProgramMaxDwords long): its
// length in dwords as the device reports it, 0 when the handle is not a program of a zone program's size.
unsigned int zone_batch_read_program(IDirect3DDevice8* device, DWORD handle, DWORD* program) {
    DWORD size = 0;
    if (
        FAILED( LAGB_ORIGINAL(GetShaderDataFn, kDeviceSlotGetVertexShaderFunction)(device, handle, nullptr, &size) )
            || size < kZoneBatchProgramMinBytes
            || size > kZoneBatchProgramMaxBytes) {
        return 0;
    }
    DWORD read = size;
    if ( FAILED( LAGB_ORIGINAL(GetShaderDataFn, kDeviceSlotGetVertexShaderFunction)(device, handle, program, &read) )) {
        return 0;
    }
    return size / sizeof(DWORD);
}
// which of the client's zone programs a program zone_batch_read_program read is (-1: none); `dwords`: the length it
// returned
int zone_batch_program_variant(const DWORD* program, unsigned int dwords) {
    // the reported size cuts the last instruction; the prefix identifies the program
    for (int variant = 0; variant < kZoneVsN; ++variant) {
        if (dwords > kZoneClientVsDwords[variant]) {
            continue;
        }
        if (
            std::memcmp(program, kZoneClientVs[variant], dwords * sizeof(DWORD)) == 0
                && kZoneClientVsDwords[variant] - dwords <= kZoneBatchProgramShortDwords) {
            return variant;
        }
    }
    return -1;
}
// which of the client's zone programs the device holds under `handle`, by the program's bytes (-1: none)
int zone_batch_match(IDirect3DDevice8* device, DWORD handle) {
    DWORD program[kZoneBatchProgramMaxDwords];
    const unsigned int dwords = zone_batch_read_program(device, handle, program);
    if (!dwords) {
        return -1;
    }
    return zone_batch_program_variant(program, dwords);
}
// The same, from the batcher's record of the handle: a handle is matched by its bytes at its first zone draw and
// remembered.
int zone_batch_variant(IDirect3DDevice8* device, DWORD handle) {
    for (int place = 0; place < zone_batch_handle_count_; ++place) {
        if (zone_batch_handles_[place].handle == handle) {
            return zone_batch_handles_[place].variant;
        }
    }
    // a handle not seen before: matched once and remembered after the live ones; without memory for its place it is
    // not remembered, and matched again at its next draw
    int variant = zone_batch_match(device, handle);
    ZoneBatchHandle* seen = zone_batch_handle_count_ < zone_batch_count(zone_batch_handles_)
        ? &zone_batch_handles_[zone_batch_handle_count_]
        : zone_batch_handles_.push();
    if (seen) {
        seen->handle = handle;
        seen->variant = variant;
        ++zone_batch_handle_count_;
        if (variant >= 0) {
            zone_batch_programs_ |= 1u << variant;
        }
    }
    return variant;
}
// A new geometry of the buffer, at the place of a dead one or a new place; null without memory for it or for the
// buffer's entry (the draw then stays the client's). Kept out of h_DrawPrimitive, where zone_batch_geometry is inlined:
// grown by it, h_DrawPrimitive would pass the compiler's limit for inlining.
__attribute__((noinline)) ZoneBatchGeometry* zone_batch_new_geometry(
    void* buffer, unsigned int start, unsigned int count, D3DPRIMITIVETYPE type) {
    const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(buffer);
    const int* known = zone_batch_buffers_.find(key);
    const int next_of_buffer = known ? *known : -1;
    int index = zone_batch_free_geometries_;
    if (index >= 0) {
        zone_batch_free_geometries_ = zone_batch_geometries_[index].next_of_buffer;
    } else if (zone_batch_geometries_.push()) {
        index = zone_batch_count(zone_batch_geometries_) - 1;
    } else {
        return nullptr;
    }
    int* first = zone_batch_buffers_.insert(key);
    if (!first) {
        zone_batch_geometries_[index].next_of_buffer = zone_batch_free_geometries_;
        zone_batch_free_geometries_ = index;
        return nullptr;
    }
    *first = index;
    ZoneBatchGeometry& geometry = zone_batch_geometries_[index];
    std::memset(&geometry, 0, sizeof(geometry));
    geometry.vertex_buffer = buffer;
    geometry.start = start;
    geometry.count = count;
    geometry.type = type;
    for (int kind = 0; kind < kZoneBatchKinds; ++kind) {
        geometry.first[kind] = geometry.last[kind] = geometry.cursor[kind] = -1;
    }
    geometry.next_of_buffer = next_of_buffer;
    return &geometry;
}
// The geometry (buffer, start, count, type), made at its first draw: its buffer's entry, then its own among the
// buffer's geometries.
ZoneBatchGeometry* zone_batch_geometry(void* buffer, unsigned int start, unsigned int count, D3DPRIMITIVETYPE type) {
    const int* first = zone_batch_buffers_.find(reinterpret_cast<std::uintptr_t>(buffer));
    for (int index = first ? *first : -1; index >= 0; index = zone_batch_geometries_[index].next_of_buffer) {
        ZoneBatchGeometry& geometry = zone_batch_geometries_[index];
        if (geometry.start == start && geometry.count == count && geometry.type == type) {
            return &geometry;
        }
    }
    return zone_batch_new_geometry(buffer, start, count, type);
}
// A chunk buffer of `vertices` vertices, marked as the engine's own so that the lock hook does not mirror it (a copy of
// the whole buffer at every lock); null when the device refused it. Not write-only: a chunk made again reads its copies
// back from the buffer it had, and in both layers the flag only takes the host's read access from a managed buffer's
// staging copy, which a lock answers (D3D9CommonBuffer::CreateStagingBuffer, d8vk 1.0 and DXVK 2.5.1).
IDirect3DVertexBuffer8* zone_batch_chunk_buffer(unsigned int vertices) {
    IDirect3DVertexBuffer8* buffer = nullptr;
    if (
        FAILED(device_->CreateVertexBuffer(vertices * sizeof(ZoneBatchVertex), 0, 0, D3DPOOL_MANAGED, &buffer))
            || !buffer) {
        return nullptr;
    }
    Mirror* mirror = mirror_find(buffer, true, 0);
    if (mirror) {
        mirror->is_ring = true;
    }
    return buffer;
}
// The chunk's buffer made again at `vertices` (at least the vertices its copies have written), the copies carried
// across; false when the device refused the buffer or a lock, the old buffer then kept.
bool zone_batch_chunk_remake(ZoneBatchChunk& chunk, unsigned int vertices) {
    IDirect3DVertexBuffer8* buffer = zone_batch_chunk_buffer(vertices);
    if (!buffer) {
        return false;
    }
    const UINT bytes = chunk.used * sizeof(ZoneBatchVertex);
    BYTE* from = nullptr;
    BYTE* to = nullptr;
    bool copied = false;
    if (SUCCEEDED(chunk.vertex_buffer->Lock(0, bytes, &from, D3DLOCK_READONLY)) && from) {
        if (SUCCEEDED(buffer->Lock(0, bytes, &to, 0)) && to) {
            std::memcpy(to, from, bytes);
            buffer->Unlock();
            copied = true;
        }
        chunk.vertex_buffer->Unlock();
    }
    if (!copied) {
        buffer->Release();
        return false;
    }
    chunk.vertex_buffer->Release();
    chunk.vertex_buffer = buffer;
    chunk.capacity = vertices;
    return true;
}
// A new open chunk of the kind, its buffer large enough for a first copy of `vertex_count`, in a free record or a new
// one; -1 when the device refused the buffer or no memory was had for the record.
int zone_batch_chunk_new(int kind, unsigned int vertex_count) {
    const unsigned int capacity = vertex_count > kZoneBatchChunkVertices ? vertex_count : kZoneBatchChunkVertices;
    IDirect3DVertexBuffer8* buffer = zone_batch_chunk_buffer(capacity);
    if (!buffer) {
        return -1;
    }
    int index = -1;
    for (int record = 0; record < zone_batch_count(zone_batch_chunks_) && index < 0; ++record) {
        if (!zone_batch_chunks_[record].vertex_buffer) {
            index = record;
        }
    }
    if (index < 0) {
        if (!zone_batch_chunks_.push()) {
            buffer->Release();
            return -1;
        }
        index = zone_batch_count(zone_batch_chunks_) - 1;
    }
    ZoneBatchChunk& chunk = zone_batch_chunks_[index];
    std::memset(&chunk, 0, sizeof(chunk));
    chunk.vertex_buffer = buffer;
    chunk.capacity = capacity;
    chunk.kind = kind;
    chunk.open = true;
    return index;
}
// The open chunk of the kind with a slot and room for a copy of `vertex_count`: its buffer made larger (twice, up to
// the index reach) when the copy does not fit, or, when it has no slot left or the copy would pass the reach, closed
// and a new one opened; -1 when the device refused a buffer.
int zone_batch_chunk_for(int kind, unsigned int vertex_count) {
    const int open = zone_batch_open_chunk_[kind];
    if (open >= 0) {
        ZoneBatchChunk& chunk = zone_batch_chunks_[open];
        const unsigned int needed = chunk.used + vertex_count;
        if (chunk.slots < kZoneBatchSlots[kind] && needed <= kZoneBatchMaxVertices) {
            if (needed <= chunk.capacity) {
                return open;
            }
            const unsigned int doubled = chunk.capacity * 2 < kZoneBatchMaxVertices
                ? chunk.capacity * 2
                : kZoneBatchMaxVertices;
            return zone_batch_chunk_remake(chunk, needed > doubled ? needed : doubled) ? open : -1;
        }
        chunk.open = false;
        zone_batch_open_chunk_[kind] = -1;
    }
    zone_batch_open_chunk_[kind] = zone_batch_chunk_new(kind, vertex_count);
    return zone_batch_open_chunk_[kind];
}
// `count` of the client's vertices written into the chunk from its vertex `first` on, each with the slot after it;
// false when the chunk's buffer could not be locked.
bool zone_batch_copy_rows(int chunk, unsigned int first, const std::uint8_t* source, unsigned int count, float slot) {
    IDirect3DVertexBuffer8* buffer = zone_batch_chunks_[chunk].vertex_buffer;
    BYTE* locked = nullptr;
    if (FAILED(buffer->Lock(first * sizeof(ZoneBatchVertex), count * sizeof(ZoneBatchVertex), &locked, 0)) || !locked) {
        return false;
    }
    for (unsigned int vertex = 0; vertex < count; ++vertex) {
        std::memcpy(
            locked + vertex * sizeof(ZoneBatchVertex),
            source + vertex * kZoneBatchClientVertexBytes,
            kZoneBatchClientVertexBytes);
        std::memcpy(locked + vertex * sizeof(ZoneBatchVertex) + kZoneBatchClientVertexBytes, &slot, sizeof(slot));
    }
    buffer->Unlock();
    return true;
}
// The copy's indices into its chunk, a triangle list: a list's own corners, a strip's turned into triangles of the
// same winding.
void zone_batch_triangle_indices(ZoneBatchPart& part, D3DPRIMITIVETYPE type, unsigned int count) {
    if (type == D3DPT_TRIANGLELIST) {
        for (unsigned int vertex = 0; vertex < part.vertex_count; ++vertex) {
            part.indices[vertex] = static_cast<std::uint16_t>(part.first + vertex);
        }
        return;
    }
    // a strip's triangle n is its vertices n, n + 1 and n + 2; every second one turns the other way, so its first two
    // corners change places
    for (unsigned int triangle = 0; triangle < count; ++triangle) {
        unsigned int first_corner = triangle;
        unsigned int second_corner = triangle + 1;
        unsigned int third_corner = triangle + 2;
        if (triangle & 1) {
            unsigned int swapped = first_corner;
            first_corner = second_corner;
            second_corner = swapped;
        }
        part.indices[triangle * kZoneBatchCornersPerTriangle] =
            static_cast<std::uint16_t>(part.first + first_corner);
        part.indices[triangle * kZoneBatchCornersPerTriangle + 1] =
            static_cast<std::uint16_t>(part.first + second_corner);
        part.indices[triangle * kZoneBatchCornersPerTriangle + 2] =
            static_cast<std::uint16_t>(part.first + third_corner);
    }
}
// A new copy of the geometry: its indices, a place in the open chunk of its kind and a record (a free one or a new
// one), linked as the geometry's last copy; null, with nothing taken, when memory or a buffer was refused.
ZoneBatchPart* zone_batch_new_copy(ZoneBatchGeometry& geometry, int kind, unsigned int vertex_count) {
    const unsigned int index_count = geometry.type == D3DPT_TRIANGLELIST
        ? vertex_count
        : geometry.count * kZoneBatchCornersPerTriangle;
    std::uint16_t* indices = static_cast<std::uint16_t*>(std::malloc(index_count * sizeof(std::uint16_t)));
    if (!indices) {
        return nullptr;
    }
    const int chunk_index = zone_batch_chunk_for(kind, vertex_count);
    int part_index = zone_batch_free_parts_;
    if (chunk_index >= 0 && part_index < 0 && zone_batch_parts_.push()) {
        part_index = zone_batch_count(zone_batch_parts_) - 1;
    } else if (chunk_index >= 0 && part_index >= 0) {
        zone_batch_free_parts_ = zone_batch_parts_[part_index].next;
    }
    if (chunk_index < 0 || part_index < 0) {
        std::free(indices);
        return nullptr;
    }
    ZoneBatchChunk& chunk = zone_batch_chunks_[chunk_index];
    ZoneBatchPart& part = zone_batch_parts_[part_index];
    part.next = -1;
    part.chunk = chunk_index;
    part.slot = chunk.slots++;
    part.first = chunk.used;
    part.vertex_count = vertex_count;
    part.indices = indices;
    part.index_count = index_count;
    chunk.used += vertex_count;
    ++chunk.live_copies;
    zone_batch_frame_counts_[kZoneBatchCountVerticesStored] += vertex_count;
    zone_batch_triangle_indices(part, geometry.type, geometry.count);
    if (geometry.last[kind] >= 0) {
        zone_batch_parts_[geometry.last[kind]].next = part_index;
    } else {
        geometry.first[kind] = part_index;
    }
    geometry.last[kind] = part_index;
    ++zone_batch_frame_counts_[kZoneBatchCountPartsCaptured];
    return &part;
}
// Copies the client's vertices of a geometry into a chunk as a new copy (or again into an existing copy when given).
ZoneBatchPart* zone_batch_capture(ZoneBatchGeometry* geometry, int kind, ZoneBatchPart* existing_copy) {
    unsigned int count = geometry->count;
    unsigned int start = geometry->start;
    D3DPRIMITIVETYPE type = geometry->type;
    unsigned int vertex_count = type == D3DPT_TRIANGLELIST
        ? count * kZoneBatchCornersPerTriangle
        : count + kZoneBatchStripExtraVertices;
    if (
        vertex_count == 0
            || vertex_count > kZoneBatchMaxVertices
            || !vertex_buffer_lock_original_
            || !vertex_buffer_unlock_original_) {
        ++zone_batch_frame_counts_[kZoneBatchCountCaptureFailures];
        return nullptr;
    }
    ZoneBatchPart* part = existing_copy ? existing_copy : zone_batch_new_copy(*geometry, kind, vertex_count);
    if (!part) {
        ++zone_batch_frame_counts_[kZoneBatchCountCaptureFailures];
        return nullptr;
    }
    BYTE* source = nullptr;
    if (
        FAILED(
            reinterpret_cast<BufferLockFn>(vertex_buffer_lock_original_)(
                geometry->vertex_buffer,
                start * kZoneBatchClientVertexBytes,
                vertex_count * kZoneBatchClientVertexBytes,
                &source,
                D3DLOCK_READONLY))
            || !source) {
        ++zone_batch_frame_counts_[kZoneBatchCountCaptureFailures];
        part->stale = true;
        return nullptr;
    }
    bool copied = zone_batch_copy_rows(part->chunk, part->first, source, vertex_count, static_cast<float>(part->slot));
    reinterpret_cast<BufferUnlockFn>(vertex_buffer_unlock_original_)(geometry->vertex_buffer);
    if (!copied) {
        ++zone_batch_frame_counts_[kZoneBatchCountCaptureFailures];
        part->stale = true;
        return nullptr;
    }
    part->stale = false;
    return part;
}
// The copies that left: their indices freed and their records free. Where no run is open: no recorded draw uses them.
void zone_batch_free_dead_copies() {
    while (zone_batch_dead_parts_ >= 0) {
        ZoneBatchPart& part = zone_batch_parts_[zone_batch_dead_parts_];
        const int next = part.next;
        std::free(part.indices);
        part.indices = nullptr;
        part.next = zone_batch_free_parts_;
        zone_batch_free_parts_ = zone_batch_dead_parts_;
        zone_batch_dead_parts_ = next;
    }
}
// The run's end: the recorded draws dropped without drawing them; the run's arrays and tables emptied, their memory
// kept for the next run.
void zone_batch_discard_pending() {
    for (int group_index = 0; group_index < zone_batch_count(zone_batch_groups_); ++group_index) {
        const ZoneBatchGroup& group = zone_batch_groups_[group_index];
        for (int stage = 0; stage < kStateCacheStages; ++stage) {
            if (group.textures[stage]) {
                group.textures[stage]->Release();
            }
        }
        if (!group.blended) {
            zone_batch_group_hash_.erase(group.key);
        }
        zone_batch_key_hash_.erase(group.key_without_chunk);
    }
    zone_batch_groups_.clear();
    zone_batch_draws_.clear();
    zone_batch_states_.clear();
    zone_batch_draw_count_ = 0;
    zone_batch_last_group_ = -1;
    ++zone_batch_flush_id_;
    zone_batch_free_dead_copies();
}
// The pool given back whole: every geometry, every copy, every chunk and every buffer entry (the run is dropped first).
// The next copies start it again.
void zone_batch_pool_reset() {
    zone_batch_discard_pending();
    for (int part_index = 0; part_index < zone_batch_count(zone_batch_parts_); ++part_index) {
        std::free(zone_batch_parts_[part_index].indices);
    }
    zone_batch_parts_.release();
    zone_batch_free_parts_ = -1;
    zone_batch_geometries_.release();
    zone_batch_free_geometries_ = -1;
    zone_batch_buffers_.release();
    ++zone_batch_frame_counts_[kZoneBatchCountPoolResets];
    zone_batch_frame_counts_[kZoneBatchCountVerticesStored] = 0;
    for (int chunk_index = 0; chunk_index < zone_batch_count(zone_batch_chunks_); ++chunk_index) {
        if (zone_batch_chunks_[chunk_index].vertex_buffer) {
            zone_batch_chunks_[chunk_index].vertex_buffer->Release();
        }
    }
    zone_batch_chunks_.release();
    for (int kind = 0; kind < kZoneBatchKinds; ++kind) {
        zone_batch_open_chunk_[kind] = -1;
    }
}
// A copy leaves: onto the dead list, its vertices dead in its chunk.
void zone_batch_copy_leaves(int part_index) {
    ZoneBatchPart& part = zone_batch_parts_[part_index];
    ZoneBatchChunk& chunk = zone_batch_chunks_[part.chunk];
    chunk.dead += part.vertex_count;
    --chunk.live_copies;
    zone_batch_frame_counts_[kZoneBatchCountVerticesStored] -= part.vertex_count;
    ++zone_batch_frame_counts_[kZoneBatchCountPartsDropped];
    part.next = zone_batch_dead_parts_;
    zone_batch_dead_parts_ = part_index;
}
// A geometry's copies leave.
void zone_batch_drop_copies(ZoneBatchGeometry& geometry) {
    for (int kind = 0; kind < kZoneBatchKinds; ++kind) {
        for (int part_index = geometry.first[kind]; part_index >= 0;) {
            const int next = zone_batch_parts_[part_index].next;
            zone_batch_copy_leaves(part_index);
            part_index = next;
        }
        geometry.first[kind] = geometry.last[kind] = -1;
    }
}
// One buffer's geometries, from the first: they leave, their places to the free list and their copies to the dead
// list.
void zone_batch_drop_geometries(int first) {
    for (int index = first; index >= 0;) {
        ZoneBatchGeometry& geometry = zone_batch_geometries_[index];
        const int next_of_buffer = geometry.next_of_buffer;
        zone_batch_drop_copies(geometry);
        geometry.next_of_buffer = zone_batch_free_geometries_;
        zone_batch_free_geometries_ = index;
        index = next_of_buffer;
    }
}
// On the drawing thread: the buffer's entry erased and its geometries dropped.
void zone_batch_forget_buffer(void* buffer) {
    const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(buffer);
    const int* first = zone_batch_buffers_.find(key);
    if (!first) {
        return;
    }
    const int first_geometry = *first;
    zone_batch_buffers_.erase(key);
    zone_batch_drop_geometries(first_geometry);
}
// ---- buffers named on other threads ----------------------------------------------------------------------------
// A vertex buffer's Release, creation and Unlock reach the batcher on whatever thread the client calls them on, and
// which threads those are is not established from the client's code; a vertex shader's deletion comes on the worker
// thread of start-up state 5 as well (h_DeleteVertexShader). The pool's tables and the handles' records are the
// drawing thread's: their entries move at every insert and erase. A buffer or a handle named on another thread (or
// before the first Present, when no thread is known to draw: on_render_thread) is handed over: kept in a list under
// the batcher's own lock and taken by the drawing thread at its next zone draw, before the draw's program is looked
// up, and at the frame's end, where a buffer's geometries leave (a write is taken as a death: the copies are made
// again at their next draw) and a handle's record goes.
volatile LONG zone_batch_handover_lock_ = 0;
volatile LONG zone_batch_handover_waiting_ = 0;  // 1 while names wait in the list
// what another thread named: a buffer made, freed or written, or (no buffer) a deleted shader's handle
struct ZoneBatchHandedOver {
    void* buffer;
    DWORD handle;
};
GrowingArray<ZoneBatchHandedOver> zone_batch_handed_over_;
// a name could not be kept for want of memory: every geometry leaves, and every handle's record (each handle is
// matched again at its next draw)
bool zone_batch_handover_lost_ = false;
bool zone_batch_handover_closed_ = false;  // the unload gave the list back: a name given after it is not kept
// the list's lock, taken and given back: held for a few instructions on either side
void zone_batch_handover_lock() {
    while (InterlockedCompareExchange(&zone_batch_handover_lock_, 1, 0) != 0) {
        Sleep(0);
    }
}
void zone_batch_handover_unlock() {
    InterlockedExchange(&zone_batch_handover_lock_, 0);
}
// another thread: the buffer, or a deleted shader's handle, into the list
void zone_batch_hand_over(void* buffer, DWORD handle) {
    // a debug build counts it
    LAGB_DEBUG_ONLY(InterlockedIncrement(&zone_batch_handed_over_count));
    zone_batch_handover_lock();
    if (!zone_batch_handover_closed_) {
        ZoneBatchHandedOver* kept = zone_batch_handed_over_.push();
        if (kept) {
            kept->buffer = buffer;
            kept->handle = handle;
        } else {
            zone_batch_handover_lost_ = true;
        }
        InterlockedExchange(&zone_batch_handover_waiting_, 1);
    }
    zone_batch_handover_unlock();
}
// The drawing thread: every buffer and handle handed over forgotten (all of them when one was lost). Kept out of
// h_DrawPrimitive, where its caller is inlined.
__attribute__((noinline)) void zone_batch_take_handed_over() {
    zone_batch_handover_lock();
    for (int index = 0; index < zone_batch_count(zone_batch_handed_over_); ++index) {
        const ZoneBatchHandedOver& named = zone_batch_handed_over_[index];
        if (named.buffer) {
            zone_batch_forget_buffer(named.buffer);
        } else {
            zone_batch_forget_handle(named.handle);
        }
    }
    zone_batch_handed_over_.clear();
    if (zone_batch_handover_lost_) {
        zone_batch_buffers_.walk([](std::uintptr_t, int& first) { zone_batch_drop_geometries(first); });
        zone_batch_buffers_.release();
        zone_batch_handle_count_ = 0;
        zone_batch_programs_ = 0;
        zone_batch_handover_lost_ = false;
    }
    InterlockedExchange(&zone_batch_handover_waiting_, 0);
    zone_batch_handover_unlock();
}
// The client freed a buffer, or made one at a freed one's address: the buffer's geometries leave (now on the drawing
// thread, at its next zone draw from another).
void zone_batch_buffer_gone(void* buffer) {
    if (!on_render_thread()) {
        zone_batch_hand_over(buffer, 0);
        return;
    }
    zone_batch_forget_buffer(buffer);
}
// a vertex shader deleted: its handle's record goes (now on the drawing thread, at its next zone draw from another)
void zone_batch_handle_forget(DWORD handle) {
    if (!on_render_thread()) {
        zone_batch_hand_over(nullptr, handle);
        return;
    }
    zone_batch_forget_handle(handle);
}
// the client wrote the buffer: copy again before the next draw (from another thread: the copies leave, as at a death)
void zone_batch_buffer_dirty(void* buffer) {
    if (!on_render_thread()) {
        zone_batch_hand_over(buffer, 0);
        return;
    }
    const int* first = zone_batch_buffers_.find(reinterpret_cast<std::uintptr_t>(buffer));
    for (int index = first ? *first : -1; index >= 0; index = zone_batch_geometries_[index].next_of_buffer) {
        for (int kind = 0; kind < kZoneBatchKinds; ++kind) {
            for (
                int part_index = zone_batch_geometries_[index].first[kind];
                part_index >= 0;
                part_index = zone_batch_parts_[part_index].next) {
                zone_batch_parts_[part_index].stale = true;
            }
        }
    }
}
// Everything the batcher made given back: the pool, the index ring, the batching shaders, the handles' records and the
// run's arrays (no run is open); the next draw it takes starts from nothing, as after the load.
void zone_batch_give_back() {
    zone_batch_pool_reset();
    if (zone_batch_index_ring_) {
        zone_batch_index_ring_->Release();
        zone_batch_index_ring_ = nullptr;
        zone_batch_index_ring_capacity_ = 0;
    }
    zone_batch_index_ring_fresh_ = false;
    for (int variant = 0; variant < kZoneVsN; ++variant) {
        if (zone_batch_shader_[variant] && device_) {
            device_->DeleteVertexShader(zone_batch_shader_[variant]);
        }
        zone_batch_shader_[variant] = 0;
        zone_batch_shader_failed_[variant] = false;
    }
    zone_batch_handle_count_ = 0;
    zone_batch_programs_ = 0;
    zone_batch_handles_.release();
    zone_batch_draws_.release();
    zone_batch_groups_.release();
    zone_batch_states_.release();
    zone_batch_group_hash_.release();
    zone_batch_key_hash_.release();
}
// The unload: everything the batcher made given back, and the list of names other threads hand over closed.
void zone_batch_release_all() {
    zone_batch_give_back();
    // the list closed and given back under its lock: the render thread's teardown does not wait for the threads still
    // in a buffer or shader hook, and one of those may be handing a name over now
    zone_batch_handover_lock();
    zone_batch_handed_over_.release();
    zone_batch_handover_closed_ = true;
    zone_batch_handover_lost_ = false;
    InterlockedExchange(&zone_batch_handover_waiting_, 0);
    zone_batch_handover_unlock();
}
// before Reset: default-pool objects go (the index ring); the managed chunks survive
void zone_batch_device_lost() {
    zone_batch_discard_pending();
    if (zone_batch_index_ring_) {
        zone_batch_index_ring_->Release();
        zone_batch_index_ring_ = nullptr;
        zone_batch_index_ring_capacity_ = 0;
    }
    zone_batch_index_ring_fresh_ = false;
}
// A zone draw: recorded for the frame's groups. Returns 1 when the client's draw is replaced, 0 when not taken, and in
// a debug build 2 as well: recorded and left to the client too (`zonebatch validate on`).
int zone_batch_record(
    IDirect3DDevice8* device, D3DPRIMITIVETYPE primitive_type, UINT start_vertex, UINT primitive_count);
// h_DrawPrimitive's call: zone_batch_record, and in a debug build the time it took
int zone_batch_try(IDirect3DDevice8* device, D3DPRIMITIVETYPE primitive_type, UINT start_vertex, UINT primitive_count) {
    LAGB_DEBUG_ONLY(const unsigned long long record_start = time_stamp_counter());
    int result = zone_batch_record(device, primitive_type, start_vertex, primitive_count);
    LAGB_DEBUG_ONLY(const unsigned long long record_cycles = time_stamp_counter() - record_start);
    LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuZoneRecord] += record_cycles);
    return result;
}
int zone_batch_record(
    IDirect3DDevice8* device, D3DPRIMITIVETYPE primitive_type, UINT start_vertex, UINT primitive_count) {
    ++zone_batch_frame_counts_[kZoneBatchCountDrawsSeen];
    // a debug build's single-draw validation (`zonebatch mode 8`) records one zone draw a frame
    LAGB_DEBUG_ONLY(if (debug_zone_single_draw_leaves_out()) { return kZoneDrawNotTaken; });
    if (
        !cache_.vertex_shader_known
            || !(cache_.vertex_shader & kZoneBatchProgramHandleBit)
            || !cache_.stream_known[0]
            || !cache_.stream_buffers[0]) {
        ++zone_batch_frame_counts_[kZoneBatchCountNotRecognised];
        ++zone_batch_frame_unrecognised_[kZoneBatchUnrecognisedNoProgram];
        return kZoneDrawNotTaken;
    }
    if (cache_.stream_strides[0] != kZoneBatchClientVertexBytes) {
        ++zone_batch_frame_counts_[kZoneBatchCountNotRecognised];
        ++zone_batch_frame_unrecognised_[kZoneBatchUnrecognisedStride];
        return kZoneDrawNotTaken;
    }
    if (primitive_type != D3DPT_TRIANGLELIST && primitive_type != D3DPT_TRIANGLESTRIP) {
        ++zone_batch_frame_counts_[kZoneBatchCountNotRecognised];
        ++zone_batch_frame_unrecognised_[kZoneBatchUnrecognisedPrimitive];
        return kZoneDrawNotTaken;
    }
    // what other threads named, first: no deleted shader's record and no dead buffer's geometry may be found
    if (zone_batch_handover_waiting_) {
        zone_batch_take_handed_over();
    }
    int variant = zone_batch_variant(device, cache_.vertex_shader);
    if (variant < 0) {
        ++zone_batch_frame_counts_[kZoneBatchCountNotRecognised];
        ++zone_batch_frame_unrecognised_[kZoneBatchUnrecognisedProgram];
        return kZoneDrawNotTaken;
    }
    bool blended = cache_.render_state_known[D3DRS_ALPHABLENDENABLE]
        && cache_.render_states[D3DRS_ALPHABLENDENABLE] != 0;
    // a debug build's diagnosis (`zonebatch mode 4`) leaves the blended zone draws to the client, counted as not
    // recognised
    LAGB_DEBUG_ONLY(if (blended && debug_zone_blended_left_out()) { return kZoneDrawNotTaken; });
    // a run holds one viewport
    if (zone_batch_draw_count_ && zone_batch_viewport_generation_ != zone_batch_run_viewport_generation_) {
        zone_batch_flush(device, kZoneBatchFlushOrderKept);
    }
    int kind = variant == 0 ? kZoneBatchKindNoPointLights : kZoneBatchKindPointLights;
    DWORD pixel_shader = zone_batch_pixel_shader_;
    const float* pixel_constants = zone_batch_pixel_constants_;
    // the group key: what the draws of a group share, hashed. Its first words:
    constexpr unsigned int kKeyHeaderWords = 7;
    unsigned int header[kKeyHeaderWords] = {
        static_cast<unsigned int>(variant),
        static_cast<unsigned int>(blended),
        pixel_shader,
        zone_batch_render_state_sum_,
        zone_batch_stage_state_sum_,
        zone_batch_texture_sum_,
        0u
    };
    // a debug build's diagnosis (`zonebatch mode 1`) numbers the draw in the last word: a group of its own for each
    LAGB_DEBUG_ONLY(header[kKeyHeaderWords - 1] = debug_zone_own_group_word());
    unsigned int key = zone_batch_hash_words(header, kKeyHeaderWords);
    key = zone_batch_hash_words(
        lagb_vsc + kZoneBatchKeyConstantsFirst * kFloatsPerConstant,
        kZoneBatchKeyConstantsFirstCount * kFloatsPerConstant,
        key);
    key = zone_batch_hash_words(
        lagb_vsc + kZoneBatchKeyConstantsSecond * kFloatsPerConstant,
        kZoneBatchKeyConstantsSecondCount * kFloatsPerConstant,
        key);
    key = zone_batch_hash_words(pixel_constants, kKeptPixelConstants * kFloatsPerConstant, key);
    if (key == 0) {
        key = 1;
    }
    unsigned int key_without_chunk = key;
    ZoneBatchGeometry* geometry = zone_batch_geometry(
        cache_.stream_buffers[0], start_vertex, primitive_count, primitive_type);
    if (!geometry) {
        return kZoneDrawNotTaken;
    }
    if (geometry->flush_id != zone_batch_flush_id_) {
        geometry->flush_id = zone_batch_flush_id_;
        geometry->cursor[kZoneBatchKindNoPointLights] = geometry->first[kZoneBatchKindNoPointLights];
        geometry->cursor[kZoneBatchKindPointLights] = geometry->first[kZoneBatchKindPointLights];
    }
    ZoneBatchPart* part = nullptr;
    // the next unused copy this flush
    if (geometry->cursor[kind] >= 0) {
        part = &zone_batch_parts_[geometry->cursor[kind]];
        geometry->cursor[kind] = part->next;
    }
    if (!part) {
        part = zone_batch_capture(geometry, kind, nullptr);
        if (!part) {
            return kZoneDrawNotTaken;
        }
    } else if (part->stale) {
        if (!zone_batch_capture(geometry, kind, part)) {
            return kZoneDrawNotTaken;
        }
        ++zone_batch_frame_counts_[kZoneBatchCountPartsRecaptured];
    }
    if (zone_batch_draw_count_ == 0) {
        zone_batch_run_viewport_generation_ = zone_batch_viewport_generation_;
        // a debug build's validation (`zonebatch validate on`) starts the run on a cleared frame
        LAGB_DEBUG_ONLY(debug_zone_validate_run_begin(device));
    }
    key = zone_batch_hash_words(&part->chunk, 1, key);
    if (key == 0) {
        key = 1;
    }
    int group_index = -1;
    if (blended) {
        if (
            zone_batch_last_group_ >= 0
                && zone_batch_groups_[zone_batch_last_group_].blended
                && zone_batch_groups_[zone_batch_last_group_].key == key) {
            group_index = zone_batch_last_group_;
        }
    } else {
        const int* found = zone_batch_group_hash_.find(key);
        if (found) {
            group_index = *found;
        }
    }
    if (group_index < 0) {
        // its state snapshot first, usually the previous group's; without memory for a new one the draw stays the
        // client's
        int state_index = -1;
        const int state_count = zone_batch_count(zone_batch_states_);
        for (
            int candidate = state_count - 1;
            candidate >= 0 && candidate >= state_count - kZoneBatchStatesSearched;
            --candidate) {
            if (
                zone_batch_states_[candidate].render_state_sum == zone_batch_render_state_sum_
                    && zone_batch_states_[candidate].stage_state_sum == zone_batch_stage_state_sum_) {
                state_index = candidate;
                break;
            }
        }
        if (state_index < 0) {
            ZoneBatchState* state = zone_batch_states_.push();
            if (!state) {
                return kZoneDrawNotTaken;
            }
            state->render_state_sum = zone_batch_render_state_sum_;
            state->stage_state_sum = zone_batch_stage_state_sum_;
            for (int render_state = 0; render_state < kStateCacheRenderStates; ++render_state) {
                state->render_states[render_state] = cache_.render_state_known[render_state]
                    ? cache_.render_states[render_state]
                    : kZoneBatchStateUnknown;
            }
            for (int stage = 0; stage < kStateCacheStages; ++stage) {
                for (int stage_state = 0; stage_state < kZoneBatchStageStates; ++stage_state) {
                    state->stage_states[stage][stage_state] = cache_.stage_state_known[stage][stage_state]
                        ? cache_.stage_states[stage][stage_state]
                        : kZoneBatchStateUnknown;
                }
            }
            state_index = state_count;
        }
        // without memory for the group the draw stays the client's, and a snapshot just made stays unused
        ZoneBatchGroup* group = zone_batch_groups_.push();
        if (!group) {
            return kZoneDrawNotTaken;
        }
        group_index = zone_batch_count(zone_batch_groups_) - 1;
        group->key = key;
        group->key_without_chunk = key_without_chunk;
        group->variant = variant;
        group->chunk = part->chunk;
        group->count = 0;
        group->first_draw = -1;
        group->last_draw = -1;
        group->state = state_index;
        group->next_drawn = -1;
        group->blended = blended;
        group->pixel_shader = pixel_shader;
        group->index_count = 0;
        group->first_index = 0;
        std::memcpy(group->shared_constants, lagb_vsc, sizeof(group->shared_constants));
        std::memcpy(group->pixel_constants, pixel_constants, sizeof(group->pixel_constants));
        for (int stage = 0; stage < kStateCacheStages; ++stage) {
            group->textures[stage] = cache_.texture_known[stage] ? cache_.textures[stage] : nullptr;
            if (group->textures[stage]) {
                group->textures[stage]->AddRef();
            }
        }
        // found by the run's later draws; without memory for its entry it is not, and they make groups of their own
        if (!blended) {
            int* entry = zone_batch_group_hash_.insert(key);
            if (entry) {
                *entry = group_index;
            }
        }
        // census: groups with one chunk
        int* seen = zone_batch_key_hash_.insert(key_without_chunk);
        if (seen && !*seen) {
            *seen = 1;
            ++zone_batch_frame_counts_[kZoneBatchCountKeysWithoutChunk];
        }
    }
    // without memory for the draw it stays the client's; a group just made stays empty until the run ends
    ZoneBatchDraw* draw = zone_batch_draws_.push();
    if (!draw) {
        return kZoneDrawNotTaken;
    }
    ZoneBatchGroup& group = zone_batch_groups_[group_index];
    ++group.count;
    group.index_count += part->index_count;
    draw->part = static_cast<int>(part - &zone_batch_parts_[0]);
    draw->next = -1;
    std::memcpy(draw->part_constants, lagb_vsc, kZoneBatchPartConstants * kFloatsPerConstant * sizeof(float));
    std::memcpy(
        draw->part_constants + kZoneBatchPartConstants * kFloatsPerConstant,
        lagb_vsc + kZoneBatchPointLightRegister * kFloatsPerConstant,
        kZoneBatchPointLightConstants * kFloatsPerConstant * sizeof(float));
    if (group.last_draw >= 0) {
        zone_batch_draws_[group.last_draw].next = zone_batch_draw_count_;
    } else {
        group.first_draw = zone_batch_draw_count_;
    }
    group.last_draw = zone_batch_draw_count_;
    ++zone_batch_draw_count_;
    zone_batch_last_group_ = group_index;
    ++zone_batch_frame_counts_[kZoneBatchCountDrawsBatched];
    // a debug build's validation leaves the draw to the client as well: the run is drawn both ways and compared
    LAGB_DEBUG_ONLY(if (debug_zone_validate_passes_draw()) { return kZoneDrawRecordedAndLeft; });
    return kZoneDrawReplaced;
}
// The group's state, applied by difference from what the device holds, over the entries that changed this frame.
void zone_batch_apply_state(
    IDirect3DDevice8* device,
    const ZoneBatchGroup& group,
    DWORD* render_states_now,
    DWORD (*stage_states_now)[kZoneBatchStageStates],
    IDirect3DBaseTexture8** textures_now) {
    // a debug build's diagnosis (`zonebatch mode 16`) applies every entry, not just those that changed this frame
    LAGB_DEBUG_ONLY(
        if (debug_zone_apply_every_state(device, &group, render_states_now, stage_states_now, textures_now)) {
            return;
        });
    const ZoneBatchState& state = zone_batch_states_[group.state];
    for (int touched = 0; touched < zone_batch_render_state_touch_count_; ++touched) {
        int state_index = zone_batch_render_state_touch_list_[touched];
        if (
            state.render_states[state_index] != kZoneBatchStateUnknown
                && state.render_states[state_index] != render_states_now[state_index]) {
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
                device, static_cast<D3DRENDERSTATETYPE>(state_index), state.render_states[state_index]);
            render_states_now[state_index] = state.render_states[state_index];
            zone_batch_render_states_set_[state_index] = 1;
        }
    }
    // the stage states' list holds stage * kStateCacheStageStates + state; a snapshot keeps the first
    // kZoneBatchStageStates of a stage
    for (int touched = 0; touched < zone_batch_stage_state_touch_count_; ++touched) {
        int stage = zone_batch_stage_state_touch_list_[touched] / kStateCacheStageStates;
        int state_index = zone_batch_stage_state_touch_list_[touched] % kStateCacheStageStates;
        if (state_index >= kZoneBatchStageStates) {
            continue;
        }
        if (
            state.stage_states[stage][state_index] != kZoneBatchStateUnknown
                && state.stage_states[stage][state_index] != stage_states_now[stage][state_index]) {
            LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
                device,
                stage,
                static_cast<D3DTEXTURESTAGESTATETYPE>(state_index),
                state.stage_states[stage][state_index]);
            stage_states_now[stage][state_index] = state.stage_states[stage][state_index];
            zone_batch_stage_states_set_[stage][state_index] = 1;
        }
    }
    for (int stage = 0; stage < kStateCacheStages; ++stage) {
        if (zone_batch_texture_touched_[stage] && group.textures[stage] != textures_now[stage]) {
            LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(device, stage, group.textures[stage]);
            textures_now[stage] = group.textures[stage];
            zone_batch_textures_set_[stage] = 1;
        }
    }
}
static float zone_batch_slot_table_[kZoneBatchSlotTableRegisters * kFloatsPerConstant];
// a texture the cache does not know, as an address no texture has: it differs from every group's
const std::uintptr_t kZoneBatchTextureUnknownAddress = 1;
// The client's state as the cache knows it, for the flush's state changes by difference (kZoneBatchDeviceStateUnknown
// and the texture above where it is not known).
void zone_batch_device_state_now(
    DWORD* render_states_now,
    DWORD (*stage_states_now)[kZoneBatchStageStates],
    IDirect3DBaseTexture8** textures_now) {
    for (int render_state = 0; render_state < kStateCacheRenderStates; ++render_state) {
        render_states_now[render_state] = cache_.render_state_known[render_state]
            ? cache_.render_states[render_state]
            : kZoneBatchDeviceStateUnknown;
    }
    for (int stage = 0; stage < kStateCacheStages; ++stage) {
        for (int stage_state = 0; stage_state < kZoneBatchStageStates; ++stage_state) {
            stage_states_now[stage][stage_state] = cache_.stage_state_known[stage][stage_state]
                ? cache_.stage_states[stage][stage_state]
                : kZoneBatchDeviceStateUnknown;
        }
    }
    for (int stage = 0; stage < kStateCacheStages; ++stage) {
        textures_now[stage] = cache_.texture_known[stage]
            ? cache_.textures[stage]
            : reinterpret_cast<IDirect3DBaseTexture8*>(kZoneBatchTextureUnknownAddress);
    }
}
// False when the count of the run's draws is not the count their array holds: nothing is drawn.
bool zone_batch_tables_sound() {
    if (zone_batch_draw_count_ != zone_batch_count(zone_batch_draws_)) {
        return false;
    }
    return true;
}
// The order the groups are drawn in, linked through next_drawn: the opaque ones by chunk (fewest stream and constant
// changes), then the blended ones in their order. The first group's index; -1 when there is none.
int zone_batch_draw_order() {
    int first = -1;
    int* link = &first;
    const int group_count = zone_batch_count(zone_batch_groups_);
    for (int chunk = 0; chunk < zone_batch_count(zone_batch_chunks_); ++chunk) {
        for (int group = 0; group < group_count; ++group) {
            if (!zone_batch_groups_[group].blended && zone_batch_groups_[group].chunk == chunk) {
                *link = group;
                link = &zone_batch_groups_[group].next_drawn;
            }
        }
    }
    for (int group = 0; group < group_count; ++group) {
        if (zone_batch_groups_[group].blended) {
            *link = group;
            link = &zone_batch_groups_[group].next_drawn;
        }
    }
    *link = -1;
    return first;
}
// The batching vertex shader of zone program `program`, made at its first use; false when it failed (its groups are
// not drawn).
bool zone_batch_program_shader(IDirect3DDevice8* device, int program) {
    if (!zone_batch_shader_[program]) {
        if (zone_batch_shader_failed_[program]) {
            return false;
        }
        DWORD handle = 0;
        if (
            FAILED(
                LAGB_ORIGINAL(
                    CreateVertexShaderFn, kDeviceSlotCreateVertexShader
                )(device, kZoneDecl, kZoneVs[program], &handle, 0))
                || !handle) {
            zone_batch_shader_failed_[program] = true;
            ++zone_batch_frame_counts_[kZoneBatchCountShaderFailures];
            engine_failure(kFailureGraphics, "zone shader");
            return false;
        }
        zone_batch_shader_[program] = handle;
    }
    return true;
}
// the group's pixel shader, pixel shader constants and vertex shader bound where they differ from the last group's
void zone_batch_group_bindings(
    IDirect3DDevice8* device, const ZoneBatchGroup& group, int program, DWORD& pixel_shader_now, int& program_now) {
    if (group.pixel_shader != pixel_shader_now) {
        LAGB_ORIGINAL(TokenFn, kDeviceSlotSetPixelShader)(device, group.pixel_shader);
        pixel_shader_now = group.pixel_shader;
    }
    if (std::memcmp(group.pixel_constants, zone_batch_pixel_constants_now_, sizeof(group.pixel_constants)) != 0) {
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetPixelShaderConstant)(
            device, 0, group.pixel_constants, kKeptPixelConstants);
        std::memcpy(zone_batch_pixel_constants_now_, group.pixel_constants, sizeof(group.pixel_constants));
    }
    if (program_now != program) {
        LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(device, zone_batch_shader_[program]);
        program_now = program;
    }
}
// The lowest and highest slot the group's draws use; false when a list or a part is out of its range.
bool zone_batch_slot_range(const ZoneBatchGroup& group, int kind, int& lowest_slot, int& highest_slot) {
    int draws_visited = 0;  // more than the run's draws: a link of the list was overwritten
    for (int draw_index = group.first_draw; draw_index >= 0; draw_index = zone_batch_draws_[draw_index].next) {
        if (draw_index >= zone_batch_draw_count_ || ++draws_visited > zone_batch_draw_count_) {
            return false;
        }
        int part_index = zone_batch_draws_[draw_index].part;
        if (part_index < 0 || part_index >= zone_batch_count(zone_batch_parts_)) {
            return false;
        }
        int slot = zone_batch_parts_[part_index].slot;
        if (slot < 0 || slot >= kZoneBatchSlots[kind]) {
            return false;
        }
        if (slot < lowest_slot) {
            lowest_slot = slot;
        }
        if (slot > highest_slot) {
            highest_slot = slot;
        }
    }
    return true;
}
// the slot table over the group's slots: each draw's part constants at its slot, the gaps zero
void zone_batch_fill_slots(const ZoneBatchGroup& group, float* block, int lowest_slot, int slot_count, int stride) {
    std::memset(block, 0, static_cast<size_t>(slot_count) * stride * kBytesPerConstant);
    for (int draw_index = group.first_draw; draw_index >= 0; draw_index = zone_batch_draws_[draw_index].next) {
        int slot = zone_batch_parts_[zone_batch_draws_[draw_index].part].slot - lowest_slot;
        std::memcpy(
            block + slot * stride * kFloatsPerConstant,
            zone_batch_draws_[draw_index].part_constants,
            static_cast<size_t>(stride) * kBytesPerConstant);
    }
}
// the group's shared constants c0-c19, c19 the slot table's stride and base, uploaded when they differ from the last
void zone_batch_group_constants(
    IDirect3DDevice8* device, const ZoneBatchGroup& group, int stride, float* constants_now, bool& constants_known) {
    float constants[kZoneBatchGroupConstants * kFloatsPerConstant];
    std::memcpy(constants, group.shared_constants, sizeof(constants));
    constants[kZoneBatchSlotTableRegister * kFloatsPerConstant + 0] = static_cast<float>(stride);
    constants[kZoneBatchSlotTableRegister * kFloatsPerConstant + 1] = static_cast<float>(kZoneBatchConstantBase);
    constants[kZoneBatchSlotTableRegister * kFloatsPerConstant + 2] = 0;
    constants[kZoneBatchSlotTableRegister * kFloatsPerConstant + 3] = 0;
    if (!constants_known || std::memcmp(constants, constants_now, sizeof(constants)) != 0) {
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(
            device, 0, constants, kZoneBatchGroupConstants);
        std::memcpy(constants_now, constants, sizeof(constants));
        constants_known = true;
    }
}
// The run's groups drawn in their order, one indexed draw each: the group's state by difference, its shaders and
// shared constants where they differ from the last group's, its draws' constants into the slot table. Nothing more is
// drawn once a table, a list or a group is found out of its range. `count_stats`: the groups and indices drawn are
// counted for the Lua interface.
void zone_batch_draw_groups(IDirect3DDevice8* device, bool count_stats) {
    // what the device holds: the client's state, as cached
    DWORD render_states_now[kStateCacheRenderStates];
    DWORD stage_states_now[kStateCacheStages][kZoneBatchStageStates];
    IDirect3DBaseTexture8* textures_now[kStateCacheStages];
    zone_batch_device_state_now(render_states_now, stage_states_now, textures_now);
    DWORD pixel_shader_now = kZoneBatchStateUnknown;
    int program_now = -1;
    int chunk_now = -1;
    static float constants_now[kZoneBatchGroupConstants * kFloatsPerConstant];
    bool constants_known = false;
    LAGB_ORIGINAL(SetIndicesFn, kDeviceSlotSetIndices)(device, zone_batch_index_ring_, 0);
    float* block = zone_batch_slot_table_;
    if (!zone_batch_tables_sound()) {
        return;
    }
    const int group_count = zone_batch_count(zone_batch_groups_);
    int groups_visited = 0;  // more than the groups: a link of the order was overwritten
    for (
        int group_index = zone_batch_draw_order();
        group_index >= 0;
        group_index = zone_batch_groups_[group_index].next_drawn) {
        if (group_index >= group_count || ++groups_visited > group_count) {
            return;
        }
        ZoneBatchGroup& group = zone_batch_groups_[group_index];
        if (!group.index_count) {
            continue;
        }
        if (
            group.chunk < 0
                || group.chunk >= zone_batch_count(zone_batch_chunks_)
                || !zone_batch_chunks_[group.chunk].vertex_buffer
                || group.state < 0
                || group.state >= zone_batch_count(zone_batch_states_)
                || group.variant < 0
                || group.variant >= kZoneVsN) {
            return;
        }
        int program = group.variant;
        int kind = program == 0 ? kZoneBatchKindNoPointLights : kZoneBatchKindPointLights;
        int stride = kZoneBatchStride[kind];
        if (!zone_batch_program_shader(device, program)) {
            continue;
        }
        zone_batch_apply_state(device, group, render_states_now, stage_states_now, textures_now);
        zone_batch_group_bindings(device, group, program, pixel_shader_now, program_now);
        // the parts' constants into the slot table, over the slots this group uses
        constexpr int kAboveEverySlot = 1 << 30;
        int lowest_slot = kAboveEverySlot;
        int highest_slot = -1;
        if (!zone_batch_slot_range(group, kind, lowest_slot, highest_slot)) {
            return;
        }
        if (highest_slot < 0) {
            continue;
        }
        int slot_count = highest_slot - lowest_slot + 1;
        zone_batch_fill_slots(group, block, lowest_slot, slot_count, stride);
        zone_batch_group_constants(device, group, stride, constants_now, constants_known);
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(
            device, kZoneBatchConstantBase + lowest_slot * stride, block, static_cast<DWORD>(slot_count * stride));
        if (chunk_now != group.chunk) {
            LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(
                device, 0, zone_batch_chunks_[group.chunk].vertex_buffer, kZoneVertexStride);
            chunk_now = group.chunk;
        }
        LAGB_ORIGINAL(DrawIndexedPrimitiveFn, kDeviceSlotDrawIndexedPrimitive)(
            device,
            D3DPT_TRIANGLELIST,
            0,
            zone_batch_chunks_[group.chunk].used,
            group.first_index,
            group.index_count / kZoneBatchCornersPerTriangle);
        if (count_stats) {
            ++zone_batch_frame_counts_[kZoneBatchCountGroupsIssued];
            zone_batch_frame_counts_[kZoneBatchCountIndicesIssued] += group.index_count;
        }
    }
}
// the index ring's first size, in indices (128 KB); it doubles from there whenever a run needs more
constexpr unsigned int kZoneBatchIndexRingFirstIndices = 1u << 16;
// The index ring made, holding at least `indices`, and marked as our own; false when the device refused it.
bool zone_batch_index_buffer_ready(IDirect3DDevice8* device, unsigned int indices) {
    // our own buffer: the lock hook must not mirror it (a copy of the whole ring a frame)
    if (!zone_batch_index_ring_ || zone_batch_index_ring_capacity_ < indices) {
        unsigned int ring_indices = zone_batch_index_ring_capacity_
            ? zone_batch_index_ring_capacity_
            : kZoneBatchIndexRingFirstIndices;
        while (ring_indices < indices) {
            ring_indices *= 2;
        }
        if (zone_batch_index_ring_) {
            zone_batch_index_ring_->Release();
            zone_batch_index_ring_ = nullptr;
        }
        if (
            FAILED(
                device->CreateIndexBuffer(
                    ring_indices * sizeof(std::uint16_t),
                    D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
                    D3DFMT_INDEX16,
                    D3DPOOL_DEFAULT,
                    &zone_batch_index_ring_))
                || !zone_batch_index_ring_) {
            zone_batch_index_ring_ = nullptr;
            return false;
        }
        zone_batch_index_ring_capacity_ = ring_indices;
        zone_batch_index_ring_at_ = 0;
        zone_batch_index_ring_fresh_ = false;
    }
    if (zone_batch_index_ring_) {
        Mirror* mirror = mirror_find(zone_batch_index_ring_, true, 0);
        if (mirror) {
            mirror->is_ring = true;
        }
    }
    return true;
}
// The groups' indices written into the locked ring at base, each group's first index noted; false when a list or a
// part is out of its range (the ring is unlocked).
bool zone_batch_copy_indices(BYTE* locked, unsigned int base, unsigned int total) {
    std::uint16_t* indices = reinterpret_cast<std::uint16_t*>(locked);
    unsigned int written = 0;
    for (int group_index = 0; group_index < zone_batch_count(zone_batch_groups_); ++group_index) {
        ZoneBatchGroup& group = zone_batch_groups_[group_index];
        group.first_index = base + written;
        int draws_visited = 0;  // more than the run's draws: a link of the list was overwritten
        for (int draw_index = group.first_draw; draw_index >= 0; draw_index = zone_batch_draws_[draw_index].next) {
            if (draw_index >= zone_batch_draw_count_ || ++draws_visited > zone_batch_draw_count_) {
                zone_batch_index_ring_->Unlock();
                return false;
            }
            int part_index = zone_batch_draws_[draw_index].part;
            if (
                part_index < 0
                    || part_index >= zone_batch_count(zone_batch_parts_)
                    || !zone_batch_parts_[part_index].indices
                    || written + zone_batch_parts_[part_index].index_count > total) {
                zone_batch_index_ring_->Unlock();
                return false;
            }
            const ZoneBatchPart& part = zone_batch_parts_[part_index];
            std::memcpy(indices + written, part.indices, part.index_count * sizeof(std::uint16_t));
            written += part.index_count;
        }
    }
    return true;
}
// The run's indices into the index ring, after those of the frame's earlier runs while they fit (the ring is discarded
// at a frame's first run and when they do not); false when there are none, the ring could not be had or locked, or a
// list or a part was found out of its range.
bool zone_batch_fill_indices(IDirect3DDevice8* device) {
    unsigned int total = 0;
    for (int group_index = 0; group_index < zone_batch_count(zone_batch_groups_); ++group_index) {
        total += zone_batch_groups_[group_index].index_count;
    }
    if (!total) {
        return false;
    }
    if (!zone_batch_index_buffer_ready(device, total)) {
        return false;
    }
    DWORD flags;
    unsigned int base;
    if (!zone_batch_index_ring_fresh_ || zone_batch_index_ring_at_ + total > zone_batch_index_ring_capacity_) {
        flags = D3DLOCK_DISCARD;
        base = 0;
    } else {
        flags = D3DLOCK_NOOVERWRITE;
        base = zone_batch_index_ring_at_;
    }
    BYTE* locked = nullptr;
    if (
        FAILED(
            zone_batch_index_ring_->Lock(base * sizeof(std::uint16_t), total * sizeof(std::uint16_t), &locked, flags))
            || !locked) {
        return false;
    }
    if (!zone_batch_copy_indices(locked, base, total)) {
        return false;
    }
    zone_batch_index_ring_->Unlock();
    zone_batch_index_ring_at_ = base + total;
    zone_batch_index_ring_fresh_ = true;
    return true;
}
// The run's groups drawn onto the frame. A debug build's validation (`zonebatch validate on`) may take them: it draws
// them itself, between its two copies of the frame.
void zone_batch_draw_run_groups(IDirect3DDevice8* device) {
    LAGB_DEBUG_ONLY(if (debug_zone_validate_draw(device)) { return; });
    zone_batch_draw_groups(device, true);
}
// back to the client's state: only what the groups changed (the render states, stage states and textures the
// flush set, where the cache knows the client's value; a texture the cache does not know is unbound)
void zone_batch_restore_states(IDirect3DDevice8* device) {
    for (int touched = 0; touched < zone_batch_render_state_touch_count_; ++touched) {
        int state_index = zone_batch_render_state_touch_list_[touched];
        if (zone_batch_render_states_set_[state_index] && cache_.render_state_known[state_index]) {
            LAGB_ORIGINAL(SetRenderStateFn, kDeviceSlotSetRenderState)(
                device, static_cast<D3DRENDERSTATETYPE>(state_index), cache_.render_states[state_index]);
        }
    }
    for (int touched = 0; touched < zone_batch_stage_state_touch_count_; ++touched) {
        int stage = zone_batch_stage_state_touch_list_[touched] / kStateCacheStageStates;
        int state_index = zone_batch_stage_state_touch_list_[touched] % kStateCacheStageStates;
        if (
            state_index < kZoneBatchStageStates
                && zone_batch_stage_states_set_[stage][state_index]
                && cache_.stage_state_known[stage][state_index]) {
            LAGB_ORIGINAL(SetTextureStageStateFn, kDeviceSlotSetTextureStageState)(
                device,
                stage,
                static_cast<D3DTEXTURESTAGESTATETYPE>(state_index),
                cache_.stage_states[stage][state_index]);
        }
    }
    for (int stage = 0; stage < kStateCacheStages; ++stage) {
        if (zone_batch_textures_set_[stage]) {
            LAGB_ORIGINAL(SetTextureFn, kDeviceSlotSetTexture)(
                device, stage, cache_.texture_known[stage] ? cache_.textures[stage] : nullptr);
        }
    }
}
// The open run goes onto the frame: its indices into the ring, its groups drawn, and everything the drawing changed on
// the device put back to the client's (stream, indices, shaders, constants, and the states and textures the groups
// set); the run is then empty. `why` is counted for the Lua interface.
void zone_batch_flush(IDirect3DDevice8* device, ZoneBatchFlushCause why) {
    if (!zone_batch_draw_count_) {
        return;
    }
    ++zone_batch_frame_flush_causes_[why];
    LAGB_DEBUG_ONLY(const unsigned long long flush_start = time_stamp_counter());
    // what the device holds now (the client's state), to put back afterwards
    IDirect3DVertexBuffer8* client_buffer = nullptr;
    UINT client_stride = 0;
    LAGB_ORIGINAL(GetStreamSourceFn, kDeviceSlotGetStreamSource)(device, 0, &client_buffer, &client_stride);
    IDirect3DIndexBuffer8* client_indices = nullptr;
    UINT client_index_base = 0;
    LAGB_ORIGINAL(GetIndicesFn, kDeviceSlotGetIndices)(device, &client_indices, &client_index_base);
    DWORD client_vertex_shader = 0;
    DWORD client_pixel_shader = zone_batch_pixel_shader_;
    LAGB_ORIGINAL(TokenOutFn, kDeviceSlotGetVertexShader)(device, &client_vertex_shader);
    std::memcpy(
        zone_batch_pixel_constants_before_, zone_batch_pixel_constants_, sizeof(zone_batch_pixel_constants_before_));
    std::memcpy(
        zone_batch_pixel_constants_now_, zone_batch_pixel_constants_before_, sizeof(zone_batch_pixel_constants_now_));
    std::memset(zone_batch_render_states_set_, 0, sizeof(zone_batch_render_states_set_));
    std::memset(zone_batch_stage_states_set_, 0, sizeof(zone_batch_stage_states_set_));
    std::memset(zone_batch_textures_set_, 0, sizeof(zone_batch_textures_set_));
    bool filled = zone_batch_fill_indices(device);
    if (filled) {
        zone_batch_draw_run_groups(device);
    }
    zone_batch_restore_states(device);
    // a debug build's diagnosis (`zonebatch mode 16`) set every state that differed, not only those of these lists: it
    // puts them all back
    LAGB_DEBUG_ONLY(debug_zone_restore_every_state(device));
    LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(device, client_vertex_shader);
    LAGB_ORIGINAL(TokenFn, kDeviceSlotSetPixelShader)(device, client_pixel_shader);
    if (
        std::memcmp(
            zone_batch_pixel_constants_now_, zone_batch_pixel_constants_before_, sizeof(zone_batch_pixel_constants_now_)
        ) != 0) {
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetPixelShaderConstant)(
            device, 0, zone_batch_pixel_constants_before_, kKeptPixelConstants);
    }
    LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(device, 0, lagb_vsc, kZoneBatchGroupConstants);
    LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(device, 0, client_buffer, client_stride);
    if (client_buffer) {
        client_buffer->Release();
    }
    LAGB_ORIGINAL(SetIndicesFn, kDeviceSlotSetIndices)(device, client_indices, client_index_base);
    if (client_indices) {
        client_indices->Release();
    }
    // the skinning path re-uploads its palette: the slot table overwrote c24 on
    skin_unbound_with_palette();
    zone_batch_discard_pending();
    ++zone_batch_frame_counts_[kZoneBatchCountFlushes];
    LAGB_DEBUG_ONLY(const unsigned long long flush_cycles = time_stamp_counter() - flush_start);
    LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuZoneFlush] += flush_cycles);
}
// A draw that can go before pending zone groups without changing the picture: opaque, depth-tested and depth-written.
bool zone_batch_may_change_places() {
    if (!cache_.render_state_known[D3DRS_ALPHABLENDENABLE] || cache_.render_states[D3DRS_ALPHABLENDENABLE]) {
        return false;
    }
    if (!cache_.render_state_known[D3DRS_ZENABLE] || !cache_.render_states[D3DRS_ZENABLE]) {
        return false;
    }
    if (!cache_.render_state_known[D3DRS_ZWRITEENABLE] || !cache_.render_states[D3DRS_ZWRITEENABLE]) {
        return false;
    }
    if (
        !cache_.render_state_known[D3DRS_ZFUNC]
            || (cache_.render_states[D3DRS_ZFUNC] != D3DCMP_LESS
                && cache_.render_states[D3DRS_ZFUNC] != D3DCMP_LESSEQUAL)) {
        return false;
    }
    return true;
}
// h_DrawPrimitive: a DrawPrimitive the batcher did not take while a run is open: the run goes onto the frame first
// unless the draw cannot cover it
void zone_batch_other_draw(IDirect3DDevice8* device) {
    if (zone_batch_draw_count_ && !zone_batch_may_change_places()) {
        zone_batch_flush(device, kZoneBatchFlushDrawNotSafe);
    }
}
// h_DrawIndexedPrimitive: an indexed draw while a run is open, the same; a debug build's validation compares the open
// run before any indexed draw lands on its frame
void zone_batch_indexed_draw(IDirect3DDevice8* device) {
    LAGB_DEBUG_ONLY(
        if (zone_batch_draw_count_ && debug_zone_run_validated()) {
            zone_batch_flush(device, kZoneBatchFlushIndexedDrawNotSafe);
        });
    if (zone_batch_draw_count_ && !zone_batch_may_change_places()) {
        zone_batch_flush(device, kZoneBatchFlushIndexedDrawNotSafe);
    }
}
// Inlined into h_SetViewport: with no run open it is one load.
__attribute__((always_inline)) inline void zone_batch_viewport(IDirect3DDevice8* device, const void* viewport) {
    if (
        zone_batch_draw_count_
            && viewport
            && (!viewport_now(device) || std::memcmp(&client_viewport_, viewport, sizeof(D3DVIEWPORT8)) != 0)) {
        zone_batch_flush(device, kZoneBatchFlushDeviceChange);
    }
}
// `zonebatch off` taken: zone_batch_frame_end gives everything back
bool zone_batch_give_back_asked_ = false;
// the chunks that hold a buffer
unsigned int zone_batch_chunks_held() {
    unsigned int held = 0;
    for (int chunk_index = 0; chunk_index < zone_batch_count(zone_batch_chunks_); ++chunk_index) {
        if (zone_batch_chunks_[chunk_index].vertex_buffer) {
            ++held;
        }
    }
    return held;
}
// whether a chunk goes because more than half of its vertices are dead (it goes too, when it has no live copy)
inline bool zone_batch_chunk_mostly_dead(const ZoneBatchChunk& chunk) {
    return chunk.dead * 2 > chunk.used;
}
// The geometry's live copies in a chunk that is mostly dead leave it (each is copied again at its next draw).
void zone_batch_geometry_evict(ZoneBatchGeometry& geometry) {
    for (int kind = 0; kind < kZoneBatchKinds; ++kind) {
        int* link = &geometry.first[kind];
        int kept_last = -1;
        for (int part_index = geometry.first[kind]; part_index >= 0;) {
            const int next = zone_batch_parts_[part_index].next;
            if (zone_batch_chunk_mostly_dead(zone_batch_chunks_[zone_batch_parts_[part_index].chunk])) {
                zone_batch_copy_leaves(part_index);
            } else {
                *link = part_index;
                link = &zone_batch_parts_[part_index].next;
                kept_last = part_index;
            }
            part_index = next;
        }
        *link = -1;
        geometry.last[kind] = kept_last;
    }
}
// A buffer's geometries, from its first: their copies in a mostly dead chunk leave.
void zone_batch_buffer_evict(std::uintptr_t, int& first) {
    for (int index = first; index >= 0; index = zone_batch_geometries_[index].next_of_buffer) {
        zone_batch_geometry_evict(zone_batch_geometries_[index]);
    }
}
// Every geometry's copies in a mostly dead chunk leave, when there is such a chunk with a live copy.
void zone_batch_evict_mostly_dead() {
    bool any = false;
    for (int chunk_index = 0; chunk_index < zone_batch_count(zone_batch_chunks_) && !any; ++chunk_index) {
        const ZoneBatchChunk& chunk = zone_batch_chunks_[chunk_index];
        any = chunk.vertex_buffer && chunk.live_copies && zone_batch_chunk_mostly_dead(chunk);
    }
    if (!any) {
        return;
    }
    zone_batch_buffers_.walk(zone_batch_buffer_evict);
    zone_batch_free_dead_copies();
    // a geometry's cursor may name a copy that left (one drawn, since the last run ended, by a draw not taken): every
    // cursor starts again at its geometry's first copy
    ++zone_batch_flush_id_;
}
// The chunks with no live copy given back; their records are free.
void zone_batch_release_empty_chunks() {
    for (int chunk_index = 0; chunk_index < zone_batch_count(zone_batch_chunks_); ++chunk_index) {
        ZoneBatchChunk& chunk = zone_batch_chunks_[chunk_index];
        if (chunk.vertex_buffer && !chunk.live_copies) {
            chunk.vertex_buffer->Release();
            chunk.vertex_buffer = nullptr;
            if (zone_batch_open_chunk_[chunk.kind] == chunk_index) {
                zone_batch_open_chunk_[chunk.kind] = -1;
            }
        }
    }
}
// One closed chunk whose buffer has room no copy fills made again at the size its copies fill; one a frame, so that
// no frame pays for more than one buffer and one copy of it.
void zone_batch_chunk_trim() {
    for (int chunk_index = 0; chunk_index < zone_batch_count(zone_batch_chunks_); ++chunk_index) {
        ZoneBatchChunk& chunk = zone_batch_chunks_[chunk_index];
        if (chunk.vertex_buffer && !chunk.open && chunk.capacity > chunk.used) {
            zone_batch_chunk_remake(chunk, chunk.used);
            return;
        }
    }
}
// The pool's upkeep at a frame's end, where no run is open: the copies that left are freed; with no live copy left the
// pool is given back whole (a zone change does that, as every buffer of the old zone dies); otherwise the chunks with
// no live copy go, and those more than half dead go with their live copies; and one closed chunk is trimmed.
void zone_batch_pool_upkeep() {
    zone_batch_free_dead_copies();
    if (!zone_batch_frame_counts_[kZoneBatchCountVerticesStored]) {
        if (
            zone_batch_count(zone_batch_parts_)
                || zone_batch_count(zone_batch_chunks_)
                || zone_batch_count(zone_batch_geometries_)) {
            zone_batch_pool_reset();
        }
        return;
    }
    zone_batch_evict_mostly_dead();
    zone_batch_release_empty_chunks();
    zone_batch_chunk_trim();
}
// `zonebatch on|off` as the Lua asked it (zone_batch_asked_), at the frame's end on the render thread: the state sums
// are rebuilt there, where that thread makes no state call, and a run still open is drawn by the flush at Present that
// follows, which does not ask the switch
void zone_batch_frame_request() {
    const LONG asked = InterlockedExchange(&zone_batch_asked_, kZoneBatchNotAsked);
    if (asked == kZoneBatchNotAsked) {
        return;
    }
    if (asked && !zone_batch_sums_kept()) {
        zone_batch_sums_rebuild();
    }
    // switched off: what it made is given back at this frame's end, after the flush at Present has drawn the run
    if (!asked && lagb_zonebatch) {
        zone_batch_give_back_asked_ = true;
    }
    lagb_zonebatch = asked ? 1 : 0;
}
// The frame's end (Present, no run open): the names other threads handed over taken; what the batcher made given back
// after `zonebatch off`, or the pool's upkeep; the frame's counts published for the Lua interface and those kept per
// frame set to 0; the programs seen counted again when a handle's record went; the lists of the states and textures
// the client touched this frame emptied.
void zone_batch_frame_end() {
    zone_batch_index_ring_fresh_ = false;
    if (zone_batch_handover_waiting_) {
        zone_batch_take_handed_over();
    }
    // no run is open here: the batcher switched off gives everything back; otherwise the pool lets go of what left
    if (zone_batch_give_back_asked_) {
        zone_batch_give_back_asked_ = false;
        zone_batch_give_back();
    } else {
        zone_batch_pool_upkeep();
    }
    zone_batch_frame_counts_[kZoneBatchCountChunksMade] = zone_batch_chunks_held();
    // a debug build reads what the chunks and the ring hold
    LAGB_DEBUG_ONLY(debug_zone_memory_frame_end());
    zone_batch_buffers_.grow_ahead();
    // a debug build's single-draw validation (`zonebatch mode 8`) moves on to the next draw, or to the one picked
    LAGB_DEBUG_ONLY(debug_zone_single_draw_frame_end());
    std::memcpy(lagb_zone_batch_counts, zone_batch_frame_counts_, sizeof(lagb_zone_batch_counts));
    for (
        int per_frame_count : {
            kZoneBatchCountDrawsSeen,
            kZoneBatchCountDrawsBatched,
            kZoneBatchCountGroupsIssued,
            kZoneBatchCountNotRecognised,
            kZoneBatchCountIndicesIssued,
            kZoneBatchCountFlushes,
            kZoneBatchCountKeysWithoutChunk,
            kZoneBatchCountPartsRecaptured
        }) {
        zone_batch_frame_counts_[per_frame_count] = 0;
    }
    std::memcpy(lagb_zone_batch_flush_causes, zone_batch_frame_flush_causes_, sizeof(lagb_zone_batch_flush_causes));
    std::memset(zone_batch_frame_flush_causes_, 0, sizeof(zone_batch_frame_flush_causes_));
    std::memcpy(lagb_zone_batch_unrecognised, zone_batch_frame_unrecognised_, sizeof(lagb_zone_batch_unrecognised));
    std::memset(zone_batch_frame_unrecognised_, 0, sizeof(zone_batch_frame_unrecognised_));
    if (zone_batch_programs_stale_) {
        zone_batch_programs_stale_ = false;
        unsigned int programs = 0;
        for (int place = 0; place < zone_batch_handle_count_; ++place) {
            if (zone_batch_handles_[place].variant >= 0) {
                programs |= 1u << zone_batch_handles_[place].variant;
            }
        }
        zone_batch_programs_ = programs;
    }
    zone_batch_touched_clear();
}
}  // namespace
