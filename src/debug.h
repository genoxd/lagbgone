// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone debug build only (build.sh debug). A release build compiles neither this file nor debug.inl, and every
// LAGB_DEBUG_ONLY(...) in lagbgone.cpp is nothing there. What it holds may have commas (a table entry).
#define LAGB_DEBUG_ONLY(...) __VA_ARGS__

// The debug commands' switches and requests: the Lua writes them on the add-on's own thread, which runs while every
// game thread runs; the render thread takes them at the frame's start (debug_present), where nothing of what they
// change is in use. A request of one value is one InterlockedExchange; one of several values is written while nothing
// is pending, marked pending, and read by the render thread before it clears the mark.
constexpr LONG kDebugNotAsked = -1;
void debug_skin_comparison_request_take();
void debug_zone_validation_request_take();
void debug_shadow_compare_request_take();
void debug_layer_comparison_request_take();
void debug_zone_programs_request_take(IDirect3DDevice8* d);

void debug_lock(const void* data, UINT size);  // a vertex buffer lock about to be closed
void debug_quad(IDirect3DDevice8* d);  // the client's haze capture quad, before it is drawn
void debug_draw_primitive(IDirect3DDevice8* d, D3DPRIMITIVETYPE t, UINT n);  // a DrawPrimitive, before it is drawn
// a draw from an effect site that passed the layer's blend test, before the layer or the client draws it: counted; true
// = leave it out (`debug particles off`)
bool debug_particle(IDirect3DDevice8* d, D3DPRIMITIVETYPE t, UINT n);
// one of the four draw calls entered: the state calls since the previous draw are set aside for it
void debug_draw_mark();
// a state call about to reach the driver; same = it sets the value the engine's record already holds. Counted; true =
// leave it out (`debug repeats off`)
bool debug_repeat(unsigned short id, unsigned key, bool same);
void debug_apply_state_block(bool known);  // a saved state table about to be applied: does the engine know its content
// around the sprite cut's first look at a texture (its lock and the building of its map), for `debug trimreads`
void debug_trim_read(bool begin);
bool debug_trim_off();  // `debug trim off`: the client's sprite draws are left whole (the measurement's other side)
// the sprite cut left a draw (1 to 12) or a triangle (13) whole: which condition did not hold
void debug_trim_whole(int why);
// a sprite rectangle the trim looked at (a corner and its two edges) and the share of it still drawn
void debug_trim_quad(const float* p00, const float* pu, const float* pv, float kept);
// a sprite draw the cut made from its rectangles, and the visibility tests a flush took from the queue: counted a
// frame for `debug calls`
void debug_trim_cut_draw();
void debug_probe_tests_flushed(unsigned count);
// a GetKeyNameText call of the client's, answered from the key-name cache or passed to the original (cycles: the
// original's time): counted for `debug slowlog`
void debug_key_name_cached();
void debug_key_name_original(unsigned long long cycles);
// a DrawPrimitive of the client's has been entered: noted for `debug sprites`
void debug_sprite(IDirect3DDevice8* d, D3DPRIMITIVETYPE t, UINT start, UINT n);
void debug_sprite_taken();  // the effects layer took that draw
bool debug_layer_none();  // `debug pair2`: this frame every particle is left to the client
// the client's own draw of a particle is about to be made: a measurement (`debug alphacut ...`) may change its alpha
// test, shrink it or let none of its pixels pass; true = it did
bool debug_particle_test_on(IDirect3DDevice8* d);
void debug_particle_test_off(IDirect3DDevice8* d);  // after that draw: the client's values back
// the screen bounding box the layer worked out for one particle draw (-1..1 on both axes), its vertices, kind,
// transform columns and texture
void debug_particle_box(
    float x0,
    float y0,
    float x1,
    float y1,
    const std::uint8_t* verts,
    UINT nv,
    UINT stride,
    D3DPRIMITIVETYPE t,
    const float* wvp,
    IDirect3DBaseTexture8* tex,
    bool additive);
