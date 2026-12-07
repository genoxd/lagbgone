// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the GPU skinning (skin.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "skin.h"
#include "zone.h"
#include "layer.h"
namespace {
// ---- the model's own release ---------------------------------------------------------------------------------------
// The resource the refresh hook receives is a mesh record of a loaded model file, shared by every actor using that
// model; it is released, with its mesh object, only when the last of them goes, and every such release passes through
// one virtual (MeshResource slot +0x24, which frees the mesh object at +0x5e). The entry goes there.
// An actor's own pooled position and normal buffers go back to the pool through one function too (__stdcall, the
// argument a pointer to the buffer pointer) on its despawn; their claims go there, since the pool hands them to the
// next node of any model. Without these two no entry would leave: the table would grow for the session, and a model
// loaded at a released one's addresses would find the released one's entry.
typedef void (__attribute__((thiscall)) *SkinModelReleaseFn)(void*);
typedef unsigned (__attribute__((stdcall)) *SkinPoolReleaseFn)(void**);
// the whole instructions each hook's jump covers, seven bytes in both: `push esi; mov esi,ecx; test byte
// [esi+0x32],0x7f` at the model release's entry, `mov eax,[imm32]; push ebx; push edi` at the pool release's
constexpr int kSkinReleaseEntryBytes = 7;
constexpr int kSkinReleaseSavedBytes = 8;  // room for them
SkinModelReleaseFn skin_model_release_original_ = nullptr;
std::uint8_t* skin_model_release_function_ = nullptr;
std::uint8_t skin_model_release_saved_[kSkinReleaseSavedBytes];
bool skin_model_release_hooked_ = false;
SkinPoolReleaseFn skin_pool_release_original_ = nullptr;
std::uint8_t* skin_pool_release_function_ = nullptr;
std::uint8_t skin_pool_release_saved_[kSkinReleaseSavedBytes];
bool skin_pool_release_hooked_ = false;
const std::uint8_t kSkinModelReleaseSignature[] = {
    0x56, 0x8b, 0xf1, 0xf6, 0x46, 0x32, 0x7f, 0x75, 0x15, 0x8b, 0x4e, 0x5e, 0x85, 0xc9, 0x74, 0x0e
};
const std::uint8_t kSkinPoolReleaseSignature[] = {
    0xa1, 0xcc, 0xcc, 0xcc, 0xcc, 0x53, 0x57, 0x8b, 0x40, 0x08, 0x85, 0xc0, 0x74, 0x26, 0x8b, 0x54, 0x24, 0x0c, 0x8b,
    0x78, 0x04, 0x8b, 0x48, 0x08, 0x83, 0xff, 0x03, 0x75, 0x09, 0x8b, 0x78, 0x1c, 0x8b, 0x1a, 0x3b, 0xfb, 0x74, 0x0b
};
// The release queue. A release reaching a hook off the render thread (or before its first Present, while that thread is
// not known) waits here, and the render thread applies it before its next lookup that a dead object's entry could
// answer (a refresh, a skinned draw, a shader bind, an upload) and at Present: every device call and every change to
// the tables happens on the render thread, and a new object at a dead one's address, made after the dead one's release,
// never finds its entry. The game's code can release a mesh on another thread: the worker thread of start-up state 5
// reaches the resource release, whose slot +0x24 call is the hooked release, while the frame thread waits for it
// inside its frame.
// The releasing threads add to skin_release_queue_ under skin_release_lock_; the render thread takes the whole queue
// under the same lock, in exchange for its own emptied one, and applies it outside the lock in the order it came. No
// release is lost: it is in the queue the render thread takes, or added after the exchange and taken at the next drain;
// none is seen half written, as every change to the queue is made under the lock. There is no "full": the queue grows.
// What a queued release is
enum SkinReleaseKind {
    kSkinModelReleased,  // a mesh resource released: the resource, its mesh object, the object's shader handle
    kSkinPooledBufferReturned,  // a pooled vertex buffer back to its pool: the resource field is the buffer
    kSkinBufferDestroyed,  // a vertex buffer destroyed, or one made at its address: the resource field is the buffer
    kSkinShaderDeleted  // a vertex shader deleted: handle is its handle
};
struct SkinQueuedRelease {
    SkinReleaseKind kind;
    void* resource;
    const std::uint8_t* mesh;
    DWORD handle;
};
// The lock around the queue: 1 while a thread holds it, for one push or one exchange. A spin that yields: all zero when
// free, it needs nothing made or given back, and it calls nothing the image does not already import.
volatile LONG skin_release_lock_ = 0;
// the queue's lock, taken and given back
void skin_release_lock() {
    while (InterlockedExchange(&skin_release_lock_, 1)) {
        Sleep(0);
    }
}
void skin_release_unlock() {
    InterlockedExchange(&skin_release_lock_, 0);
}
GrowingArray<SkinQueuedRelease> skin_release_queue_;  // the releases waiting: changed only under the lock
GrowingArray<SkinQueuedRelease> skin_releases_taken_;  // the render thread's: the queue it took, being applied
// 1 while skin_release_queue_ holds a release: the render thread tests it unlocked
volatile LONG skin_releases_waiting_ = 0;
bool skin_releases_applying_ = false;  // the render thread is applying: a hook it reaches from there does not drain
bool skin_releases_closed_ = false;  // the unload gave the queue back: a release queued after it is not kept
// a release that could not be queued for lack of memory (or `debug overflow`): every entry goes at the next Present,
// since an entry left for a freed address would be found by the next object there
volatile LONG skin_release_overflow_ = 0;
// any thread: a release into the queue, for the render thread to apply
void skin_release_queue_push(SkinReleaseKind kind, void* resource, const std::uint8_t* mesh, DWORD handle) {
    skin_release_lock();
    if (skin_releases_closed_) {
        skin_release_unlock();
        return;
    }
    SkinQueuedRelease* queued = skin_release_queue_.push();
    if (queued) {
        *queued = { kind, resource, mesh, handle };
        InterlockedExchange(&skin_releases_waiting_, 1);
    }
    skin_release_unlock();
    if (!queued) {
        InterlockedExchange(&skin_release_overflow_, 1);
    }
}
// render thread: a released model's entry goes, counted when it held buffers (a failed build's entry holds none, and
// would otherwise answer a reused address for ever)
void skin_release_entry(SkinMesh* skin_mesh) {
    if (!skin_mesh) {
        return;
    }
    if (skin_mesh->valid || skin_mesh->variants[0].vertex_buffer || skin_mesh->variants[1].vertex_buffer) {
        ++lagb_skin_rel[kSkinReleaseEntriesDropped];
    }
    skin_mesh_drop(*skin_mesh);
}
// render thread: the entry and everything keyed by the resource, its mesh object or its handle
void skin_model_release_apply(void* resource, const std::uint8_t* mesh, DWORD handle) {
    // the resource's entry, and one another resource left on the mesh object
    skin_release_entry(skin_mesh_find(resource));
    if (mesh) {
        skin_release_entry(skin_mesh_by_object(mesh));
    }
    // a debug build's pixel comparison (`skin ab ... new`) forgets the mesh
    LAGB_DEBUG_ONLY(debug_skin_comparison_mesh_released(resource));
    if (handle) {
        skin_handle_answers_forget(handle);
    }
}
// render thread: a pooled buffer back to its pool: no entry may claim it any more (the pool hands it to the next node
// of any model)
void skin_pooled_buffer_returned(void* buffer) {
    if (SkinClaim* mapping = skin_claim_find(buffer)) {
        skin_claim_kill(mapping);
        InterlockedIncrement(reinterpret_cast<volatile LONG*>(&lagb_skin_rel[kSkinReleaseClaimsDropped]));
    }
}
// render thread: a buffer destroyed, or made at a dead one's address: its claim goes, and the mesh that held it
void skin_buffer_destroyed(void* buffer) {
    if (SkinClaim* mapping = skin_claim_find(buffer)) {
        SkinMesh* skin_mesh = mapping->mesh;
        skin_claim_kill(mapping);
        skin_mesh_drop(*skin_mesh);
    }
}
// render thread: one queued release applied, by its kind
void skin_release_apply(const SkinQueuedRelease& release) {
    if (release.kind == kSkinModelReleased) {
        skin_model_release_apply(release.resource, release.mesh, release.handle);
    } else if (release.kind == kSkinPooledBufferReturned) {
        skin_pooled_buffer_returned(release.resource);
    } else if (release.kind == kSkinBufferDestroyed) {
        skin_buffer_destroyed(release.resource);
    } else {
        skin_handle_answers_forget(release.handle);
    }
}
// Render thread: the waiting releases taken and applied in the order they came. Applying one gives device objects up,
// whose hooks may come back to a lookup here: skin_releases_applying_ sends them on (this call applies the rest).
__attribute__((noinline)) void skin_releases_apply_waiting() {
    skin_release_lock();
    std::swap(skin_release_queue_, skin_releases_taken_);
    InterlockedExchange(&skin_releases_waiting_, 0);
    skin_release_unlock();
    skin_releases_applying_ = true;
    for (std::size_t index = 0; index < skin_releases_taken_.count(); ++index) {
        skin_release_apply(skin_releases_taken_[index]);
    }
    skin_releases_taken_.clear();
    skin_releases_applying_ = false;
}
// render thread, before a lookup a dead object's entry could answer: the waiting releases applied, when there are
// any and this is not a hook reached from applying them
__attribute__((always_inline)) inline void skin_releases_apply() {
    if (skin_releases_waiting_ && !skin_releases_applying_) {
        skin_releases_apply_waiting();
    }
}
// skin_meshes_release's: the releases still waiting name objects that died before every entry went: none is left to
// drop
void skin_releases_discard() {
    skin_release_lock();
    skin_release_queue_.release();
    InterlockedExchange(&skin_releases_waiting_, 0);
    skin_release_unlock();
    skin_releases_taken_.release();
    InterlockedExchange(&skin_release_overflow_, 0);
}
// The unload's second half, after skin_meshes_release and the last skin_flush_pending: the queue closed and given back
// under its lock. The render thread's teardown does not wait for the threads still inside a release hook, and a release
// one of them queued after this would never be given back.
void skin_releases_close() {
    skin_release_lock();
    skin_release_queue_.release();
    skin_releases_closed_ = true;
    InterlockedExchange(&skin_releases_waiting_, 0);
    skin_release_unlock();
}
// render thread, at Present: the waiting releases applied; when one could not be queued, every entry goes (nothing
// may stay valid for an address that may be free); then the tables grown ahead of the next frame
void skin_flush_pending() {
    skin_releases_apply();
    if (skin_release_overflow_ && InterlockedExchange(&skin_release_overflow_, 0)) {
        skin_meshes_release();
    }
    skin_tables_grow_ahead();
}
// In place of the client's release of a mesh resource: where the client's own gate lets it free the mesh object, the
// entry goes (now on the render thread, through the queue from another), then the client's release runs.
void __attribute__((thiscall)) skin_model_release_hook(void* resource) {
    InterlockedIncrement(&lagb_rel_in_flight);
    // a debug build's `debug releases` counts the hooks entered during the unload's teardown
    LAGB_DEBUG_ONLY(debug_hook_entered());
    InterlockedIncrement(reinterpret_cast<volatile LONG*>(&lagb_skin_rel[kSkinReleaseModels]));
    const std::uint8_t* resource_bytes = static_cast<const std::uint8_t*>(resource);
    // the client's own gate: only then does it read and free the mesh object
    if ((resource_bytes[kSkinResourceFlagsOffset] & kSkinResourceReleaseGateMask) == 0) {
        const std::uint8_t* mesh = skin_read_unaligned<const std::uint8_t*>(
            resource_bytes + kSkinResourceMeshObjectOffset);
        DWORD handle = mesh ? skin_read_unaligned<DWORD>(mesh + kSkinMeshHandleOffset) : 0;
        if (on_render_thread()) {
            skin_model_release_apply(resource, mesh, handle);
        } else {
            skin_release_queue_push(kSkinModelReleased, resource, mesh, handle);
        }
    }
    skin_model_release_original_(resource);
    InterlockedDecrement(&lagb_rel_in_flight);
}
// In place of the client's return of a pooled vertex buffer to its pool: no entry may claim it any more (now on the
// render thread, through the queue from another), then the client's own runs.
unsigned __attribute__((stdcall)) skin_pool_release_hook(void** buffer_slot) {
    InterlockedIncrement(&lagb_rel_in_flight);
    LAGB_DEBUG_ONLY(debug_hook_entered());
    if (buffer_slot && *buffer_slot) {
        InterlockedIncrement(reinterpret_cast<volatile LONG*>(&lagb_skin_rel[kSkinReleasePooledBuffers]));
        if (on_render_thread()) {
            skin_pooled_buffer_returned(*buffer_slot);
        } else {
            skin_release_queue_push(kSkinPooledBufferReturned, *buffer_slot, nullptr, 0);
        }
    }
    unsigned result = skin_pool_release_original_(buffer_slot);
    InterlockedDecrement(&lagb_rel_in_flight);
    return result;
}
// the two release hooks put in (the model release takes no stack argument, the pool release one); false when
// one could not be (entry_hook reports it)
bool skin_model_release_install() {
    constexpr int kStackArguments = 0;
    if (skin_model_release_hooked_) {
        return true;
    }
    void* trampoline = nullptr;
    if (
        !entry_hook(
            kSkinModelReleaseSignature,
            sizeof(kSkinModelReleaseSignature),
            kSkinReleaseEntryBytes,
            reinterpret_cast<void*>(&skin_model_release_hook),
            kStackArguments,
            true,
            &skin_model_release_function_,
            skin_model_release_saved_,
            &trampoline,
            "mesh release hook")) {
        return false;
    }
    skin_model_release_original_ = reinterpret_cast<SkinModelReleaseFn>(trampoline);
    skin_model_release_hooked_ = true;
    return true;
}
bool skin_pool_release_install() {
    constexpr int kStackArguments = 1;
    if (skin_pool_release_hooked_) {
        return true;
    }
    void* trampoline = nullptr;
    if (
        !entry_hook(
            kSkinPoolReleaseSignature,
            sizeof(kSkinPoolReleaseSignature),
            kSkinReleaseEntryBytes,
            reinterpret_cast<void*>(&skin_pool_release_hook),
            kStackArguments,
            true,
            &skin_pool_release_function_,
            skin_pool_release_saved_,
            &trampoline,
            "pooled buffer release hook")) {
        return false;
    }
    skin_pool_release_original_ = reinterpret_cast<SkinPoolReleaseFn>(trampoline);
    skin_pool_release_hooked_ = true;
    return true;
}
// the trampolines stay mapped: a thread may be inside one
void skin_release_hooks_remove() {
    if (skin_model_release_hooked_) {
        entry_unhook(skin_model_release_function_, skin_model_release_saved_, kSkinReleaseEntryBytes);
        skin_model_release_hooked_ = false;
    }
    if (skin_pool_release_hooked_) {
        entry_unhook(skin_pool_release_function_, skin_pool_release_saved_, kSkinReleaseEntryBytes);
        skin_pool_release_hooked_ = false;
    }
}
// A vertex buffer released for the last time, or one made at a freed one's address (any thread): each part that
// keeps something by the buffer's address lets it go.
void mirror_buffer_gone(void* buffer) {
    mirror_reset(buffer);
    zone_batch_buffer_gone(buffer);
    layer_static_vertices_drop(buffer);
    // the skinning's part on the render thread: the hooks of a buffer's death and making are not known to run there
    // (the counts of `debug releases` tell)
    if (on_render_thread()) {
        skin_buffer_destroyed(buffer);
    } else {
        skin_release_queue_push(kSkinBufferDestroyed, buffer, nullptr, 0);
    }
}
// The handle-pair answers naming a deleted shader go: the handle may be another shader's next. On the render thread,
// as every change to the tables: the client deletes a mesh's shader inside the mesh's release (the mesh object's
// destructor calls DeleteVertexShader), which the worker thread of start-up state 5 can run.
void skin_shader_deleted(DWORD handle) {
    if (on_render_thread()) {
        skin_handle_answers_forget(handle);
    } else {
        skin_release_queue_push(kSkinShaderDeleted, nullptr, nullptr, handle);
    }
}
}  // namespace
