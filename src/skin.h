// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone, GPU skinning (the client's skinned meshes drawn from static buffers through a vs_1_1 shader), as the other
// parts may use it.
#ifndef LAGB_SKIN_H
#define LAGB_SKIN_H
#include "core.h"

namespace {
// the skinning's vertex declaration and constant layout: the device hooks and the shadow batcher use the bone base
// and counts
#include "skin_vs.h"

// ---- the meshes ---------------------------------------------------------------------------------------------------
// one vertex of a skinned mesh in the shader's layout: two bone-relative positions and normals and the two bone slots
struct SkinVertex {
    float position_a[4];
    float position_b[4];
    float normal_a[3];
    float normal_b[3];
    float slot[2];
};
// the values of a skin entry's bone field: the client masks it to 7 bits (`and eax, 0x7f` in its three skinning
// routines), the mesh format's own limit
constexpr int kSkinBoneFields = 128;
constexpr int kSkinRegistersPerBone = 3;  // a bone's matrix in the palette: three constant registers
constexpr int kSkinVariants = 2;  // SkinMesh::variants: the plain and the mirrored variant
// one variant (plain or mirrored) of a mesh: its static buffer, its bone slots and the palette captured for them
struct SkinMeshVariant {
    IDirect3DVertexBuffer8* vertex_buffer;
    // the vertices written into vertex_buffer, which a debug build's validation (`skin validate`) keeps to check
    // against
    LAGB_DEBUG_ONLY(SkinVertex* built_vertices);
    int slot_count;
    std::uint8_t slot_of[kSkinBoneFields];  // the slot of each bone field the entries name
    std::uint16_t bone_of[kSkinMaxBones];  // the bone of each slot: a 16-bit remapped bone, the client's palette index
    float palette[kSkinMaxBones * kSkinRegistersPerBone * kFloatsPerConstant];
    std::uint32_t palette_serial;
    bool built;
};
// a client mesh the skinning has built, keyed by its resource, its mesh object and its shader handle. Its address stays
// the same while it lives (the buffer map and the shadow batcher's records name it); a dropped one's place is reused.
struct SkinMesh {
    int cpu_runs;
    void* resource;  // null once the entry is dropped
    const std::uint8_t* mesh;
    DWORD handle;
    unsigned int vertex_count;
    unsigned int one_bone_vertices;
    unsigned int two_bone_vertices;
    unsigned int extras;
    bool mirrored;
    SkinMeshVariant variants[kSkinVariants];
    void* first_claim;  // the buffer of the mesh's newest claim in the buffer map: its claims are a list from there
    bool valid;
    unsigned int refresh_frame;
    SkinMesh* next_free;  // while dropped: the next dropped entry, whose place a build takes
};
// a vertex buffer the client draws a built mesh from (a claim), mapped to the mesh and variant it holds and the frame
// it was mapped; a mesh's claims are a list through the map, by buffer, so the mesh takes all of them when it goes
struct SkinClaim {
    void* vertex_buffer;
    SkinMesh* mesh;
    int variant;
    unsigned int stamp;  // the frame of the refresh that mapped it
    void* previous_claim;  // the buffer of the mesh's claim before this one in the list, or null
    void* next_claim;  // and after it
};

// ---- for the device hooks -------------------------------------------------------------------------------------------
// an indexed draw of a buffer the skinning maps, through the skinning shader or into the shadow mask's recording; true:
// drawn, *result the hook's answer
bool skin_indexed_draw(
    IDirect3DDevice8* device,
    D3DPRIMITIVETYPE primitive_type,
    UINT min_index,
    UINT vertex_count,
    UINT start_index,
    UINT primitive_count,
    HRESULT* result);
// the built mesh a shader handle draws, or null (inline: h_SetVertexShader asks at every bind)
inline SkinMesh* skin_mesh_by_handle(DWORD handle);
// The client's own calls the skinning follows: a state table applied, a vertex shader constant upload (`written`
// registers of the `asked` from `first_register`), its own vertex shader bound, a user-pointer draw (stream 0 unbound),
// a stream bound.
void skin_block_applied();
void skin_constants_written(DWORD first_register, const void* data, DWORD asked, DWORD written);
void skin_client_shader(IDirect3DDevice8* device);
void skin_stream_unbound();
void skin_stream_set(UINT stream);
// the client's upload into a built mesh's own buffer, which the mirror keeps but the device need not get
bool skin_skips_upload(void* buffer);
// every 16th frame (Present): the leak gauge refreshed
void skin_table_gauge();
// a buffer object was destroyed: its mirror, map entry and GPU-skinned mesh are dropped
void mirror_buffer_gone(void* buffer);
// h_DeleteVertexShader: a vertex shader deleted, the skinning's answers naming its handle dropped
void skin_shader_deleted(DWORD handle);

// ---- for the engine's start and unload, and the other parts ---------------------------------------------------------
// the skinning shader wrote c0 and up: the client's constants put back (true), or there were none saved (false)
inline bool skin_constants_back(IDirect3DDevice8* device);
// another part bound the device itself: the skinning shader and buffer are bound again at the next skinned draw, and
// with the palette after a draw that wrote constants over it (the shadow replay, the zone flush)
void skin_unbound();
void skin_unbound_with_palette();
// the shader of one light configuration (the shadow batcher's replay)
inline DWORD skin_shader_variant_handle(int shader_variant);
// the refresh hook on the client's mesh resources put in and taken out
bool skin_refresh_hook_install();
void skin_refresh_hook_remove();
// the hooks on the model's own release and the pooled buffers' release put in and taken out
bool skin_model_release_install();
bool skin_pool_release_install();
void skin_release_hooks_remove();
// render thread, at Present: the releases other threads queued applied in sequence (every entry given up when one
// could not be queued), and the skinning's tables grown ahead of the next frame
void skin_flush_pending();
// every buffer and shader of the skinning given up (a device reset, the unload)
void skin_meshes_release();
// the unload's second half: the release queue closed and given back, so a release queued after it is not kept
void skin_releases_close();
// the skinning switched on or off (the unload; `skin on|off` through skin_frame_request)
void skin_set(bool on);
// `skin on|off` as the Lua asked it (1 or 0), taken at the frame's end by the render thread (skin_frame_request):
// skin_set writes the state cache's notes of the shader and stream the device holds, which that thread's hooks write as
// they run
constexpr LONG kSkinNotAsked = -1;
extern volatile LONG skin_asked_;
void skin_frame_request();
// the constants of a built mesh's draw prepared (the shadow batcher replays skinned draws with them)
bool skin_draw_prepare(
    IDirect3DDevice8* device, SkinMesh& skin_mesh, int variant, float* constants, int& shader_variant_out);
// out = a b, 4 x 4 row-major
void skin_matrix_multiply(const float* a, const float* b, float* out);
// the cache's vertex shader record kept around an own pass: the hooks must hold the client's own shader again after it
struct SkinPassKeep {
    DWORD vertex_shader;
    bool vertex_shader_known;
};
inline void skin_pass_keep(SkinPassKeep& kept);
inline void skin_pass_put_back(const SkinPassKeep& kept);

// ---- settings and counters of the Lua interface ---------------------------------------------------------------------
// What lagb_skin_watch holds, by position
enum SkinWatch {
    kSkinWatchIdentityCaptures = 0,
    kSkinWatchScatteredCaptures = 1,
    kSkinWatchStaleDraws = 2,
    kSkinWatchClientDrawsOfMapped = 3,  // client draws of a buffer the shader path maps
    kSkinWatchClaimsDroppedAtUpload = 4,  // claims dropped at a kept upload
    kSkinWatchClientDrawsAfterSkip = 5,  // client draws of a buffer whose upload was skipped this frame
    kSkinWatchCount = 6
};
// What lagb_skin_audit counts, by position
enum SkinAudit {
    kSkinAuditRebuiltSameResource = 0,  // an entry rebuilt behind the same resource pointer
    kSkinAuditIncompatibleHandle = 1,  // mapped buffers drawn with another, incompatible handle
    kSkinAuditSpecular = 2,
    kSkinAuditExponentialFog = 3,
    kSkinAuditStage0TexcoordGeneration = 4,
    kSkinAuditNoNormalize = 5,
    kSkinAuditSpotLights = 6,
    kSkinAuditLinearFog = 7,
    kSkinAuditLightsDropped = 8,
    kSkinAuditCount = 9
};
// What lagb_skin_vbmap holds, by position
enum SkinClaimCount { kSkinClaimsNow = 0, kSkinClaimCounts = 1 };
// What lagb_skin_rel counts, by position
enum SkinRelease {
    kSkinReleaseModels = 0,
    kSkinReleaseEntriesDropped = 1,
    kSkinReleasePooledBuffers = 2,
    kSkinReleaseClaimsDropped = 3,
    kSkinReleaseCount = 4
};
extern "C" {
// 1 = skinned meshes are drawn from static buffers through the vs_1_1 shader (the device hooks read it)
extern int lagb_skin;
// detectors of a pose drawn wrong (parts at their bones' origin, or scattered), by position: [0] palette captures where
// every bone is the identity (a bind pose: T-pose), [1] captures where a bone's translation is over 50 units from the
// first bone's on an axis (a scattered palette), [2] skinned draws of a mesh not refreshed for over 120 frames (a
// stale palette on something drawn every frame), [3] draws the shader path did not take of a buffer mapped to a built
// mesh, made with a built mesh's handle (h_SetVertexShader had kept it off the device: the client's own shader is
// bound for the draw), [4] claims dropped at a kept upload (the entry had not seen the refresh), [5] of [3], those
// whose buffer was mapped at this frame's refresh
extern unsigned int lagb_skin_watch[kSkinWatchCount];
// the skinned draws' audit, by position (SkinAudit above names them): [0] entries rebuilt behind the same
// resource pointer; [1] indexed draws of a mapped buffer with another, incompatible handle; at every skinned draw
// prepared: [2] specular on, [3] exponential vertex fog (not reproduced), [4] stage-0 texture generation (handled), [6]
// spot lights (not lit), [7] linear vertex fog draws (handled); at the skinned draws that read the device (one in 64,
// or all while the cache is incomplete): [5] normalize-normals off; where a light configuration's shader is made: [8]
// lights dropped for the vs_1_1 instruction limit
extern unsigned int lagb_skin_audit[kSkinAuditCount];
struct LagbSkinStats {
    unsigned int meshes_built;
    unsigned int build_failed;
    unsigned int too_many_bones;
    unsigned int draws_gpu;
    unsigned int draws_fallback;
    unsigned int refreshes_gpu;
    unsigned int point_lights_seen;
    unsigned int shader_ok;
    unsigned int palette_uploads;
};
extern LagbSkinStats lagb_skin_stats;
// [0] the buffers claimed now
extern unsigned int lagb_skin_vbmap[kSkinClaimCounts];
// the release hooks, in their own array: [0] model releases seen, [1] entries dropped by them, [2] pooled buffer
// releases seen, [3] claims dropped by them
extern unsigned int lagb_skin_rel[kSkinReleaseCount];
}
// the built (valid) entries of the mesh table, read by the Lua interface's `skin stats`
extern unsigned int skin_live_meshes_;
// one skinning shader per light configuration (key = sum of types[i] * 3^i)
struct SkinShaderVariant {
    unsigned key;
    DWORD handle;
    bool failed;
    int instruction_count;
};
// the shaders made (skin_shader_variants_'s count), read by the Lua interface's `skin stats` and the debug files
extern int skin_shader_variant_count_;
}  // namespace