void debug_frame_draw(IDirect3DDevice8* d);  // any draw about to land on the current target
// `debug onecopy on`: a piece of a whole-frame capture does not make the copy stale (one copy for the whole run), for
// a comparison
bool debug_one_copy();
// `debug ringfreeze`: the client's clock is held for this frame (a frame step of next to nothing), so the scene does
// not change
bool debug_freeze();
// `debug oldmap`: the sharing maps a capture's consumers by the quad's frame coordinates end to end
bool debug_old_region();
void debug_frame_full(IDirect3DDevice8* d);  // the frame dump is being written: the frame at its own size as well
void debug_composite(IDirect3DDevice8* d);  // the effects layer about to paint onto the client's target (layer_paint)
void debug_present(IDirect3DDevice8* d);  // the frame's end
// one of our hooks has been entered (HookGuard); ret: where it returns to; frame: its stack frame
void debug_hook_in(void* ret, void* frame);
// one of our hooks on a client function has been entered (EntryGuard); ret: where it returns to
void debug_entry_in(void* ret);
void debug_sites_remove();  // the unload: the call sites `debug sites` re-pointed go back to the client's own targets
void debug_entry_out();  // and is about to return
void debug_hook_out(unsigned short id);  // and is about to return; id: its trace id
// a haze run ended: the pass drew it or left it to the fan batch; its steps, and how many of them ran in the client
void debug_haze_run(bool taken, int steps, int ran);
// the hook on the client's haze function compared a call (its HazeInputs, the device's CaptureBatchState) with the open
// run's first step
void debug_haze_step(IDirect3DDevice8* d, bool same, const void* inputs, const void* states);
void debug_haze_call(void* elem);  // the client called its haze function for an element (the hook on it is installed)
void debug_haze_call_end(bool skipped);  // the hook is done with that call: skipped, or run in the client
// a run the pass draws: its steps and its two patch constants (c28.z, c28.w)
void debug_haze_need(int steps, float per_hop, float line_end);
// the pass has just drawn a run (R still holds it)
void debug_haze_drawn(IDirect3DDevice8* d, const float (*c)[4], int count);
void debug_haze_made();  // the pass has just made its two targets
void debug_pass_time(bool begin);  // around the pass's own draws for a run
// `debug hazeverify`: a step the hook is about to skip; true makes it run in the client instead
bool debug_haze_verify(unsigned char alpha);
void debug_haze_fan_added();  // a client's fan has just gone into the fan batch

// `rtcensus` (debug_rt_census.inl): the render targets of one frame, their sizes and the draws on each
enum DebugCensusDraw {
    kDebugCensusDrawPrimitive,
    kDebugCensusDrawIndexedPrimitive,
    kDebugCensusDrawPrimitiveUserPointer,
    kDebugCensusDrawIndexedPrimitiveUserPointer
};
void debug_census_draw(DebugCensusDraw call, UINT primitives);  // one of the client's draws, on the current target
// one of the client's draws that is drawn, by the client's path or the add-on's: counted for `debug sprites`
void debug_draw_counted(DebugCensusDraw call, UINT primitives);
// the client's switch of render target; layer_held_draws: the effects layer held draws when the switch came
void debug_census_switch(IDirect3DSurface8* target, bool layer_held_draws);
void debug_census_layer_draw();  // the effects layer has drawn one of the draws it holds
// the layer has just gone onto the frame before a switch (layer_paint_before_switch)
void debug_census_early_composite();
void debug_census_layer_end();  // the layer's end of frame (layer_frame_end), before its last paint onto the frame
void debug_census_frame_end();  // Present: a frame being recorded is written out, a frame asked for begins

// `hooks count` (debug_count_only.inl): every device hook removed but a frame counter on Present
bool debug_count_only_on();
// count-only mode off and the Present slot given back; false: another hook sits over the counter, the mode stays on
bool debug_count_only_undo();
// the full device hooks are back: the cursor feature count-only mode switched off is switched on again
void debug_count_only_cursor_back();

// `pol mask N` (debug_pol_mask.inl): the mask's bits that are not hooks of tick_hooks_install's list
enum DebugPolMaskBit {
    kDebugPolMaskPolJobRetries = 0,
    kDebugPolMaskLobbyTick = 1,
    kDebugPolMaskFirstTickHook = 2,
    kDebugPolMaskTruncationStubs = 17,
    kDebugPolMaskTagGate = 18
};
bool debug_pol_mask_leaves_out(int bit);  // true: the next `pol on` leaves out the hook of this bit
bool debug_pol_mask_leaves_out_tick_hook(int position);  // the same for the hook at this position of the list

