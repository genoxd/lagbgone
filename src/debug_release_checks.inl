// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- `debug releases`: what still names one of the add-on's device objects when the add-on gives it up ----
// d8vk and DXVK keep a reference of their own on whatever is bound, so an object the add-on releases while it is bound
// lives on until the device lets go of it; a bind afterwards of the add-on's record of it (the state cache, a copy of
// it) hands the device a freed object. Counted here, cumulative since the load.
// The avatar glow: each glow_release that gives up textures, and whether the state cache or a device stage still named
// one of them; and after each ring of the glow, the client's draws made with stage 0 as the ring left it, whatever the
// ring left there is what such a draw samples.
// The skinning: each skin_meshes_release, whether the device's vertex shader was then one of the skinning's, and for
// each buffer it or skin_mesh_drop gives up whether the state cache's stream 0 or the bound-buffer note named it, or
// the device's stream 0 held it. `debug overflow` marks the release queue overflowed, as a releasing thread does when
// the queue cannot get memory for its release: the next Present runs skin_meshes_release. The shadow-mask records
// replayed from a mesh slot whose buffer is no longer the one recorded (the slot dropped and built again since), and
// those skipped because their slot was dropped. And which thread the game's buffer deaths, creations, locks and unlocks
// and its mesh refreshes come from: the drawing thread, another, or not known yet (before the first Present).
// The unload: who asked for the teardown and whether it was claimed already, the hooks entered from another thread
// than the tearing-down one while the objects were given up and after every hook was out, and the frames that
// `debug unload hold` parked at Present while the unload ran on its own thread.
namespace {
volatile LONG debug_teardowns_by_present_ = 0;  // teardowns asked on the drawing thread
volatile LONG debug_teardowns_elsewhere_ = 0;  // asked on another thread: the unload's last resort
volatile LONG debug_teardowns_refused_ = 0;  // of all those, found claimed already
volatile LONG debug_teardown_objects_kept_ = 0;  // last resorts that kept the objects: a thread still in a hook
volatile LONG debug_entries_while_releasing_ = 0;  // hooks entered from another thread while the objects were given up
volatile LONG debug_entries_after_unhook_ = 0;  // hooks entered from another thread after every hook was out
volatile bool debug_releasing_ = false;
volatile bool debug_unhooked_ = false;
volatile DWORD debug_teardown_thread_ = 0;  // the thread that claimed the teardown
volatile bool debug_hold_armed_ = false;
DWORD debug_hold_thread_ = 0;  // the thread the unload runs on under `debug unload hold`: never held itself
unsigned int debug_frames_held_ = 0;
// the device stages asked what they hold: the client binds stages 0 and 1 (the comment at cache_refresh)
constexpr DWORD kDebugDeviceStagesAsked = 2;
struct DebugGlowReleases {
    unsigned int given_up;  // glow_release calls that gave up at least one texture
    unsigned int named_by_cache;  // of those, a stage of the state cache still named one of the textures
    unsigned int bound_on_device;  // of those, stage 0 or 1 of the device still held one
    unsigned int rings;  // rings drawn by glow_ring, each starting a watch of stage 0
    unsigned int draws_as_left;  // the client's draws made while stage 0 was as a ring left it
    unsigned int rings_followed_by_such_draws;  // rings after which at least one such draw came
    unsigned int watches_ended_by_stage_set;  // stage 0 set (h_SetTexture) before any draw
    unsigned int watches_ended_otherwise;  // stage 0 changed in the cache without such a set (a state block)
};
DebugGlowReleases debug_glow_releases_ = {};
struct DebugSkinReleases {
    unsigned int releases;  // skin_meshes_release calls
    unsigned int shader_bound;  // of those, the device's vertex shader was one of the skinning's
    unsigned int overflows_set;  // `debug overflow`
    unsigned int records_from_rebuilt_slots;  // shadow-mask records replayed with a buffer not the one recorded
    unsigned int records_forgotten;  // shadow-mask records skipped because their slot was dropped
};
DebugSkinReleases debug_skin_releases_ = {};
// the buffers given up at one place (DebugSkinPlace)
struct DebugSkinGivenUp {
    unsigned int buffers;  // buffers given up
    unsigned int named_before_unbind;  // of those, named by the cache or the note before skin_buffer_unbind ran
    unsigned int named_when_given_up;  // named by the cache or the note right before the Release
    unsigned int held_when_given_up;  // held by the device's stream 0 right before the Release
};
DebugSkinGivenUp debug_skin_given_up_[kDebugSkinPlaces] = {};
// by DebugThreadEvent: every event, those on another thread than the drawing thread, those before it was known
volatile LONG debug_thread_events_[kDebugThreadEvents] = {};
volatile LONG debug_thread_events_elsewhere_[kDebugThreadEvents] = {};
volatile LONG debug_thread_events_unknown_[kDebugThreadEvents] = {};
bool debug_glow_watching_ = false;  // a ring has been drawn and stage 0 is as it left it
bool debug_glow_watch_counted_ = false;  // this watch has counted a draw
bool debug_glow_left_known_ = false;  // the state cache knew stage 0 when the ring ended
IDirect3DBaseTexture8* debug_glow_left_ = nullptr;  // stage 0 by the state cache when the ring ended
// a stage of the state cache names the texture
bool debug_cache_names(const IDirect3DBaseTexture8* texture) {
    for (DWORD stage = 0; stage < kStateCacheStages; ++stage) {
        if (cache_.texture_known[stage] && cache_.textures[stage] == texture) {
            return true;
        }
    }
    return false;
}
// a stage of the device the client binds holds the texture
bool debug_device_holds(const IDirect3DBaseTexture8* texture) {
    bool held = false;
    for (DWORD stage = 0; stage < kDebugDeviceStagesAsked && device_; ++stage) {
        IDirect3DBaseTexture8* bound = nullptr;
        if (SUCCEEDED(device_->GetTexture(stage, &bound)) && bound) {
            held = held || bound == texture;
            bound->Release();
        }
    }
    return held;
}
// the state cache's stream 0 or the bound-buffer note names the buffer
bool debug_skin_notes_name(const IDirect3DVertexBuffer8* buffer) {
    return skin_vertex_buffer_bound_ == buffer || (cache_.stream_known[0] && cache_.stream_buffers[0] == buffer);
}
// the device's stream 0 holds the buffer. The reference GetStreamSource adds is given back through the original
// Release, not the hook: a buffer the device held alone would otherwise reach mirror_buffer_gone from here
bool debug_device_stream_holds(const IDirect3DVertexBuffer8* buffer) {
    IDirect3DVertexBuffer8* bound = nullptr;
    UINT stride = 0;
    if (!device_ || FAILED(device_->GetStreamSource(0, &bound, &stride)) || !bound) {
        return false;
    }
    const bool held = bound == buffer;
    if (vertex_buffer_release_original_) {
        reinterpret_cast<BufferReleaseFn>(vertex_buffer_release_original_)(bound);
    } else {
        bound->Release();
    }
    return held;
}
}  // namespace

