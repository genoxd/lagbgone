// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone, the core: the device hooks, the state cache, the buffer mirrors, the engine's start and unload, patching
// the client and the shader assembler, as the other parts may use them, and the growing table and array (growing.h).
#ifndef LAGB_CORE_H
#define LAGB_CORE_H
#include "engine.h"
#include "growing.h"

namespace {
// ---- the threads ----------------------------------------------------------------------------------------------------
// The calling thread's id as Windows keeps it in the thread's TEB (ClientId.UniqueThread), read without a call, as
// GetCurrentThreadId reads it (`mov eax, fs:[0x18]; mov eax, [eax+0x24]`). Written as the instruction: the headers'
// __readfsdword draws -Warray-bounds.
constexpr unsigned long kThreadIdTebOffset = 0x24;
__attribute__((always_inline)) inline DWORD current_thread_id() {
    DWORD thread_id;
    asm("movl %%fs:%c1, %0" : "=r"(thread_id) : "i"(kThreadIdTebOffset));
    return thread_id;
}
// The engine's one thread test: the caller runs on the render thread, the one Present last ran on (lagb_render_tid).
// False before the first Present, when lagb_render_tid is 0, which is no thread's id: no thread is known to draw yet,
// and every caller then takes its path for another thread, which is safe on any thread.
__attribute__((always_inline)) inline bool on_render_thread() {
    return current_thread_id() == lagb_render_tid;
}

// ---- the device -----------------------------------------------------------------------------------------------------
// the client's device, taken at install from the probe's shared surface and AddRef'd; released at teardown
extern IDirect3DDevice8* device_;
// The device's methods by their slot in its method table, in the order d3d8.h declares IDirect3DDevice8's methods.
// LAGB_ORIGINAL and kDeviceHooks take them, and a device hook's id in a debug build's trace is its method's slot.
enum DeviceSlot {
    kDeviceSlotReset = 14,
    kDeviceSlotPresent = 15,
    kDeviceSlotCreateVertexBuffer = 23,
    kDeviceSlotCreateIndexBuffer = 24,
    kDeviceSlotCopyRects = 28,
    kDeviceSlotSetRenderTarget = 31,
    kDeviceSlotBeginScene = 34,
    kDeviceSlotEndScene = 35,
    kDeviceSlotClear = 36,
    kDeviceSlotSetTransform = 37,
    kDeviceSlotGetTransform = 38,
    kDeviceSlotMultiplyTransform = 39,
    kDeviceSlotSetViewport = 40,
    kDeviceSlotGetViewport = 41,
    kDeviceSlotSetMaterial = 42,
    kDeviceSlotGetMaterial = 43,
    kDeviceSlotSetLight = 44,
    kDeviceSlotGetLight = 45,
    kDeviceSlotLightEnable = 46,
    kDeviceSlotGetLightEnable = 47,
    kDeviceSlotSetClipPlane = 48,
    kDeviceSlotSetRenderState = 50,
    kDeviceSlotGetRenderState = 51,
    kDeviceSlotBeginStateBlock = 52,
    kDeviceSlotEndStateBlock = 53,
    kDeviceSlotApplyStateBlock = 54,
    kDeviceSlotCaptureStateBlock = 55,
    kDeviceSlotDeleteStateBlock = 56,
    kDeviceSlotCreateStateBlock = 57,
    kDeviceSlotSetClipStatus = 58,
    kDeviceSlotGetTexture = 60,
    kDeviceSlotSetTexture = 61,
    kDeviceSlotGetTextureStageState = 62,
    kDeviceSlotSetTextureStageState = 63,
    kDeviceSlotSetCurrentTexturePalette = 68,
    kDeviceSlotDrawPrimitive = 70,
    kDeviceSlotDrawIndexedPrimitive = 71,
    kDeviceSlotDrawPrimitiveUP = 72,
    kDeviceSlotDrawIndexedPrimitiveUP = 73,
    kDeviceSlotCreateVertexShader = 75,
    kDeviceSlotSetVertexShader = 76,
    kDeviceSlotGetVertexShader = 77,
    kDeviceSlotDeleteVertexShader = 78,
    kDeviceSlotSetVertexShaderConstant = 79,
    kDeviceSlotGetVertexShaderConstant = 80,
    kDeviceSlotGetVertexShaderDeclaration = 81,
    kDeviceSlotGetVertexShaderFunction = 82,
    kDeviceSlotSetStreamSource = 83,
    kDeviceSlotGetStreamSource = 84,
    kDeviceSlotSetIndices = 85,
    kDeviceSlotGetIndices = 86,
    kDeviceSlotSetPixelShader = 88,
    kDeviceSlotGetPixelShader = 89,
    kDeviceSlotSetPixelShaderConstant = 91,
    kDeviceSlotGetPixelShaderConstant = 92
};
// the slots of the device's table that device_originals_ saves and the hooks may take, 0 to 95 (d3d8.h declares 97
// methods: the last, DeletePatch, is not among them)
constexpr int kSavedDeviceSlots = 96;
// the device's method table as it was before the hooks went in: the client's originals, called through LAGB_ORIGINAL
extern void* device_originals_[kSavedDeviceSlots];
// the device's original method in a slot of its table, as the function type T
#define LAGB_ORIGINAL(T, slot) (reinterpret_cast<T>(device_originals_[slot]))
// the device methods the other parts call through LAGB_ORIGINAL, as function types
// SetRenderTarget
typedef HRESULT (__stdcall* SetRenderTargetFn)(IDirect3DDevice8*, IDirect3DSurface8*, IDirect3DSurface8*);
// SetTransform
typedef HRESULT (__stdcall* SetTransformFn)(IDirect3DDevice8*, D3DTRANSFORMSTATETYPE, const D3DMATRIX*);
typedef HRESULT (__stdcall* SetRenderStateFn)(IDirect3DDevice8*, D3DRENDERSTATETYPE, DWORD);  // SetRenderState
typedef HRESULT (__stdcall* GetRenderStateFn)(IDirect3DDevice8*, D3DRENDERSTATETYPE, DWORD*);  // GetRenderState
// GetTextureStageState
typedef HRESULT (__stdcall* GetTextureStageStateFn)(IDirect3DDevice8*, DWORD, D3DTEXTURESTAGESTATETYPE, DWORD*);
// GetTransform
typedef HRESULT (__stdcall* GetTransformFn)(IDirect3DDevice8*, D3DTRANSFORMSTATETYPE, D3DMATRIX*);
// GetTexture
typedef HRESULT (__stdcall* GetTextureFn)(IDirect3DDevice8*, DWORD, IDirect3DBaseTexture8**);
typedef HRESULT (__stdcall* GetLightFn)(IDirect3DDevice8*, DWORD, D3DLIGHT8*);  // GetLight
typedef HRESULT (__stdcall* GetLightEnableFn)(IDirect3DDevice8*, DWORD, BOOL*);  // GetLightEnable
typedef HRESULT (__stdcall* GetMaterialFn)(IDirect3DDevice8*, D3DMATERIAL8*);  // GetMaterial
typedef HRESULT (__stdcall* GetViewportFn)(IDirect3DDevice8*, D3DVIEWPORT8*);  // GetViewport
// CopyRects
typedef HRESULT (__stdcall* CopyRectsFn)(
    IDirect3DDevice8*, IDirect3DSurface8*, const RECT*, UINT, IDirect3DSurface8*, const POINT*);
// Clear
typedef HRESULT (__stdcall* ClearFn)(IDirect3DDevice8*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
// CreateVertexShader
typedef HRESULT (__stdcall* CreateVertexShaderFn)(IDirect3DDevice8*, const DWORD*, const DWORD*, DWORD*, DWORD);
// a shader constant read-back: GetVertexShaderConstant, GetPixelShaderConstant
typedef HRESULT (__stdcall* GetConstantsFn)(IDirect3DDevice8*, DWORD, void*, DWORD);
// a shader's data read back: GetVertexShaderFunction, GetVertexShaderDeclaration
typedef HRESULT (__stdcall* GetShaderDataFn)(IDirect3DDevice8*, DWORD, void*, DWORD*);
// GetStreamSource
typedef HRESULT (__stdcall* GetStreamSourceFn)(IDirect3DDevice8*, UINT, IDirect3DVertexBuffer8**, UINT*);
typedef HRESULT (__stdcall* GetIndicesFn)(IDirect3DDevice8*, IDirect3DIndexBuffer8**, UINT*);  // GetIndices
typedef HRESULT (__stdcall* TokenOutFn)(IDirect3DDevice8*, DWORD*);  // a method that hands back a token
typedef HRESULT (__stdcall* TokenFn)(IDirect3DDevice8*, DWORD);  // a method that takes a token or a handle
typedef HRESULT (__stdcall* SetTextureFn)(IDirect3DDevice8*, DWORD, IDirect3DBaseTexture8*);  // SetTexture
// stage state
typedef HRESULT (__stdcall* SetTextureStageStateFn)(IDirect3DDevice8*, DWORD, D3DTEXTURESTAGESTATETYPE, DWORD);
typedef HRESULT (__stdcall* DrawPrimitiveFn)(IDirect3DDevice8*, D3DPRIMITIVETYPE, UINT, UINT);  // DrawPrimitive
// indexed draw
typedef HRESULT (__stdcall* DrawIndexedPrimitiveFn)(IDirect3DDevice8*, D3DPRIMITIVETYPE, UINT, UINT, UINT, UINT);
// user-pointer draw
typedef HRESULT (__stdcall* DrawPrimitiveUPFn)(IDirect3DDevice8*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
typedef HRESULT (__stdcall* SetVertexShaderFn)(IDirect3DDevice8*, DWORD);  // SetVertexShader
// a method that takes one pointer (a viewport)
typedef HRESULT (__stdcall* PointerArgumentFn)(IDirect3DDevice8*, const void*);
typedef HRESULT (__stdcall* SetConstantsFn)(IDirect3DDevice8*, DWORD, const void*, DWORD);  // a shader constant upload
typedef HRESULT (__stdcall* SetIndicesFn)(IDirect3DDevice8*, IDirect3DIndexBuffer8*, UINT);  // SetIndices
// SetStreamSource
typedef HRESULT (__stdcall* SetStreamSourceFn)(IDirect3DDevice8*, UINT, IDirect3DVertexBuffer8*, UINT);
// IDirect3DVertexBuffer8 / IDirect3DIndexBuffer8: slot 11 Lock(offset, size, BYTE** data, flags), slot 12 Unlock
typedef HRESULT (__stdcall* BufferLockFn)(void*, UINT, UINT, BYTE**, DWORD);
typedef HRESULT (__stdcall* BufferUnlockFn)(void*);
// the vertex buffers' own Lock and Unlock, as they were before the hooks went into their method table
extern void* vertex_buffer_lock_original_;
extern void* vertex_buffer_unlock_original_;
// whether the device's method table is hooked (the Present hook makes the frame's one SetCursor call)
bool device_hooked();
// the most primitives one draw call of the device takes: its MaxPrimitiveCount (D3DCAPS8), asked once; 0 while the
// device has not told it (its GetDeviceCaps refused), when a draw is made in one call whatever its size
UINT device_most_primitives(IDirect3DDevice8* device);
// the hooks of SetRenderTarget and SetViewport: the shadow batcher's fallback (shadow_batch_fallback) makes the
// client's switch to the mask for real through them
HRESULT __stdcall h_SetRenderTarget(
    IDirect3DDevice8* device, IDirect3DSurface8* target, IDirect3DSurface8* depth_stencil);
HRESULT __stdcall h_SetViewport(IDirect3DDevice8* device, const void* viewport);

// ---- the state cache: the device state as the client set it ---------------------------------------------------------
// what a state call recorded into a state block sets (h_BeginStateBlock .. h_EndStateBlock)
enum EntryKind : std::uint8_t {
    kEntryRenderState,
    kEntryStageState,
    kEntryTexture,
    kEntryTransform,
    kEntryLight,
    kEntryLightEnable,
    kEntryVertexShader,
    kEntryStream
};
// A shader constant register holds 4 floats. lagb_vsc keeps the client's vertex-shader registers 0 to 95,
// zone_batch_pixel_constants_ its pixel-shader registers 0 to 7.
constexpr int kFloatsPerConstant = 4;
// a D3DMATRIX as floats: four rows of four
constexpr int kMatrixSide = 4;
constexpr int kMatrixFloats = kMatrixSide * kMatrixSide;
struct Entry {
    EntryKind kind;
    std::uint32_t key;
    DWORD value;
    DWORD stride;
    float matrix[kMatrixFloats];
    D3DLIGHT8 light;
};
// The lights the cache keeps, by the index the game passes to SetLight and LightEnable. Direct3D 8 bounds neither (its
// MaxActiveLights limits the lights enabled at once, not the index); the game's code does: every call of either method
// on the device passes an index of 0 to 7.
constexpr int kGameLightIndices = 8;
// The cache's sizes: the render states, texture stages, states of a stage, transforms, lights and streams it holds.
constexpr int kStateCacheRenderStates = 256;
constexpr int kStateCacheStages = 8;
constexpr int kStateCacheStageStates = 64;
constexpr int kStateCacheTransforms = 512;
constexpr int kStateCacheLights = kGameLightIndices;
constexpr int kStateCacheStreams = 16;
// every state the client set, each with the flag that says the cache knows it
struct Cache {
    DWORD render_states[kStateCacheRenderStates];
    bool render_state_known[kStateCacheRenderStates];
    DWORD stage_states[kStateCacheStages][kStateCacheStageStates];
    bool stage_state_known[kStateCacheStages][kStateCacheStageStates];
    IDirect3DBaseTexture8* textures[kStateCacheStages];
    bool texture_known[kStateCacheStages];
    float transforms[kStateCacheTransforms][kMatrixFloats];
    bool transform_known[kStateCacheTransforms];
    D3DLIGHT8 light[kGameLightIndices];
    bool light_known[kGameLightIndices];
    BOOL light_enabled[kGameLightIndices];
    bool light_enabled_known[kGameLightIndices];
    DWORD vertex_shader;
    bool vertex_shader_known;
    IDirect3DVertexBuffer8* stream_buffers[kStateCacheStreams];
    UINT stream_strides[kStateCacheStreams];
    bool stream_known[kStateCacheStreams];
    IDirect3DIndexBuffer8* index_buffer;
    UINT base_vertex_index;
    bool indices_known;
};
extern Cache cache_;
constexpr int kBytesPerConstant = kFloatsPerConstant * sizeof(float);
constexpr int kKeptVertexConstants = 96;
constexpr int kKeptPixelConstants = 8;
// D3DTSS_TEXTURETRANSFORMFLAGS: the count in the low byte (D3DTTFF_PROJECTED above it)
constexpr DWORD kTransformCountMask = 0xFF;
constexpr std::uint8_t kX86JumpRelative = 0xe9;  // jmp with a 32-bit displacement
constexpr std::uint8_t kX86CallRelative = 0xe8;  // call with a 32-bit displacement
constexpr std::uint8_t kX86Nop = 0x90;
// a call or jump with a 32-bit displacement: the opcode byte and the displacement, which counts from the
// instruction's end
constexpr int kRelativeBranchBytes = 5;
constexpr int kDisplacementBytes = 4;
// x, y, z: a vertex's position, the first bytes of every vertex the parts read
constexpr int kVertexPositionBytes = 12;
constexpr int kVerticesPerTriangle = 3;  // a triangle list
// true between BeginStateBlock and EndStateBlock: the calls go into the block, not to the device
extern bool recording_;
// a render state, a stage state, a texture, set through the cache (it keeps the zone batcher's sums too)
void cache_set_render_state(unsigned int state, DWORD value);
void cache_set_stage_state(unsigned int stage, unsigned int state, DWORD value);
void cache_set_texture(unsigned int stage, IDirect3DBaseTexture8* texture);
// a transform's index in the cache's table
inline bool transform_index(D3DTRANSFORMSTATETYPE state, int& index);
// A render state as the device holds it: the cache when it knows, the device when a state has not been set since the
// load.
inline DWORD render_state_now(IDirect3DDevice8* device, unsigned state);
// whether client_viewport_ holds the client's viewport: read from the device when it was not known
inline bool viewport_now(IDirect3DDevice8* device);
// the viewport the client has set
extern D3DVIEWPORT8 client_viewport_;
extern bool client_viewport_known_;
// the target the client has set, and the depth surface the device holds for it (the engine's depth texture surface
// where layer_depth_surface_map put it in place of the client's): identity only
extern IDirect3DSurface8* client_target_;
extern IDirect3DSurface8* client_depth_stencil_;
// viewport changes, the pixel shader and its constants, as the client last set them
extern unsigned int zone_batch_viewport_generation_;
extern DWORD zone_batch_pixel_shader_;
extern float zone_batch_pixel_constants_[kKeptPixelConstants * kFloatsPerConstant];
// Zone batching's view of the device state: order-independent sums over the render states, stage states and textures,
// kept where the cache changes, and the entries that changed since the frame began
extern unsigned int zone_batch_render_state_sum_;
extern unsigned int zone_batch_stage_state_sum_;
extern unsigned int zone_batch_texture_sum_;
extern int zone_batch_render_state_touch_list_[kStateCacheRenderStates];
extern int zone_batch_render_state_touch_count_;
extern int zone_batch_stage_state_touch_list_[kStateCacheStages * kStateCacheStageStates];
extern int zone_batch_stage_state_touch_count_;
extern std::uint8_t zone_batch_texture_touched_[kStateCacheStages];
// the touched lists emptied: the zone batcher's frame ends, or the cache starts over
void zone_batch_touched_clear();
// whether the sums and the touched lists are kept: while the batcher is on, and in a debug build while its validation
// is
bool zone_batch_sums_kept();
// the sums and lists rebuilt from the cache, every known state marked touched (the batcher switched on)
void zone_batch_sums_rebuild();
// The frames presented since the load (h_Present): the skinning stamps its meshes with it.
struct LagbDeviceCounters {
    unsigned int present;
};
extern "C" {
extern LagbDeviceCounters lagb_dev;
// the material in force (a D3DMATERIAL8, 17 floats): as the game last set it or as read back from the device
extern float lagb_material[sizeof(D3DMATERIAL8) / sizeof(float)];
// the client's vertex-shader constants as last set
extern float lagb_vsc[kKeptVertexConstants * kFloatsPerConstant];
}

// ---- the buffer mirrors: a CPU copy of every vertex and index buffer ------------------------------------------------
struct Mirror {
    std::uint32_t size;
    std::uint8_t* data;
    std::uint32_t cover;  // bytes from 0 known to hold what the game wrote
    std::uint32_t serial;
    bool locked;
    bool is_ring;
    UINT lock_offset;
    UINT lock_size;
    DWORD lock_flags;
    // this frame's lock ranges (buffer_mirrors.cpp): the frame they were noted in, and the newest one's position plus
    // one
    std::uint64_t lock_range_frame;
    std::uint32_t newest_lock_range;
};
// A buffer's mirror, made when asked unless the memory cannot be had; a size that changed starts it over. The record
// stays where it is until the buffer's last release or a buffer created at its address (mirror_reset).
Mirror* mirror_find(void* buffer, bool create, std::uint32_t size);
// a buffer's mirror and its copy given back: the buffer was created anew or freed
void mirror_reset(void* buffer);
// whether a lock through the buffer's mirror wrote this byte range of it this frame, the mirror knowing it since
bool lock_range_covers(void* buffer, UINT offset, UINT end);

// ---- the engine's start and unload ----------------------------------------------------------------------------------
// What an attempt to start the engine (install, truestep_install) came to. The Lua prints a line of its own for each of
// the four causes after kStartSucceeded and shows every other failure by its number, so each entry keeps the number
// written here.
enum StartResult {
    kStartSucceeded = 0,  // every patch is in place
    kStartUnknownGameVersion = 1,  // the game's code is not what this version knows
    kStartGameStillStarting = 2,  // a game object the engine needs does not exist yet
    kStartAnotherCopyLoaded = 3,  // another copy of lagbgone has patched the read-back function
    kStartUnloadUnfinished = 4,  // the engine was torn down and has not been unloaded since
    kStartGameModuleMissing = 5,  // FFXiMain.dll is not loaded
    kStartDirect3dModuleMissing = 6,  // d3d8.dll is not loaded
    kStartProbeObjectsNotDirect3d = 7,  // the probe objects' method tables lie outside d3d8.dll
    kStartGetDeviceFailed = 8,  // GetDevice on the shared probe surface failed
    kStartGetDescFailed = 9,  // GetDesc on the shared probe surface failed
    kStartReadBackPatchRefused = 10,  // the read-back function's code page could not be made writable
    kStartHandOutPatchRefused = 11,  // the step hand-out's code page could not be made writable
    kStartPacingPatchRefused = 12,  // the pacing site's code page could not be made writable
    kStartCounterPatchRefused = 13,  // the frame-counter getter's code page could not be made writable
    kStartReadBackJumpElsewhere = 14  // the read-back function starts with a jump into a module that is not lagbgone
};
// the engine started: the read-back patch, the device hooks, every install that goes with them and the frame step
StartResult install();
// 1 once install has put everything in: the render thread takes the Lua's requests from then on (pol_frame). Until then
// the Lua's thread is patching the client through the thunk table, the code page and the entry patches' table, which
// the requests' hooks use as well and which no lock guards.
extern volatile LONG engine_started_;
// the engine unloaded: every feature off, the teardown asked of the render thread and waited for
void remove();
// What the engine could not put in, kept for the Lua side (native.stats().failures). `name` says which thing: a text
// that lives as long as the DLL and that no other thing shares, so a reported name leads to one place in the source.
// `site` tells apart the sites one name stands for (an offset; 0 where a name has one site).
enum FailureKind {
    kFailureMatch = 0,  // the client's code there is not what the engine expects: that fix is left out
    kFailureGraphics = 1,  // the Direct3D layer refused something: that feature is left out
    kFailureSetup = 2,  // memory, a page's protection or a table's room could not be had: that part is left out
    kFailureNote = 3,  // nothing a player misses: a debug build's status shows it
    kFailureOtherAddon = 4  // another add-on changed the client's code there first: that fix is left out
};
constexpr int kFailuresKept = 512;  // more than the engine has names
struct Failure {
    const char* name;  // null until the entry is written whole
    FailureKind kind;
    unsigned site;
};
extern Failure failures_[kFailuresKept];
extern volatile LONG failure_count_;  // the failures reported; those past kFailuresKept are counted, not kept
void engine_failure(FailureKind kind, const char* name, unsigned site = 0);
// What lagb_rehook counts, by position.
enum RehookStat {
    kRehookSlotsAtEndStateBlock = 0,  // slots re-applied at EndStateBlock
    kRehookSlotsAtPresent = 1,  // slots re-applied at Present
    kRehooksAtEndStateBlock = 2,  // EndStateBlock calls that re-applied any
    kRehooksAtPresent = 3,  // Present calls that re-applied any
    kRehookStatCount = 4
};
extern "C" {
extern unsigned int lagb_rehook[kRehookStatCount];  // see RehookStat
}

// ---- patching the client --------------------------------------------------------------------------------------------
// every match of a masked pattern in FFXiMain's executable sections
int find_pattern(
    const std::uint8_t* pattern, const bool* mask, std::size_t length, std::uint8_t** matches, int max_matches);
// "a1 ?? ?? ?? ?? 8b 40" -> the bytes and the mask: a wildcard is a 0 byte with false in the mask
std::size_t parse_pattern(const char* text, std::uint8_t* bytes, bool* mask, std::size_t capacity);
// find_pattern for a pattern whose 0xcc bytes are wildcards
int find_wildcard_pattern(const std::uint8_t* pattern, std::size_t length, std::uint8_t** matches, int max_matches);
// find_pattern, plus the functions under an entry hook as they were
int find_pattern_patched(
    const std::uint8_t* pattern, const bool* mask, std::size_t length, std::uint8_t** matches, int max_matches);
// whether an address lies inside the client's image (FFXiMain.dll)
bool in_client_image(const void* address);
// Another add-on's entry hook is a jump over a function's first five bytes that leads out of the client's image. The
// function's first whole instructions then run from that hook's copy, so what lies nearer the function's start than
// kOtherHookReach is not the engine's to read or change: a 5-byte jump cuts into instructions that begin in its five
// bytes, and an instruction is 15 bytes at most.
constexpr std::uint32_t kOtherHookReach = 20;
// Every function the pattern matches from its sixth byte on behind such a jump (the engine's own entry jumps left
// out): the functions another add-on has hooked.
int find_pattern_other_hook(
    const std::uint8_t* pattern, const bool* mask, std::size_t length, std::uint8_t** matches, int max_matches);
// A function of the client by its signature, for a part that reads or changes code inside it: the one place
// find_pattern_patched finds, or, when that finds none, the one function find_pattern_other_hook finds, with
// *under_other_hook then true. Null when neither is exactly one.
std::uint8_t* find_function(
    const std::uint8_t* pattern, const bool* mask, std::size_t length, bool* under_other_hook);
// whether a pattern whose 0xcc bytes are wildcards matches nowhere as it is and exactly one function behind another
// add-on's entry hook
bool wildcard_function_under_other_hook(const std::uint8_t* pattern, std::size_t length);
// The entry patches' table, which find_pattern_patched reads: a patch written at a function's entry (entry_hook does
// it; a part that writes its own entry jump does it after the write), with the client's bytes it covers, which the
// owner keeps; and a patch taken out: the client's bytes back and its note dropped.
void entry_patch_note(std::uint8_t* function, const std::uint8_t* saved, int whole);
void entry_unhook(std::uint8_t* function, const std::uint8_t* saved, int whole);
// the first place a byte string of `count` bytes occurs in the first `length` bytes of a function, or null
std::uint8_t* function_scan(
    std::uint8_t* function, std::size_t length, const std::uint8_t* pattern, std::size_t count);
// writes code bytes into the client (or a page of ours): the page made writable for the copy, its protection put back
bool write_code(std::uint8_t* at, const std::uint8_t* bytes, std::size_t size);
// dxvk_rules.cpp: two refusals of DXVK lifted at the first frame after the start, on the builds its table holds;
// DXVK's own bytes put back (the unload); the release of the build whose rules are lifted, "" for none
void dxvk_rules_first_frame();
void dxvk_rules_restore();
const char* dxvk_build_release();
// Executable bytes for thunks, trampolines and stubs: one page for the DLL's life, never freed. The unload's counts
// begin inside the hooks, so a thread between a thunk's first instruction and its hook's count, or inside a
// trampoline or a stub, is counted nowhere, and nothing can prove there is none: the page stays for it.
std::uint8_t* code_allocate(std::size_t size);
// the thunk a hook under an entry jump is entered through: it keeps ecx and edx as the client's function did
std::uint8_t* register_saving_thunk(void* hook, int argument_count, bool callee_pops);
// a 5-byte jump at a function's entry; the first `whole` bytes (whole instructions, no relative operands) run in a
// trampoline
bool entry_hook(
    const std::uint8_t* signature,
    std::size_t signature_length,
    int whole,
    void* hook,
    int argument_count,
    bool callee_pops,
    std::uint8_t** function_out,
    std::uint8_t* saved,
    void** original_out,
    const char* what);
// an entry hook on a client function: its signature, its hook, the trampoline to the original and the bytes the jump
// replaced
constexpr int kTickHookSavedBytes = 16;  // room for the longest run of bytes an entry jump covers (11)
struct TickHook {
    const std::uint8_t* signature;
    std::size_t signature_length;
    int whole;  // the bytes of the whole instructions the jump covers
    void* hook;
    std::uint8_t* function;
    std::uint8_t saved[kTickHookSavedBytes];
    void* original;
    bool on;
    const char* what;
    int argument_count;
    bool callee_pops;
};
// a tick hook put in (through entry_hook) or taken out
bool tick_hook_install(TickHook& tick_hook);
void tick_hook_remove(TickHook& tick_hook);
}  // namespace

#if LAGB_DEBUG
namespace {
// ---- read by the debug files (debug.inl, compiled after every part in the one unit) ---------------------------------
// debug_count_only.inl: the device table, the teardown and the device hooks' install, unhook and release
extern void** device_table_;
void teardown_now();
bool device_hooks_install();
void device_hooks_unhook();
void device_hooks_release();
// debug_lua.inl switches the mirrors; debug_release_checks.inl reads the vertex buffers' original Release
extern bool mirrors_on_;
extern void* vertex_buffer_release_original_;
// they also name the method type BufferReleaseFn, defined in buffer_mirrors.cpp
// and call these methods of the device through LAGB_ORIGINAL, by their slots in d3d8.h's order as DeviceSlot's
enum DebugDeviceSlot {
    kDeviceSlotGetRenderTarget = 32, kDeviceSlotGetDepthStencilSurface = 33, kDeviceSlotDeletePixelShader = 90
};
typedef HRESULT (__stdcall* SetViewportFn)(IDirect3DDevice8*, const D3DVIEWPORT8*);  // SetViewport
// a method that hands back a surface: GetRenderTarget, GetDepthStencilSurface
typedef HRESULT (__stdcall* GetSurfaceFn)(IDirect3DDevice8*, IDirect3DSurface8**);
}  // namespace
#endif
#endif