// `trace on|off` (debug_trace.inl), the crash trace: each traced call writes one event into a ring in a mapped file
// that outlives the process (lagbgone_trace.bin). id: the call's trace id; a, b: two of its values. On or off, a
// hook's first trace call gives the hook its trace id.
extern unsigned short current_hook_id_;  // the trace id of the hook running now: 0 until its first trace call
// the crash trace's ids that are not a device method's slot
enum DebugTraceId {
    kTraceDrawPrimitiveReturned = 170,  // DrawPrimitive returned (its result)
    kTraceDrawIndexedPrimitiveReturned = 171,  // DrawIndexedPrimitive returned (its result)
    kTraceVertexBufferLock = 200,
    kTraceVertexBufferUnlock = 201,
    kTraceVertexBufferRelease = 202,
    kTraceIndexBufferRelease = 203,
    kTraceIndexBufferLock = 204,
    kTraceVertexBufferUnlockUpload = 205,  // the upload of a vertex buffer unlock (offset, size)
    kTraceProbeReadBack = 210,  // the probe read-back (probe_readback_hook)
    kTraceProbeTest = 211,  // the probe test (probe_test_hook)
    kTraceFlushProbesBegin = 220,  // probe_pass_flush begins (the pending count)
    kTraceFlushProbesClipped = 221,  // its clipped items and rounds
    kTraceFlushProbesScratch = 222,  // its scratch target and world depth
    kTraceFlushProbesClientTarget = 223,  // the client's target and depth surface it binds again
    kTraceFlushProbesFallback = 224,  // its fallback probes
    kTraceFlushProbesEndScene = 225,  // its EndScene
    kTraceFlushProbesApplyStateBlock = 226,  // its ApplyStateBlock
    kTraceFlushProbesDone = 227,  // it is done
    kTraceFlushProbesCaptureStateBlock = 228,  // its CaptureStateBlock
    kTraceChooseTransformRoutine = 230  // the ChooseTransformRoutine hook
};
inline void trace(unsigned short id, unsigned int a = 0, unsigned int b = 0);
// the device's CreateVertexShader, hooked only in a debug build (hooks_table.cpp): the trace records its calls
HRESULT __stdcall debug_create_vertex_shader_hook(
    IDirect3DDevice8* d, const DWORD* decl, const DWORD* fn, DWORD* handle, DWORD usage);

// `cpu on|off` (debug_cpu.inl), the hook-time accounting: processor cycles summed since the load, read by the frame
// breakdowns of debug_frame.inl and debug_calls.inl, which `debug frames` and `debug calls` report. tsc() reads
// the cycle counter only while `cpu` is on and gives 0 while it is off, so the sums of cycles and frames stand still
// then; the counts of calls go on.
constexpr int kDebugHookIds = 256;  // the trace ids a hook can have: trace keeps the low 8 bits of the id
constexpr int kDebugCpuPositions = 21;
inline unsigned long long time_stamp_counter();
extern "C" unsigned long long lagb_cpu[kDebugCpuPositions];  // by DebugCpuPosition
// what lagb_cpu holds, by position
enum DebugCpuPosition {
    kDebugCpuFrameCycles = 0,  // Present to Present
    kDebugCpuFrames = 1,  // the frames those cycles span
    kDebugCpuSkinnedDraws = 2,  // skin_mesh_draw for a skinned draw
    kDebugCpuProbeFlush = 3,  // probe_pass_flush at Present
    kDebugCpuZoneRecord = 4,  // the zone batcher recording a draw (zone_batch_try)
    kDebugCpuZoneFlush = 5,  // the zone batcher's flush (zone_batch_flush), its draws included
    kDebugCpuStateSetOriginals = 6,  // the driver's SetRenderState, SetTexture and SetTextureStageState
    kDebugCpuStateSetCalls = 7,
    kDebugCpuConstantSetOriginals = 8,  // the driver's SetVertexShaderConstant
    kDebugCpuConstantSetCalls = 9,
    kDebugCpuDrawPrimitiveOriginals = 10,  // the driver's DrawPrimitive
    kDebugCpuDrawPrimitiveCalls = 11,
    kDebugCpuDrawIndexedPrimitiveOriginals = 12,  // DrawIndexedPrimitive passed on by h_DrawIndexedPrimitive
    kDebugCpuDrawIndexedPrimitiveCalls = 13,
    kDebugCpuPresentOriginal = 14,  // the driver's Present
    kDebugCpuProbeCopies = 15,  // the probe atlas copied to system memory (CopyRects)
    kDebugCpuProbeRead = 16,  // the lock of the staging surface of probe_lag_ frames ago (probe_pass_read)
    kDebugCpuProbeCopiesAtBeginScene = 17,  // the pending probe copies, made at the frame's first BeginScene
    kDebugCpuRecordRefresh = 18,  // cache_refresh after a state block the engine does not know (ApplyStateBlock)
    kDebugCpuRecordRefreshCalls = 19,
    kDebugCpuApplyStateBlockOriginal = 20  // the driver's ApplyStateBlock
};
// What a debug build's HookGuard keeps for its hook: its cycles go to lagb_hook_cyc under the trace id its first trace
// call gives it; a hook inside another (a buffer lock inside a flush) gives the outer one its id back when it returns.
struct DebugHookAccount {
    unsigned long long start;  // tsc() at the hook's entry
    unsigned short outer_id;  // current_hook_id_ at the hook's entry
};
inline void debug_hook_account_begin(DebugHookAccount& account);  // the hook entered: no id yet, its start taken
// returning: its cycles under its id, outer id back
inline void debug_hook_account_end(const DebugHookAccount& account);
void debug_cpu_count_frame();  // Present: the cycles since the previous Present and one more frame

