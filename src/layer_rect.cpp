// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the effects layer (layer.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "layer.h"
namespace {
// ---- the paint rectangle: the composite paints only the part of the layer its draws cover ----
// The layer's buffer is transparent wherever no draw landed and the composite blends ONE / INVSRCALPHA, so painting the
// whole viewport and painting the rectangle around the draws put the same pixels on the frame. The rectangle is the
// screen bounding box of each draw's vertices through the constants the layer's shader gets (c0-c3), read from the
// buffer's mirror (the client wrote them there during its lock), padded by three layer texels: the texel the edge lands
// in, the bilinear neighbour, one spare. A draw the rectangle cannot bound (vertices not in a mirror, a vertex on or
// behind the camera plane, another primitive type) makes the composite paint the whole viewport: slower, never wrong.
extern "C" {
int lagb_layer_rectangle = 0;  // 1: paint the rectangle (Lua turns it on at load)
// [0] paints as a rectangle, [1] whole paints with the rectangle on, [2] draws whose vertices could not be read, [3]
// with a vertex on or behind the camera plane, [4] of another primitive type, [5] read-once copies that failed (the
// buffer's description, its read-only lock or the memory for the copy), [6] draws bounded, [7] stride under 12 bytes,
// [8] whole paints with the layer dirty but nothing bounded, [9] whole paints forced by an unbounded draw, [10] draws
// with every vertex on or behind the camera plane (clipped whole: skipped), [11] paints skipped because the layer held
// only such draws (its buffer is still clear)
unsigned int lagb_layer_rectangle_counts[kLayerRectangleCounts] = {};
// the rectangles' area summed, in viewports: the mean fraction is this over [0]
float lagb_layer_rectangle_area = 0;
}
// lagb_layer_rectangle_counts's positions, as listed above
enum LayerRectangleCount {
    kRectanglePaints = 0,
    kRectangleWholePaints = 1,
    kRectangleUnreadVertices = 2,
    kRectangleBehindCamera = 3,
    kRectangleOtherPrimitive = 4,
    kRectangleReadOnceFailed = 5,
    kRectangleDrawsBounded = 6,
    kRectangleShortStride = 7,
    kRectangleWholePaintsUnbounded = 8,
    kRectangleWholePaintsForced = 9,
    kRectangleDrawsClippedWhole = 10,
    kRectanglePaintsSkipped = 11
};
// an empty box: its minimum above and its maximum below NDC's -1 to 1, so that the first point sets both
constexpr float kRectangleEmptyMin = 2.0f;
constexpr float kRectangleEmptyMax = -2.0f;
// The NDC box of what the layer holds since its last paint, at these positions; full: a draw could not be bounded
enum LayerRectangleEdge {
    kRectangleMinX = 0,
    kRectangleMinY = 1,
    kRectangleMaxX = 2,
    kRectangleMaxY = 3,
    kRectangleEdges = 4
};
float layer_rectangle_[kRectangleEdges] = {
    kRectangleEmptyMin, kRectangleEmptyMin, kRectangleEmptyMax, kRectangleEmptyMax
};
bool layer_rectangle_full_ = false;
// the box empty again (the layer was painted, or its buffer given back)
void layer_rectangle_reset() {
    layer_rectangle_[kRectangleMinX] = layer_rectangle_[kRectangleMinY] = kRectangleEmptyMin;
    layer_rectangle_[kRectangleMaxX] = layer_rectangle_[kRectangleMaxY] = kRectangleEmptyMax;
    layer_rectangle_full_ = false;
}
// Vertices of a buffer the client filled before the engine's hooks existed (an effect that spawned before a load of the
// engine) are read once through a read-only lock into the rectangle's own copy. Only for a buffer never written through
// the mirror since: one the client rewrites is read from the mirror where its coverage or a lock range vouches for the
// bytes, and not at all otherwise. The copy goes with the buffer.
struct StaticVertices {
    UINT size;  // the bytes copied
    std::uint8_t* data;  // malloc'd; null: the buffer was tried and its bytes could not be had (it is not tried again)
};
// the copies by buffer, an entry from a buffer's first draw that needs one until the buffer is gone
// (mirror_buffer_gone -> layer_static_vertices_drop) or the unload (layer_static_vertices_free)
GrowingTable<StaticVertices> static_vertices_;
// A buffer's death reaches layer_static_vertices_drop on the thread that released or made a buffer
// (mirror_buffer_gone, from h_VertexBufferRelease and h_CreateVertexBuffer), which is not established to be the
// drawing thread (a debug build's `debug releases` counts those on another): the table is read and changed only under
// this lock. A copy handed out stays good: the buffer it is of is bound to stream 0, so the device holds a reference
// to it and it cannot die meanwhile.
bool layer_static_vertices_locked_ = false;
struct LayerStaticVerticesLock {
    LayerStaticVerticesLock() {
        while (__atomic_exchange_n(&layer_static_vertices_locked_, true, __ATOMIC_ACQUIRE)) {
            YieldProcessor();
        }
    }
    ~LayerStaticVerticesLock() {
        __atomic_store_n(&layer_static_vertices_locked_, false, __ATOMIC_RELEASE);
    }
};
// once a frame, outside the draw hooks (layer_depth_texture_frame_end): an insert inside layer_draw then almost
// never has to grow a table
void layer_tables_grow_ahead() {
    layer_vertex_shaders_.grow_ahead();
    layer_pixel_shaders_.grow_ahead();
    LayerStaticVerticesLock lock;
    static_vertices_.grow_ahead();
}
// a buffer gone: the one-time copy of its vertices given back
void layer_static_vertices_drop(void* buffer) {
    std::uint8_t* data = nullptr;
    {
        LayerStaticVerticesLock lock;
        const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(buffer);
        if (const StaticVertices* copy = static_vertices_.find(key)) {
            data = copy->data;
            static_vertices_.erase(key);
        }
    }
    if (data) {
        std::free(data);
    }
}
// the unload: every such copy given back, and the table
void layer_static_vertices_free() {
    LayerStaticVerticesLock lock;
    static_vertices_.walk([](std::uintptr_t, StaticVertices& copy) { std::free(copy.data); });
    static_vertices_.release();
}
// The buffer's bytes through a read-only lock of the original Lock (no mirror, no hook state); no data when they cannot
// be had (counted)
StaticVertices layer_static_vertices_read(IDirect3DVertexBuffer8* buffer) {
    D3DVERTEXBUFFER_DESC description;
    if (FAILED(buffer->GetDesc(&description)) || !description.Size) {
        ++lagb_layer_rectangle_counts[kRectangleReadOnceFailed];
        return {};
    }
    BYTE* bytes = nullptr;
    if (
        FAILED(reinterpret_cast<BufferLockFn>(vertex_buffer_lock_original_)(buffer, 0, 0, &bytes, D3DLOCK_READONLY))
            || !bytes) {
        ++lagb_layer_rectangle_counts[kRectangleReadOnceFailed];
        return {};
    }
    StaticVertices copy = { description.Size, static_cast<std::uint8_t*>(std::malloc(description.Size)) };
    if (copy.data) {
        std::memcpy(copy.data, bytes, description.Size);
    } else {
        copy.size = 0;
        ++lagb_layer_rectangle_counts[kRectangleReadOnceFailed];
    }
    reinterpret_cast<BufferUnlockFn>(vertex_buffer_unlock_original_)(buffer);
    return copy;
}
// The one-time copy of the buffer's bytes, made at its first ask: no data when they cannot be had (tried before, or no
// memory for its entry). A copy, not the entry: entries move.
StaticVertices static_vertices_of(IDirect3DVertexBuffer8* buffer) {
    const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(buffer);
    {
        LayerStaticVerticesLock lock;
        if (const StaticVertices* known = static_vertices_.find(key)) {
            return *known;
        }
        // tried from here on, whatever the read gives; without memory for the entry the bytes are not read
        if (!static_vertices_.insert(key)) {
            return {};
        }
    }
    // read outside the lock: the Lock and the copy take long
    const StaticVertices copy = layer_static_vertices_read(buffer);
    LayerStaticVerticesLock lock;
    if (StaticVertices* entry = static_vertices_.find(key)) {
        *entry = copy;
        return copy;
    }
    // the entry went meanwhile (only the unload takes it): the copy goes too
    std::free(copy.data);
    return {};
}
// why layer_draw_vertices could not give a draw's vertices
enum VerticesMissing {
    kVerticesOtherPrimitive = 1,
    kVerticesNoStream = 2,
    kVerticesShortStride = 3,
    kVerticesUnread = 4
};
constexpr UINT kStripFanExtraVertices = 2;  // a strip or a fan: one vertex a triangle after the first two
// Whether a draw's vertices (from start, vertex_count of them, stride apart) lie within the first size bytes of their
// buffer: the counts are the client's, any value, so this asks how many vertices the bytes hold, with no product that
// could wrap.
inline bool layer_vertices_within(UINT start, unsigned long long vertex_count, UINT stride, UINT size) {
    const UINT vertices_held = size / stride;
    return start + vertex_count <= vertices_held;
}
// The vertices of a draw about to go into the layer, as the engine holds them on the CPU side (the buffer's mirror, or
// a one-time copy of a buffer the client never locks again). nullptr when they cannot be had; *why then says which
// case.
const std::uint8_t* layer_draw_vertices(
    IDirect3DDevice8* device,
    D3DPRIMITIVETYPE primitive,
    UINT count,
    UINT start,
    UINT* vertex_count_out,
    UINT* stride_out,
    int* why) {
    // in 64 bits: the client's primitive count times three may pass 32 bits
    const unsigned long long wide_count =
        primitive == D3DPT_TRIANGLELIST ? static_cast<unsigned long long>(count) * kVerticesPerTriangle : (
            primitive == D3DPT_TRIANGLESTRIP || primitive == D3DPT_TRIANGLEFAN
        ) ? static_cast<unsigned long long>(count) + kStripFanExtraVertices : 0;
    // whole whenever vertices are given: they lie within a copy of 32-bit size
    *vertex_count_out = static_cast<UINT>(wide_count);
    *stride_out = 0;
    if (!wide_count) {
        *why = kVerticesOtherPrimitive;
        return nullptr;
    }
    // the stream from the device, as the layer's draw uses it
    IDirect3DVertexBuffer8* buffer = nullptr;
    UINT stride = 0;
    if (FAILED(LAGB_ORIGINAL(GetStreamSourceFn, kDeviceSlotGetStreamSource)(device, 0, &buffer, &stride)) || !buffer) {
        *why = kVerticesNoStream;
        return nullptr;
    }
    buffer->Release();
    *stride_out = stride;
    if (stride < kVertexPositionBytes) {
        *why = kVerticesShortStride;
        return nullptr;
    }
    Mirror* mirror = mirror_find(buffer, false, 0);
    const std::uint8_t* source = nullptr;
    if (
        mirror
            && mirror->data
            && !mirror->locked
            && !mirror->is_ring
            && layer_vertices_within(start, wide_count, stride, mirror->size)) {
        // within the mirror's size, so neither end passes 32 bits
        const UINT first_byte = start * stride;
        const UINT end_byte = first_byte + static_cast<UINT>(wide_count) * stride;
        if (end_byte <= mirror->cover || lock_range_covers(buffer, first_byte, end_byte)) {
            source = mirror->data + first_byte;
        }
    }
    if (!source && (!mirror || (mirror->serial == 0 && !mirror->locked && !mirror->is_ring))) {
        const StaticVertices static_copy = static_vertices_of(buffer);
        if (static_copy.data && layer_vertices_within(start, wide_count, stride, static_copy.size)) {
            source = static_copy.data + start * stride;
        }
    }
    if (!source) {
        *why = kVerticesUnread;
    }
    return source;
}
constexpr float kCameraPlaneEpsilon = 1e-6f;  // a clip w at or under this: on or behind the camera plane
// The screen box of a draw's vertices through the constants the layer's shader gets: NDC x_min, y_min, x_max, y_max
// widened to take each vertex in front of the camera plane. Returns how many vertices lie on or behind it (or project
// to a NaN).
unsigned layer_vertices_box(
    const LayerDrawRecord& record,
    const std::uint8_t* vertices,
    UINT vertex_count,
    UINT stride,
    float* x_min,
    float* y_min,
    float* x_max,
    float* y_max) {
    const std::uint8_t* vertex = vertices;
    unsigned behind = 0;
    // c0..c3 hold the world-view-projection columns: clip = dp4(v, c), as the shader computes it. Where the registers
    // that make clip x, y and w start in the record's constants:
    constexpr int kClipX = 0 * kFloatsPerConstant;
    constexpr int kClipY = 1 * kFloatsPerConstant;
    constexpr int kClipW = 3 * kFloatsPerConstant;
    for (UINT index = 0; index < vertex_count; ++index, vertex += stride) {
        float position[3];
        std::memcpy(position, vertex, sizeof(position));
        float clip_w = position[0] * record.transform_constants[kClipW + 0]
            + position[1] * record.transform_constants[kClipW + 1]
            + position[2] * record.transform_constants[kClipW + 2]
            + record.transform_constants[kClipW + 3];
        // on or behind the camera plane (a NaN too)
        if (!(clip_w > kCameraPlaneEpsilon)) {
            ++behind;
            continue;
        }
        float ndc_x = (
            position[0] * record.transform_constants[kClipX + 0]
                + position[1] * record.transform_constants[kClipX + 1]
                + position[2] * record.transform_constants[kClipX + 2]
                + record.transform_constants[kClipX + 3]
        ) / clip_w;
        float ndc_y = (
            position[0] * record.transform_constants[kClipY + 0]
                + position[1] * record.transform_constants[kClipY + 1]
                + position[2] * record.transform_constants[kClipY + 2]
                + record.transform_constants[kClipY + 3]
        ) / clip_w;
        if (ndc_x != ndc_x || ndc_y != ndc_y) {
            ++behind;
            continue;
        }
        if (ndc_x < *x_min) {
            *x_min = ndc_x;
        }
        if (ndc_x > *x_max) {
            *x_max = ndc_x;
        }
        if (ndc_y < *y_min) {
            *y_min = ndc_y;
        }
        if (ndc_y > *y_max) {
            *y_max = ndc_y;
        }
    }
    return behind;
}
// the draw about to go into the layer: its screen bounding box into the rectangle
void layer_rectangle_add(
    const LayerDrawRecord& record, const std::uint8_t* vertices, UINT vertex_count, UINT stride, int why) {
    if (!lagb_layer_rectangle || layer_rectangle_full_) {
        return;
    }
    if (!vertices) {
        ++lagb_layer_rectangle_counts[
            why == kVerticesOtherPrimitive ? kRectangleOtherPrimitive
                : why == kVerticesShortStride ? kRectangleShortStride
                : kRectangleUnreadVertices
        ];
        layer_rectangle_full_ = true;
        return;
    }
    float x_min = kRectangleEmptyMin;
    float y_min = kRectangleEmptyMin;
    float x_max = kRectangleEmptyMax;
    float y_max = kRectangleEmptyMax;
    unsigned behind = layer_vertices_box(record, vertices, vertex_count, stride, &x_min, &y_min, &x_max, &y_max);
    // every vertex on or behind the camera plane: 0 <= z <= w has no solution on the triangles, the device clips them
    // whole, nothing lands in the layer
    if (behind == vertex_count) {
        ++lagb_layer_rectangle_counts[kRectangleDrawsClippedWhole];
        return;
    }
    // a triangle may cross the camera plane: its visible part is not bounded by its vertices' projections, so the whole
    // viewport is painted
    if (behind) {
        ++lagb_layer_rectangle_counts[kRectangleBehindCamera];
        layer_rectangle_full_ = true;
        return;
    }
    // what lies outside NDC's -1 to 1 is off the screen
    if (x_min < -1) {
        x_min = -1;
    }
    if (y_min < -1) {
        y_min = -1;
    }
    if (x_max > 1) {
        x_max = 1;
    }
    if (y_max > 1) {
        y_max = 1;
    }
    LAGB_DEBUG_ONLY(
        debug_particle_box(
            x_min,
            y_min,
            x_max,
            y_max,
            vertices,
            vertex_count,
            stride,
            record.primitive_type,
            record.transform_constants,
            record.texture0,
            record.additive));
    if (x_min < layer_rectangle_[kRectangleMinX]) {
        layer_rectangle_[kRectangleMinX] = x_min;
    }
    if (y_min < layer_rectangle_[kRectangleMinY]) {
        layer_rectangle_[kRectangleMinY] = y_min;
    }
    if (x_max > layer_rectangle_[kRectangleMaxX]) {
        layer_rectangle_[kRectangleMaxX] = x_max;
    }
    if (y_max > layer_rectangle_[kRectangleMaxY]) {
        layer_rectangle_[kRectangleMaxY] = y_max;
    }
    ++lagb_layer_rectangle_counts[kRectangleDrawsBounded];
}
static const float kLayerZeroRow[kFloatsPerConstant] = { 0, 0, 0, 0 };
// the setup's saved state: render states, the depth stages' sample states, the two client stages' sample states and
// the five stages' textures it binds over
constexpr int kLayerSavedRenderStateCount = 20;
constexpr int kLayerDepthStageCount = 3;
constexpr int kLayerDepthSampleStateCount = 4;
constexpr int kLayerBoundTextures = 5;
// Everything a run of layer draws changes is read from the device at the setup and put back at the teardown: the
// cache's view is not used for this, since a state block the client applied may have set any of it (stale values
// written back would cost the client's interleaved shader sprites their alpha test and fog).
static const D3DRENDERSTATETYPE kLayerSavedRenderStates[kLayerSavedRenderStateCount] = {
    D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_ALPHATESTENABLE, D3DRS_ALPHAREF, D3DRS_ALPHAFUNC, D3DRS_FOGENABLE,
    D3DRS_FOGCOLOR, D3DRS_FOGTABLEMODE, D3DRS_FOGSTART, D3DRS_FOGEND, D3DRS_FOGDENSITY, D3DRS_FOGVERTEXMODE,
    D3DRS_CULLMODE, D3DRS_SHADEMODE, D3DRS_SPECULARENABLE, D3DRS_COLORWRITEENABLE, D3DRS_ALPHABLENDENABLE,
    D3DRS_STENCILENABLE, D3DRS_ZWRITEENABLE, D3DRS_ZENABLE
};
static const D3DTEXTURESTAGESTATETYPE kLayerDepthSampleStates[kLayerDepthSampleStateCount] = {
    D3DTSS_MINFILTER, D3DTSS_MAGFILTER, D3DTSS_ADDRESSU, D3DTSS_ADDRESSV
};
// the frame's depth texture bound three times: a ps_1_4 texld samples the stage its destination register names, and the
// four texels around a pixel take four reads
static const DWORD kLayerDepthStages[kLayerDepthStageCount] = { 5, 2, 3 };
constexpr float kLayerDepthBufferSteps = 16777216.0f;  // a 24-bit depth buffer: 2^24 steps
// four steps of a 24-bit depth buffer: the rounding between the buffer and the shader's own fragment depth
const float kLayerDepthMargin = 4.0f / kLayerDepthBufferSteps;
struct LayerSavedState {
    DWORD render_states[kLayerSavedRenderStateCount];
    DWORD depth_stage_states[kLayerDepthStageCount][kLayerDepthSampleStateCount];
    DWORD sample_states[kLayerClientStages][kLayerSampleStateCount];
    IDirect3DBaseTexture8* textures[kLayerBoundTextures];
    DWORD vertex_shader;
    DWORD pixel_shader;
} layer_saved_state_;
}  // namespace