void debug_glow_given_up() {
    bool any = false, cached = false, bound = false;
    for (IDirect3DTexture8* texture : glow_textures_) {
        if (!texture) {
            continue;
        }
        any = true;
        cached = cached || debug_cache_names(texture);
        bound = bound || debug_device_holds(texture);
    }
    if (!any) {
        return;
    }
    ++debug_glow_releases_.given_up;
    if (cached) {
        ++debug_glow_releases_.named_by_cache;
    }
    if (bound) {
        ++debug_glow_releases_.bound_on_device;
    }
}
void debug_glow_ring_drawn() {
    ++debug_glow_releases_.rings;
    debug_glow_watching_ = true;
    debug_glow_watch_counted_ = false;
    debug_glow_left_known_ = cache_.texture_known[0];
    debug_glow_left_ = cache_.texture_known[0] ? cache_.textures[0] : nullptr;
}
void debug_stage_texture_set(DWORD stage) {
    if (stage == 0 && debug_glow_watching_) {
        debug_glow_watching_ = false;
        ++debug_glow_releases_.watches_ended_by_stage_set;
    }
}
void debug_glow_watch_draw() {
    if (!debug_glow_watching_) {
        return;
    }
    const bool as_left = cache_.texture_known[0] == debug_glow_left_known_
        && (!cache_.texture_known[0] || cache_.textures[0] == debug_glow_left_);
    if (!as_left) {
        debug_glow_watching_ = false;
        ++debug_glow_releases_.watches_ended_otherwise;
        return;
    }
    ++debug_glow_releases_.draws_as_left;
    if (!debug_glow_watch_counted_) {
        debug_glow_watch_counted_ = true;
        ++debug_glow_releases_.rings_followed_by_such_draws;
    }
}
void debug_skin_release_begins() {
    ++debug_skin_releases_.releases;
    DWORD shader = 0;
    if (!device_ || FAILED(device_->GetVertexShader(&shader))) {
        return;
    }
    for (int k = 0; k < skin_shader_variant_count_; ++k) {
        if (skin_shader_variants_[k].handle && skin_shader_variants_[k].handle == shader) {
            ++debug_skin_releases_.shader_bound;
            return;
        }
    }
}
void debug_skin_buffer_before_unbind(DebugSkinPlace place, IDirect3DVertexBuffer8* buffer) {
    if (debug_skin_notes_name(buffer)) {
        ++debug_skin_given_up_[place].named_before_unbind;
    }
}
void debug_skin_buffer_given_up(DebugSkinPlace place, IDirect3DVertexBuffer8* buffer) {
    DebugSkinGivenUp& counts = debug_skin_given_up_[place];
    ++counts.buffers;
    if (debug_skin_notes_name(buffer)) {
        ++counts.named_when_given_up;
    }
    if (debug_device_stream_holds(buffer)) {
        ++counts.held_when_given_up;
    }
}
void debug_shadow_record_replayed(
    bool forgotten, bool slot_valid, const IDirect3DVertexBuffer8* buffer_now, const IDirect3DVertexBuffer8* recorded) {
    if (forgotten) {
        ++debug_skin_releases_.records_forgotten;
    } else if (slot_valid && buffer_now && buffer_now != recorded) {
        ++debug_skin_releases_.records_from_rebuilt_slots;
    }
}
void debug_thread_event(DebugThreadEvent event) {
    InterlockedIncrement(&debug_thread_events_[event]);
    if (!lagb_render_tid) {
        InterlockedIncrement(&debug_thread_events_unknown_[event]);
    } else if (GetCurrentThreadId() != lagb_render_tid) {
        InterlockedIncrement(&debug_thread_events_elsewhere_[event]);
    }
}
void debug_teardown_asked(bool claimed) {
    InterlockedIncrement(
        GetCurrentThreadId() == lagb_render_tid ? &debug_teardowns_by_present_ : &debug_teardowns_elsewhere_);
    if (!claimed) {
        InterlockedIncrement(&debug_teardowns_refused_);
        return;
    }
    debug_teardown_thread_ = GetCurrentThreadId();
}
void debug_teardown_releasing(bool releasing) {
    debug_releasing_ = releasing;
}
void debug_teardown_unhooked() {
    debug_unhooked_ = true;
    // the client's animation mode back, as `skin mode` found it
    debug_skin_animation_mode_back();
}
void debug_teardown_kept_objects() {
    InterlockedIncrement(&debug_teardown_objects_kept_);
}
void debug_hook_entered() {
    if ((!debug_releasing_ && !debug_unhooked_) || GetCurrentThreadId() == debug_teardown_thread_) {
        return;
    }
    if (debug_releasing_) {
        InterlockedIncrement(&debug_entries_while_releasing_);
    }
    if (debug_unhooked_) {
        InterlockedIncrement(&debug_entries_after_unhook_);
    }
}
// A debug build only. `debug unload hold` does to the render thread what a console `lua unload` does to the thread
// that runs it: the frame that comes after the teardown's request is parked at the entry of Present, outside every hook
// and their count, until the unload has returned (debug_unload_hold_release), so that the unload's own thread makes
// the teardown with nothing drawing. The frame then goes straight to the device when the teardown is done, and into
// the add-on, which makes the teardown, when the unload left it asked.
bool debug_present_held() {
    if (!debug_hold_armed_ || !lagb_teardown_req || GetCurrentThreadId() == debug_hold_thread_) {
        return false;
    }
    ++debug_frames_held_;
    while (debug_hold_armed_) {
        Sleep(1);
    }
    return lagb_teardown_done != 0;
}
void debug_unload_hold_arm() {
    debug_hold_thread_ = GetCurrentThreadId();
    debug_hold_armed_ = true;
}
void debug_unload_hold_release() {
    debug_hold_armed_ = false;
}
void debug_teardown_text(char* text, std::size_t size) {
    snprintf(
        text,
        size,
        "The unload: teardowns asked on the drawing thread %ld and on another thread %ld, of them refused as "
            "claimed already %ld; last resorts that kept the objects for a thread still in a hook %ld; hooks "
            "entered from another thread than the tearing-down one while the objects were given up %ld, after "
            "every hook was out %ld; frames parked by `debug unload hold` %u; torn down: %s",
        debug_teardowns_by_present_,
        debug_teardowns_elsewhere_,
        debug_teardowns_refused_,
        debug_teardown_objects_kept_,
        debug_entries_while_releasing_,
        debug_entries_after_unhook_,
        debug_frames_held_,
        lagb_teardown_done ? "yes" : "no");
}
unsigned int debug_release_queue_overflow_set() {
    InterlockedExchange(&skin_release_overflow_, 1);
    return ++debug_skin_releases_.overflows_set;
}
void debug_releases_text(char* text, std::size_t size) {
    const DebugGlowReleases& g = debug_glow_releases_;
    const DebugSkinReleases& s = debug_skin_releases_;
    const DebugSkinGivenUp& r = debug_skin_given_up_[kDebugSkinGpuRelease];
    const DebugSkinGivenUp& d = debug_skin_given_up_[kDebugSkinGpuDrop];
    const int used = snprintf(
        text,
        size,
        "releases since the load. The glow: textures given up %u times, named by the state cache then %u, "
            "bound on the device then %u; rings %u, the client's draws made with stage 0 as a ring left it %u "
            "(after %u rings), watches ended by a stage-0 set %u, by another change %u. "
            "The skinning: gpu_release %u times, the device's vertex shader one of the skinning's then %u; "
            "buffers given up by gpu_release %u and by gpu_drop %u; named by the state cache's stream 0 or the "
            "bound-buffer note before the unbind %u and %u, when given up %u and %u; held by the device's stream "
            "0 when given up %u and %u; overflows set %u; shadow-mask records replayed from a rebuilt slot %u, "
            "skipped as their slot was dropped %u. Off the drawing thread (before its first Present): buffer "
            "deaths %ld of %ld (%ld), buffer creations %ld of %ld "
            "(%ld), mesh refreshes %ld of %ld (%ld), buffer locks %ld "
            "of %ld (%ld), buffer unlocks %ld of %ld (%ld). ",
        g.given_up,
        g.named_by_cache,
        g.bound_on_device,
        g.rings,
        g.draws_as_left,
        g.rings_followed_by_such_draws,
        g.watches_ended_by_stage_set,
        g.watches_ended_otherwise,
        s.releases,
        s.shader_bound,
        r.buffers,
        d.buffers,
        r.named_before_unbind,
        d.named_before_unbind,
        r.named_when_given_up,
        d.named_when_given_up,
        r.held_when_given_up,
        d.held_when_given_up,
        s.overflows_set,
        s.records_from_rebuilt_slots,
        s.records_forgotten,
        debug_thread_events_elsewhere_[kDebugBufferDeath],
        debug_thread_events_[kDebugBufferDeath],
        debug_thread_events_unknown_[kDebugBufferDeath],
        debug_thread_events_elsewhere_[kDebugBufferCreation],
        debug_thread_events_[kDebugBufferCreation],
        debug_thread_events_unknown_[kDebugBufferCreation],
        debug_thread_events_elsewhere_[kDebugMeshRefresh],
        debug_thread_events_[kDebugMeshRefresh],
        debug_thread_events_unknown_[kDebugMeshRefresh],
        debug_thread_events_elsewhere_[kDebugBufferLock],
        debug_thread_events_[kDebugBufferLock],
        debug_thread_events_unknown_[kDebugBufferLock],
        debug_thread_events_elsewhere_[kDebugBufferUnlock],
        debug_thread_events_[kDebugBufferUnlock],
        debug_thread_events_unknown_[kDebugBufferUnlock]);
    if (used > 0 && static_cast<std::size_t>(used) < size) {
        debug_teardown_text(text + used, size - used);
    }
}