// `skin validate on|off` (debug_skin_validate.inl): while on, the add-on refreshes its meshes with the skinning off
// too, the client skins every mesh on the processor as it does without the add-on, and each vertex the client writes is
// compared with the add-on's own reading of the mesh
extern "C" int lagb_skin_validate;  // 1 while on
// `skin unreproduced on|off` (debug_skin_validate.inl): while on, skin_draw_exact judges every skinned draw one the
// shader does not reproduce, so the claims' marks, the nearest program and a mark's end run in the game
extern "C" int lagb_skin_all_unreproduced;  // 1 while on
// the end of a refresh of a mesh the add-on has built (skin_mesh_refresh): with the validation on, the client's own
// skinning runs and what it writes is compared. resource: the client's mesh resource; mesh: its SkinMesh; positions,
// mirrored_positions: the position buffers of its two variants; palette: the client's bone matrices
void debug_skin_validate_refresh(
    void* resource, void* mesh, void* positions, void* mirrored_positions, const float* palette);
// a variant (its SkinMeshVariant) has its vertices (what malloc gave) in its buffer: the validation keeps them
void debug_skin_keep_vertices(void* variant, void* vertices);
void debug_skin_free_vertices(void* variant);  // the variant's buffer goes: the vertices kept for it go with it

// `skin ab <mode> [mask] [filter]` (debug_skin_ab.inl), the pixel comparison: with the validation on and the skinning
// off, one actor draw a frame is drawn by the client's own path and by the skinning shader, and the pictures compared
// a draw h_DrawIndexedPrimitive is about to make: true when the comparison has taken it, drawn both ways, and the hook
// returns
bool debug_skin_comparison_draw(IDirect3DDevice8* d, D3DPRIMITIVETYPE t, UINT mi, UINT nv, UINT si, UINT n);
void debug_skin_comparison_frame_end();  // Present: the next frame compares the next draw along
void debug_skin_comparison_mesh_seen(void* resource);  // the refresh hook has been called for this mesh resource
void debug_skin_comparison_mesh_released(void* resource);  // the client has released this mesh resource

// the skinning's resources are released (skin_meshes_release: a reset, the unload): the two copies of the frame the
// pixel comparisons read back (debug_frame_copies.inl) go with them, and the shadow mask comparison's two copies of the
// mask
void debug_frame_copies_release();

