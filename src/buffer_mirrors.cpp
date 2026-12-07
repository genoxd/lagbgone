// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the core (core.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "core.h"
#include "skin.h"
#include "zone.h"
#include "share.h"
namespace {
// ---- mirrors: a CPU copy of every vertex and index buffer ----------------------
// The game writes through the pointer Lock returns; with mirrors on it gets a
// pointer into our copy and Unlock performs the real lock, memcpy and unlock.
// The game's vertex buffers are a pool of fixed sizes (2,000 to 12,000 bytes) that is never released and is handed
// from mesh to mesh, so nothing about a buffer may persist past the mesh that used it.
// The table: a buffer's address to its mirror's record. A record and its copy are blocks of their own, made at the
// buffer's first lock (or when the engine marks a buffer of its own) and given back when the buffer is released for the
// last time or a buffer is created at its address: a record does not move while its buffer lives, so a caller may keep
// a mirror's pointer across another buffer's lock, creation or release.
GrowingTable<Mirror*> mirrors_;
// The byte ranges locks wrote through a mirror this frame: a layer draw whose vertices lie within one reads them from
// the mirror, which holds what the device holds for that range (the effects layer's paint rectangle). A
// buffer's ranges hang from its mirror, newest first, so they go with the buffer, and with what the mirror knows
// (mirror_forget). The array is emptied at the frame's end (mirrors_frame_end); a mirror's ranges count only in the
// frame they were noted in.
struct LockRange {
    UINT offset;
    UINT end;
    std::uint32_t earlier;  // the buffer's range before this one: its position in lock_ranges_ plus one; 0: none
};
GrowingArray<LockRange> lock_ranges_;
std::uint64_t lock_range_frame_ = 1;  // the frame lock_ranges_ holds (a new mirror's 0 names none)
// The buffers' methods by their slot in a vertex or index buffer's method table, in the order d3d8.h declares
// IDirect3DVertexBuffer8's and IDirect3DIndexBuffer8's; the hooks protect the table's first kProtectedBufferSlots.
enum BufferSlot {
    kBufferSlotRelease = 2,
    kBufferSlotLock = 11,
    kBufferSlotUnlock = 12,
    kBufferSlotGetDesc = 13
};
constexpr int kProtectedBufferSlots = 16;
// a mirror's record and its copy given back
void mirror_free(Mirror* mirror) {
    std::free(mirror->data);
    std::free(mirror);
}
// A new mirror for the buffer, with a copy of size bytes (none for 0). Null when the memory cannot be had: the buffer
// then has no mirror, and its locks go to the device as a buffer's whose mirror has no copy. Not inlined: the table's
// growth it may run stays out of mirror_find, which every lock and unlock runs.
__attribute__((noinline)) Mirror* mirror_make(std::uintptr_t buffer, std::uint32_t size) {
    Mirror* mirror = static_cast<Mirror*>(std::malloc(sizeof(Mirror)));
    if (!mirror) {
        return nullptr;
    }
    Mirror** entry = mirrors_.insert(buffer);
    if (!entry) {
        std::free(mirror);
        return nullptr;
    }
    *mirror = Mirror();
    mirror->size = size;
    mirror->data = size ? static_cast<std::uint8_t*>(std::malloc(size)) : nullptr;
    *entry = mirror;
    return mirror;
}
// what the mirror knows of its buffer dropped: a write went past it, or its copy started over
inline void mirror_forget(Mirror& mirror) {
    mirror.cover = 0;
    mirror.newest_lock_range = 0;
}
// ---- buffers named on other threads ----------------------------------------------------------------------------
// A buffer's creation and death reach mirror_reset on the thread that makes or frees it (mirror_buffer_gone from
// h_CreateVertexBuffer and h_VertexBufferRelease; h_CreateIndexBuffer and h_IndexBufferRelease), and a lock or an
// unlock reaches its hook on the thread that locks: which threads those are is not established from the client's code
// (a debug build's `debug releases` counts them). The table is the render thread's: its entries move at every insert
// and erase, and a lock hands out a pointer into a mirror's copy. A buffer named on another thread (or before the first
// Present, when no thread is known to draw: on_render_thread) is handed over as the zone batcher hands one over
// (zone_batch.cpp): kept in a list under the mirrors' own lock and taken by the render thread before its next lookup in
// the table and at the frame's end, where the buffer's mirror goes unless it is locked. A locked mirror's lock is open
// on the render thread, so it is a live buffer's (a death handed over late, after a buffer made at the same address was
// locked there): it stays. A buffer made at an address is named before the new buffer can be used, so the new buffer
// never finds the dead one's mirror. Another thread's lock goes to the device and hands the buffer over too: its bytes
// change under the mirror.
GrowingArray<std::uintptr_t> mirror_handed_over_;
volatile LONG mirror_hand_over_lock_ = 0;
volatile LONG mirror_hand_over_waiting_ = 0;  // 1 while buffers wait in the list
bool mirror_hand_over_lost_ = false;  // a buffer could not be kept for want of memory: every mirror forgets its bytes
bool mirror_hand_over_closed_ = false;  // the unload gave the list back: a buffer named after it is not kept
// the list's lock, taken and given back
void mirror_hand_over_lock() {
    while (InterlockedExchange(&mirror_hand_over_lock_, 1)) {
        YieldProcessor();
    }
}
void mirror_hand_over_unlock() {
    InterlockedExchange(&mirror_hand_over_lock_, 0);
}
// another thread: the buffer into the list (inlined: h_CreateIndexBuffer and h_IndexBufferRelease, where mirror_reset
// is inlined, make no call for it)
__attribute__((always_inline)) inline void mirror_hand_over(void* buffer) {
    mirror_hand_over_lock();
    if (!mirror_hand_over_closed_) {
        if (std::uintptr_t* kept = mirror_handed_over_.push()) {
            *kept = reinterpret_cast<std::uintptr_t>(buffer);
        } else {
            mirror_hand_over_lost_ = true;
        }
        InterlockedExchange(&mirror_hand_over_waiting_, 1);
    }
    mirror_hand_over_unlock();
}
// The render thread: every buffer handed over loses its mirror, a locked one excepted (above); when one could not be
// kept, every mirror forgets what it knows. Not inlined: it stays out of the lock and draw hooks, which test the flag.
__attribute__((noinline)) void mirror_hand_over_apply() {
    mirror_hand_over_lock();
    for (std::size_t index = 0; index < mirror_handed_over_.count(); ++index) {
        const std::uintptr_t key = mirror_handed_over_[index];
        Mirror** entry = mirrors_.find(key);
        if (entry && !(*entry)->locked) {
            Mirror* mirror = *entry;
            mirrors_.erase(key);
            mirror_free(mirror);
        }
    }
    mirror_handed_over_.clear();
    if (mirror_hand_over_lost_) {
        mirrors_.walk([](std::uintptr_t, Mirror*& mirror) { mirror_forget(*mirror); });
        mirror_hand_over_lost_ = false;
    }
    InterlockedExchange(&mirror_hand_over_waiting_, 0);
    mirror_hand_over_unlock();
}
// before every lookup in the table (every caller is on the render thread): no mirror of a buffer named on another
// thread is found
__attribute__((always_inline)) inline void mirror_hand_over_settle() {
    if (mirror_hand_over_waiting_) {
        mirror_hand_over_apply();
    }
}
// teardown, on the render thread: the hand-over list is closed and given back first, under its lock, so a buffer
// another thread still names in a hook is not kept
void mirrors_free() {
    mirror_hand_over_lock();
    mirror_handed_over_.release();
    mirror_hand_over_closed_ = true;
    mirror_hand_over_lost_ = false;
    InterlockedExchange(&mirror_hand_over_waiting_, 0);
    mirror_hand_over_unlock();
    mirrors_.walk([](std::uintptr_t, Mirror*& mirror) { mirror_free(mirror); });
    mirrors_.release();
    lock_ranges_.release();
}
// A buffer's mirror (the render thread), made when asked unless the memory cannot be had; a size that changed starts
// its copy over.
Mirror* mirror_find(void* buffer, bool create, std::uint32_t size) {
    mirror_hand_over_settle();
    const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(buffer);
    Mirror** entry = mirrors_.find(key);
    if (!entry) {
        return create ? mirror_make(key, size) : nullptr;
    }
    Mirror* mirror = *entry;
    if (size && mirror->size != size && !mirror->is_ring) {
        std::free(mirror->data);
        mirror->data = static_cast<std::uint8_t*>(std::malloc(size));
        mirror->size = size;
        mirror->locked = false;
        mirror_forget(*mirror);
    }
    return mirror;
}
// The buffer's mirror given back with its copy: the buffer was released for the last time, or a buffer was created at
// its address (a mirror found then is a dead buffer's whose last release did not reach the hook).
void mirror_reset(void* buffer) {
    if (!on_render_thread()) {
        mirror_hand_over(buffer);
        return;
    }
    const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(buffer);
    Mirror** entry = mirrors_.find(key);
    if (!entry) {
        return;
    }
    Mirror* mirror = *entry;
    mirrors_.erase(key);
    mirror_free(mirror);
}
// once a frame, at Present: the table grown ahead, so a lock seldom has to grow it, and the frame's lock ranges dropped
// (not inlined: the growth stays out of h_Present)
__attribute__((noinline)) void mirrors_frame_end() {
    mirror_hand_over_settle();
    mirrors_.grow_ahead();
    lock_ranges_.clear();
    ++lock_range_frame_;
}
bool mirrors_on_ = true;

typedef ULONG (__stdcall* BufferReleaseFn)(void*);
// The buffers' Release hooks may run on any thread (mirror_reset hands their deaths over): the interlocked guard
ULONG __stdcall h_VertexBufferRelease(void* self) {
    EntryGuard guard;
    LAGB_DEBUG_ONLY(trace(kTraceVertexBufferRelease, reinterpret_cast<unsigned int>(self)));
    ULONG references = reinterpret_cast<BufferReleaseFn>(vertex_buffer_release_original_)(self);
    if (references == 0) {
        // a debug build's `debug releases` notes the thread of the game's buffer deaths
        LAGB_DEBUG_ONLY(debug_thread_event(kDebugBufferDeath));
        mirror_buffer_gone(self);
    }
    return references;
}
ULONG __stdcall h_IndexBufferRelease(void* self) {
    EntryGuard guard;
    LAGB_DEBUG_ONLY(trace(kTraceIndexBufferRelease, reinterpret_cast<unsigned int>(self)));
    ULONG references = reinterpret_cast<BufferReleaseFn>(index_buffer_release_original_)(self);
    if (references == 0) {
        // counted with the vertex buffers' deaths: the thread of every death that changes the mirrors' table
        LAGB_DEBUG_ONLY(debug_thread_event(kDebugBufferDeath));
        mirror_reset(self);
    }
    return references;
}
// A lock through the buffer's mirror, for the vertex and the index buffers' Lock hooks alike: the game gets a pointer
// into the mirror, and the unlock performs the real lock. A lock the mirror cannot take goes to the original (with the
// kind's Lock and method table as they were, original and table), and one that writes the buffer past the mirror sets
// the mirror's cover back to 0. Description: the kind's GetDesc answer. Inlined into each hook: no call is added.
template <typename Description>
__attribute__((always_inline)) inline HRESULT mirror_lock(
    void* self, UINT offset, UINT size, BYTE** data, DWORD flags, void* original, void** table) {
    BufferLockFn original_lock = reinterpret_cast<BufferLockFn>(original);
    if (!mirrors_on_ || !data || (flags & D3DLOCK_READONLY)) {
        return original_lock(self, offset, size, data, flags);
    }
    Description description;
    if (FAILED(reinterpret_cast<BufferGetDescFn>(table[kBufferSlotGetDesc])(self, &description)) || !description.Size) {
        return original_lock(self, offset, size, data, flags);
    }
    Mirror* mirror = mirror_find(self, true, description.Size);
    if (!mirror || !mirror->data || mirror->locked || mirror->is_ring || offset >= description.Size) {
        if (mirror && !mirror->is_ring) {
            mirror_forget(*mirror);
        }
        return original_lock(self, offset, size, data, flags);
    }
    UINT length = size ? size : description.Size - offset;
    if (offset + length > description.Size) {
        mirror_forget(*mirror);
        return original_lock(self, offset, size, data, flags);
    }
    mirror->locked = true;
    mirror->lock_offset = offset;
    mirror->lock_size = length;
    mirror->lock_flags = flags;
    *data = mirror->data + offset;
    return D3D_OK;
}
// the range a lock wrote through the mirror, at its unlock; one that memory cannot be had for is not noted (the layer
// then paints a draw from it whole)
inline void mirror_note_lock_range(Mirror& mirror) {
    if (mirror.lock_range_frame != lock_range_frame_) {
        mirror.lock_range_frame = lock_range_frame_;
        mirror.newest_lock_range = 0;
    }
    LockRange* range = lock_ranges_.push();
    if (!range) {
        return;
    }
    range->offset = mirror.lock_offset;
    range->end = mirror.lock_offset + mirror.lock_size;
    range->earlier = mirror.newest_lock_range;
    mirror.newest_lock_range = static_cast<std::uint32_t>(lock_ranges_.count());
}
// the table's own find, inlined, rather than mirror_find: the layer's draw (layer_draw_vertices) has called that
// already, and gets no second call
bool lock_range_covers(void* buffer, UINT offset, UINT end) {
    mirror_hand_over_settle();
    Mirror* const* entry = mirrors_.find(reinterpret_cast<std::uintptr_t>(buffer));
    if (!entry || (*entry)->lock_range_frame != lock_range_frame_) {
        return false;
    }
    for (
        std::uint32_t position = (*entry)->newest_lock_range; position; position = lock_ranges_[position - 1].earlier) {
        const LockRange& range = lock_ranges_[position - 1];
        if (range.offset <= offset && range.end >= end) {
            return true;
        }
    }
    return false;
}
// Another thread's lock goes to the device, its buffer handed over unless the lock only reads (its bytes change under
// the mirror), and its unlock goes to the device, the zone batcher told of the write (from another thread it takes a
// write as a death: zone_batch_buffer_gone, which keeps zone_batch_buffer_dirty inlined in h_VertexBufferUnlock). The
// lock hooks test the thread before their guard (a TEB read and a compare, no call): the render thread's path holds the
// plain count, this one the interlocked. Not inlined: it stays out of the hooks.
__attribute__((noinline)) HRESULT mirror_lock_elsewhere(
    void* self, UINT offset, UINT size, BYTE** data, DWORD flags, void* original) {
    EntryGuard guard;
    LAGB_DEBUG_ONLY(debug_thread_event(kDebugBufferLock));
    if (!(flags & D3DLOCK_READONLY)) {
        mirror_hand_over(self);
    }
    return reinterpret_cast<BufferLockFn>(original)(self, offset, size, data, flags);
}
__attribute__((noinline)) HRESULT mirror_unlock_elsewhere(void* self, void* original, bool vertex_buffer) {
    EntryGuard guard;
    LAGB_DEBUG_ONLY(debug_thread_event(kDebugBufferUnlock));
    if (vertex_buffer) {
        zone_batch_buffer_gone(self);
    }
    return reinterpret_cast<BufferUnlockFn>(original)(self);
}
// the guard covers the lock and the note of it for the capture sharing: both are the add-on's code
HRESULT __stdcall h_VertexBufferLock(void* self, UINT offset, UINT size, BYTE** data, DWORD flags) {
    if (!on_render_thread()) {
        return mirror_lock_elsewhere(self, offset, size, data, flags, vertex_buffer_lock_original_);
    }
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kTraceVertexBufferLock, reinterpret_cast<unsigned int>(self), flags));
    // a debug build's `debug releases` notes the thread of the locks and unlocks, which change the mirrors' table
    LAGB_DEBUG_ONLY(debug_thread_event(kDebugBufferLock));
    HRESULT result = mirror_lock<D3DVERTEXBUFFER_DESC>(
        self, offset, size, data, flags, vertex_buffer_lock_original_, vertex_buffer_table_);
    capture_lock_note((SUCCEEDED(result) && data && *data) ? *data : nullptr, size);
    return result;
}
// A vertex buffer's Unlock: the range the lock wrote is noted for the layer and the capture sharing sees the lock's
// bytes; the zone batcher is told of the write; then what was written through the mirror goes to the device (the
// real lock, the copy, the unlock), unless the skinning skips this upload.
HRESULT __stdcall h_VertexBufferUnlock(void* self) {
    if (!on_render_thread()) {
        return mirror_unlock_elsewhere(self, vertex_buffer_unlock_original_, true);
    }
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kTraceVertexBufferUnlock, reinterpret_cast<unsigned int>(self)));
    LAGB_DEBUG_ONLY(debug_thread_event(kDebugBufferUnlock));
    Mirror* mirror = mirror_find(self, false, 0);
    // the range this lock wrote through the mirror (the mirror's own record of it), for the layer's paint rectangle
    if (capture_lock_open() && mirror && mirror->locked && mirror->data) {
        mirror_note_lock_range(*mirror);
    }
    capture_unlock_note();
    BufferUnlockFn original_unlock = reinterpret_cast<BufferUnlockFn>(vertex_buffer_unlock_original_);
    zone_batch_buffer_dirty(self);
    if (!mirror || !mirror->locked) {
        return original_unlock(self);
    }
    mirror->locked = false;
    // the client's skinning under keepcpu, a GPU-skinned mesh's own position/normal upload, or diagnostic: no upload
    if (skin_skips_upload(self)) {
        if (mirror->lock_offset <= mirror->cover && mirror->lock_offset + mirror->lock_size > mirror->cover) {
            mirror->cover = mirror->lock_offset + mirror->lock_size;
        }
        ++mirror->serial;
        return D3D_OK;
    }
    BYTE* device_data = nullptr;
    LAGB_DEBUG_ONLY(trace(kTraceVertexBufferUnlockUpload, mirror->lock_offset, mirror->lock_size));
    HRESULT result = reinterpret_cast<BufferLockFn>(vertex_buffer_lock_original_)(
        self, mirror->lock_offset, mirror->lock_size, &device_data, mirror->lock_flags);
    if (SUCCEEDED(result) && device_data) {
        std::memcpy(device_data, mirror->data + mirror->lock_offset, mirror->lock_size);
        original_unlock(self);
        if (mirror->lock_offset <= mirror->cover && mirror->lock_offset + mirror->lock_size > mirror->cover) {
            mirror->cover = mirror->lock_offset + mirror->lock_size;
        }
        ++mirror->serial;
    } else {
        mirror_forget(*mirror);
    }
    return D3D_OK;
}
// An index buffer's Lock and Unlock: through the mirror as a vertex buffer's, without the parts' notes
HRESULT __stdcall h_IndexBufferLock(void* self, UINT offset, UINT size, BYTE** data, DWORD flags) {
    if (!on_render_thread()) {
        return mirror_lock_elsewhere(self, offset, size, data, flags, index_buffer_lock_original_);
    }
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kTraceIndexBufferLock, reinterpret_cast<unsigned int>(self), flags));
    LAGB_DEBUG_ONLY(debug_thread_event(kDebugBufferLock));
    return mirror_lock<D3DINDEXBUFFER_DESC>(
        self, offset, size, data, flags, index_buffer_lock_original_, index_buffer_table_);
}
HRESULT __stdcall h_IndexBufferUnlock(void* self) {
    if (!on_render_thread()) {
        return mirror_unlock_elsewhere(self, index_buffer_unlock_original_, false);
    }
    HookGuard guard;
    LAGB_DEBUG_ONLY(debug_thread_event(kDebugBufferUnlock));
    BufferUnlockFn original_unlock = reinterpret_cast<BufferUnlockFn>(index_buffer_unlock_original_);
    Mirror* mirror = mirror_find(self, false, 0);
    if (!mirror || !mirror->locked) {
        return original_unlock(self);
    }
    mirror->locked = false;
    BYTE* device_data = nullptr;
    HRESULT result = reinterpret_cast<BufferLockFn>(index_buffer_lock_original_)(
        self, mirror->lock_offset, mirror->lock_size, &device_data, mirror->lock_flags);
    if (SUCCEEDED(result) && device_data) {
        std::memcpy(device_data, mirror->data + mirror->lock_offset, mirror->lock_size);
        original_unlock(self);
        if (mirror->lock_offset <= mirror->cover && mirror->lock_offset + mirror->lock_size > mirror->cover) {
            mirror->cover = mirror->lock_offset + mirror->lock_size;
        }
        ++mirror->serial;
    } else {
        mirror_forget(*mirror);
    }
    return D3D_OK;
}
// Set when the buffers' methods are put back as they were (unhook_buffer_vtables, on the unload's thread or a debug
// command's): while they are, a lock writes a buffer past its mirror and an unlock never reaches h_VertexBufferUnlock
// or h_IndexBufferUnlock. The table is changed on the drawing thread alone, so the mirrors start over there, when the
// methods are hooked again (hook_buffer_vtable).
bool mirrors_out_of_date_ = false;
// a mirror whose buffer was written past it while the hooks were out: no lock open through it, nothing known of it
inline void mirror_start_over(Mirror& mirror) {
    mirror.locked = false;
    mirror_forget(mirror);
}
// every mirror's knowledge of its buffer dropped; the records, their copies and the engine's own marks stay (not
// inlined: hook_buffer_vtable, which every stream and index set runs, stays as small as it was)
__attribute__((noinline)) void mirrors_start_over() {
    mirrors_.walk([](std::uintptr_t, Mirror*& mirror) { mirror_start_over(*mirror); });
}
// The Lock, Unlock and Release hooks put into the method table of a kind of buffer (the vertex buffers' or the index
// buffers'), at the first buffer of the kind seen since the table was last unhooked; the originals are kept in the
// three stores.
void hook_buffer_vtable(
    void* buffer,
    void*** table_store,
    void** lock_store,
    void** unlock_store,
    void* lock_hook,
    void* unlock_hook,
    void** release_store,
    void* release_hook) {
    if (*table_store || !buffer) {
        return;
    }
    void** table = *reinterpret_cast<void***>(buffer);
    DWORD old_protection;
    if (!VirtualProtect(table, kProtectedBufferSlots * sizeof(void*), PAGE_READWRITE, &old_protection)) {
        return;
    }
    *lock_store = table[kBufferSlotLock];
    *unlock_store = table[kBufferSlotUnlock];
    table[kBufferSlotLock] = lock_hook;
    table[kBufferSlotUnlock] = unlock_hook;
    *release_store = table[kBufferSlotRelease];
    table[kBufferSlotRelease] = release_hook;
    *table_store = table;
    DWORD ignored;
    VirtualProtect(table, kProtectedBufferSlots * sizeof(void*), old_protection, &ignored);
    if (mirrors_out_of_date_) {
        mirrors_out_of_date_ = false;
        mirrors_start_over();
    }
}
// both kinds' method tables as they were (the unload, a debug command)
void unhook_buffer_vtables() {
    mirrors_out_of_date_ = true;
    DWORD old_protection;
    DWORD ignored;
    if (
        vertex_buffer_table_
            && VirtualProtect(
                vertex_buffer_table_, kProtectedBufferSlots * sizeof(void*), PAGE_READWRITE, &old_protection)) {
        vertex_buffer_table_[kBufferSlotLock] = vertex_buffer_lock_original_;
        vertex_buffer_table_[kBufferSlotUnlock] = vertex_buffer_unlock_original_;
        vertex_buffer_table_[kBufferSlotRelease] = vertex_buffer_release_original_;
        VirtualProtect(vertex_buffer_table_, kProtectedBufferSlots * sizeof(void*), old_protection, &ignored);
    }
    if (
        index_buffer_table_
            && VirtualProtect(
                index_buffer_table_, kProtectedBufferSlots * sizeof(void*), PAGE_READWRITE, &old_protection)) {
        index_buffer_table_[kBufferSlotLock] = index_buffer_lock_original_;
        index_buffer_table_[kBufferSlotUnlock] = index_buffer_unlock_original_;
        index_buffer_table_[kBufferSlotRelease] = index_buffer_release_original_;
        VirtualProtect(index_buffer_table_, kProtectedBufferSlots * sizeof(void*), old_protection, &ignored);
    }
    vertex_buffer_table_ = nullptr;
    index_buffer_table_ = nullptr;
}
}  // namespace