#if LAGB_DEBUG
namespace {
// read by the debug files: debug_release_checks.inl the release queue's mark of a release it could not keep (`debug
// overflow` sets it: every entry goes at the next Present), debug_skin_validate.inl the
// refresh hook's trampoline (of skin_meshes.cpp's type SkinRefreshFn, so named here only:
// skin_refresh_original_)
extern volatile LONG skin_release_overflow_;
// debug_skin_ab.inl and debug_helpers.inl: the skinning's binds on the device, the shader variants and the draw path
extern int skin_vertex_shader_bound_;  // the skinning shader variant bound on the device, or -1
extern IDirect3DVertexBuffer8* skin_vertex_buffer_bound_;
extern GrowingArray<SkinShaderVariant> skin_shader_variants_;
// false: the client draws the mesh its own way
bool skin_mesh_draw(IDirect3DDevice8* device, SkinMesh& skin_mesh, int variant);
// whether the client may draw the mesh's buffers with this other handle (the declaration bytes match)
bool skin_handle_compatible(IDirect3DDevice8* device, DWORD other, DWORD mesh);
// a buffer's claim, or null (the claim goes with its mesh: the pool buffer is someone else's then); good until the
// next change to the buffer map
SkinClaim* skin_claim_find(void* vb);
}  // namespace
#endif
#endif