// `debug releases` (debug_release_checks.inl): what still names one of the add-on's device objects when it gives it up
void debug_glow_given_up();  // glow_release is about to give up the glow's textures
// glow_ring has drawn: the client's draws with stage 0 as it left it are counted from here
void debug_glow_ring_drawn();
void debug_stage_texture_set(DWORD stage);  // h_SetTexture has set the texture of a stage on the device
void debug_glow_watch_draw();  // a draw of the client's is about to be made (debug_draw_mark)
void debug_skin_release_begins();  // skin_meshes_release is about to give up the skinning's buffers and shaders
// where the skinning gives up a buffer of its own
enum DebugSkinPlace {
    // skin_meshes_release: every buffer (a device reset, the unload, a release queue that overflowed)
    kDebugSkinGpuRelease,
    kDebugSkinGpuDrop,  // skin_mesh_drop: one mesh's buffers
    kDebugSkinPlaces
};
// a buffer of the skinning's is about to be handed back from (skin_buffer_unbind)
void debug_skin_buffer_before_unbind(DebugSkinPlace place, IDirect3DVertexBuffer8* buffer);
void debug_skin_buffer_given_up(DebugSkinPlace place, IDirect3DVertexBuffer8* buffer);  // and is about to be released
// a shadow-mask record is about to be replayed: forgotten (its slot dropped), the slot's state and buffer now, and the
// buffer the record was made with
void debug_shadow_record_replayed(
    bool forgotten, bool slot_valid, const IDirect3DVertexBuffer8* buffer_now, const IDirect3DVertexBuffer8* recorded);
// `shadowbatch compare` (debug_shadow_compare.inl), at the shadow batcher's moments: a switch (true: the comparison
// makes it, shadow_batch_switch lets it through); whether a session is being compared (its clear, viewports and draws
// are made as well as recorded); a draw in the mask the recorder could not take; the replay (true: the comparison has
// made it and compared); the frame's end (shadow_batch_reset); the copies of the mask given up (with the frame's
// copies)
bool debug_shadow_compare_switch(IDirect3DDevice8* device, IDirect3DSurface8* target, IDirect3DSurface8* depth_stencil);
bool debug_shadow_compare_live();
void debug_shadow_compare_left_out();
bool debug_shadow_compare_replay(IDirect3DDevice8* device, int why);
void debug_shadow_compare_frame_end();
void debug_shadow_compare_release();
// the events whose thread is noted
enum DebugThreadEvent {
    // a vertex or index buffer's last reference released (h_VertexBufferRelease, h_IndexBufferRelease)
    kDebugBufferDeath,
    kDebugBufferCreation,  // a vertex or index buffer created (h_CreateVertexBuffer, h_CreateIndexBuffer)
    kDebugMeshRefresh,  // the refresh of a skinned mesh (skin_refresh_hook)
    // a vertex or index buffer's Lock (h_VertexBufferLock, h_IndexBufferLock): its first makes the buffer's mirror
    kDebugBufferLock,
    kDebugBufferUnlock,  // a vertex or index buffer's Unlock (h_VertexBufferUnlock, h_IndexBufferUnlock)
    kDebugThreadEvents
};
void debug_thread_event(DebugThreadEvent event);  // one such event, on the calling thread
// the unload's teardown is asked (at Present, or by the unload thread's last resort); claimed: this call does it
void debug_teardown_asked(bool claimed);
void debug_teardown_releasing(bool releasing);  // the teardown starts, or has ended, giving up the add-on's objects
void debug_teardown_unhooked();  // every hook and patch of the add-on's is out
void debug_teardown_kept_objects();  // the last resort kept the objects: a thread was still in a hook after the wait
void debug_hook_entered();  // a hook of the add-on's is entered (HookGuard, EntryGuard, the model-release hooks)
// `debug unload hold`: true when this frame was kept out of the add-on until the teardown was done; it then goes
// straight to the device
bool debug_present_held();
// the frame after the teardown's request is parked at Present, unless on this thread, until the hold is released
void debug_unload_hold_arm();
void debug_unload_hold_release();
void debug_teardown_text(char* text, std::size_t size);  // the unload's counts, for `debug releases` and `debug unload`
// `debug overflow`: the release queue marked overflowed; returns the count
unsigned int debug_release_queue_overflow_set();
void debug_releases_text(char* text, std::size_t size);  // the counts, for `debug releases`

// `zonebatch validate on|off` (debug_zone_validate.inl): while on, a run of zone draws begins on a frame cleared to a
// key colour and the client draws the run's draws onto it (any other DrawPrimitive while the run is open is left out,
// an indexed draw ends the run); at the run's flush that frame is copied, cleared again, the batcher's groups are drawn
// and copied, and the two copies compared pixel by pixel
extern "C" int lagb_zonebatch_validate;  // 1 while on
bool debug_zone_run_validated();  // the open run of zone draws is under the validation
void debug_zone_validate_run_begin(IDirect3DDevice8* d);  // a run begins: under the validation on a cleared frame
// a draw zone_batch_record has recorded: true when the validation leaves it to the client as well
bool debug_zone_validate_passes_draw();
// the flush of a run is about to draw its groups: true when the validation has drawn them, between its two copies
bool debug_zone_validate_draw(IDirect3DDevice8* d);

// `zonebatch mode N` and `zonebatch pick N` (debug_zone_diagnosis.inl), the zone batcher's diagnosis bits
// a draw zone_batch_record has just counted as seen: true when single-draw validation (mode 8) leaves it to the
// client
bool debug_zone_single_draw_leaves_out();
// a blended draw zone_batch_record looks at: true when mode 4 leaves it to the client (counted as not recognised)
bool debug_zone_blended_left_out();
// the last word of a draw's group key: the draw's number under mode 1, else 0
unsigned int debug_zone_own_group_word();
// a group's state about to be applied (zone_batch_apply_state; group: its ZoneBatchGroup): true when mode 16 has
// applied every entry
bool debug_zone_apply_every_state(
    IDirect3DDevice8* d,
    const void* group,
    DWORD* render_state_now,
    DWORD (*tss_now)[32],
    IDirect3DBaseTexture8** tex_now);
void debug_zone_restore_every_state(IDirect3DDevice8* d);  // the flush puts the client's state back: mode 16 all of it
void debug_zone_single_draw_frame_end();  // zone_batch_frame_end: single-draw validation moves on to its next draw
void debug_zone_memory_frame_end();  // zone_batch_frame_end: lagb_zone_batch_memory read from the chunks and the ring

// `fx ab [on|off|copies|ffdraw|vsonly]` and `fx abrr N` (debug_fx_ab.inl), the effects layer's per-draw comparison:
// a draw the layer has accepted is drawn by the client's path and by the layer onto copies of the frame, and the two
// compared; the client then draws it itself
// a draw layer_draw has accepted (record: its Fx3Rec; start: its first vertex): true when the comparison has taken it
bool debug_layer_comparison_takes_draw(IDirect3DDevice8* d, void* record, UINT start);
// the layer's shaders are released (layer_shaders_release): the comparison's frame copies go too
void debug_layer_comparison_release();
void debug_layer_comparison_frame_end();  // layer_frame_end: the accepted draws are numbered from 0 again

// `fx range LO HI` (debug_fx_range.inl): only the draws layer_draw looks at that are numbered LO to HI-1 take the layer
// a draw layer_draw looks at: true when it is outside the range (the client draws it)
bool debug_effect_range_leaves_out();
void debug_effect_range_frame_end();  // layer_frame_end: the draws are numbered from 0 again

// `fx census` and `fx show` (debug_fx_census.inl): the matched draws of one frame recorded by key
// h_DrawPrimitive passes it to the client
void debug_effect_census_draw(IDirect3DDevice8* d, D3DPRIMITIVETYPE t, UINT start, UINT n);
// layer_draw looks at it: recorded, tagged
void debug_effect_census_layer_draw(IDirect3DDevice8* d, UINT start, UINT n);
void debug_effect_census_layer_took();  // layer_draw has accepted the draw recorded last
// Present: the frame recorded is written into lagb_fx_text, a frame asked for begins
void debug_effect_census_frame_end();

// `fx bias N` and `fx rbias N` (debug_fx_depth_tolerance.inl): the layer's two depth tolerances set by hand
void debug_effect_depth_tolerances(float* constants);  // a layer draw's constants c5 to c9: the two put in (c7.x, c8.w)

// `fx dump` (debug_fx_dump.inl): the layer's buffer read back at a composite
void debug_effect_dump_count_draw();  // layer_draw_issue has drawn into the layer
void debug_effect_dump(IDirect3DDevice8* d);  // layer_paint is about to paint: read back when asked for

// `fx frame` (debug_frame_dump.inl): the frame written as pictures at Present, when lagb_frame_dump asks for it
void debug_frame_dump(IDirect3DDevice8* d);

// `fx rect check N` (debug_fx_rect_check.inl): the next N rectangle paints read the layer's buffer back first and count
// the texels with content outside the rectangle
// a paint over u0..u1, v0..v1
void debug_effect_rectangle_check(IDirect3DDevice8* d, float u0, float u1, float v0, float v1);

// the engine functions only a debug build has, added to the engine's table by luaopen__lagbgone (debug_lua.inl)
extern const luaL_Reg debug_functions_[];
