// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the GPU skinning (skin.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "skin.h"
namespace {
// ---- skinned meshes: the choke point MeshResource::ChooseTransformRoutine ----
extern "C" {
// GPU skinning: state and counters read from outside.
int lagb_skin = 0;  // 1 = skinned meshes are drawn from static buffers through the vs_1_1 shader
// the detectors of a pose drawn wrong, as skin.h describes them
unsigned int lagb_skin_watch[kSkinWatchCount] = {};
// [0] draws and uploads of a mapped buffer the mesh object no longer names in the mapping's slot, counted up to 4
// What lagb_skin_pool counts, by position
enum SkinPool {
    kSkinPoolRejections = 0,  // rejections, counted up to kSkinPoolRejectionsCounted
    kSkinPoolCounts = 1
};
unsigned int lagb_skin_pool[kSkinPoolCounts] = {};
constexpr unsigned int kSkinPoolRejectionsCounted = 4;
// the skinned draws' census and audit, as skin.h describes them
unsigned int lagb_skin_audit[kSkinAuditCount] = {};
LagbSkinStats lagb_skin_stats = {};
}
// `56 8b f1 e8 <GetSseFlag> 84 c0 75 11 e8 <GetSimdFlag2> 84 c0 75 08 8b ce 5e`
// thiscall, this = the mesh resource; the hook records the mesh and runs the
// original through a trampoline that re-emits the relocated first call.
const std::uint8_t kSkinRefreshSignature[] = {
    0x56, 0x8b, 0xf1, 0xe8, 0xcc, 0xcc, 0xcc, 0xcc, 0x84, 0xc0, 0x75, 0x11, 0xe8, 0xcc, 0xcc, 0xcc, 0xcc, 0x84, 0xc0,
    0x75, 0x08, 0x8b, 0xce, 0x5e
};
typedef void (__attribute__((thiscall)) *SkinRefreshFn)(void*);
void __attribute__((thiscall)) skin_mesh_refresh(void* resource);
std::uint8_t** skin_client_palette_ = nullptr;  // the client's palette pointer
SkinRefreshFn skin_refresh_original_ = nullptr;
std::uint8_t* skin_refresh_function_ = nullptr;
// the refresh function's entry: `push esi; mov esi, ecx` (three bytes), then the call of GetSseFlag; the hook's jump
// and three nops take the place of those eight bytes
constexpr int kSkinRefreshMoveBytes = 3;
constexpr int kSkinRefreshEntryBytes = kSkinRefreshMoveBytes + kRelativeBranchBytes;
std::uint8_t skin_refresh_saved_[kSkinRefreshEntryBytes];
bool skin_refresh_hooked_ = false;
// a value of type T read from an address that need not be aligned for it
template <class T> T skin_read_unaligned(const void* address) {
    T value;
    std::memcpy(&value, address, sizeof(T));
    return value;
}
// The client's mesh resource (the refresh hook's this) and its mesh object, at the offsets the skinning reads
constexpr int kSkinResourceFlagsOffset = 0x32;  // a byte: kSkinResourceRemapFlag, kSkinResourceReleaseGateMask
constexpr std::uint8_t kSkinResourceRemapFlag = 0x80;  // the bone entries go through the remap table
constexpr std::uint8_t kSkinResourceReleaseGateMask = 0x7f;  // all clear: the client's release frees the mesh object
constexpr int kSkinResourceMirrorFlagsOffset = 0x34;  // a byte: kSkinResourceMirroredFlag
constexpr std::uint8_t kSkinResourceMirroredFlag = 1;  // the mesh has a mirrored variant
constexpr int kSkinResourceRemapTableOffset = 0x3c;  // the bone remap table (halfwords)
constexpr int kSkinResourceRecordCountsOffset = 0x42;  // the single-bone and two-bone record counts (halfwords)
constexpr int kSkinResourceBoneEntriesOffset = 0x48;  // a bone entry per vertex
constexpr int kSkinResourceMeshObjectOffset = 0x5e;  // the mesh object
constexpr int kSkinMeshPositionsOffset = 0x44;  // the pooled position buffer
constexpr int kSkinMeshNormalsOffset = 0x48;  // the pooled normal buffer
constexpr int kSkinMeshMirroredPositionsOffset = 0x50;
constexpr int kSkinMeshMirroredNormalsOffset = 0x54;
constexpr int kSkinMeshCornersOffset = 0x58;
constexpr int kSkinMeshExtraListOffset = 0x5c;  // the vertices each extra vertex copies (halfwords)
constexpr int kSkinMeshExtraCountOffset = 0x60;
constexpr int kSkinMeshHandleOffset = 0x64;  // the client's vertex shader handle for the mesh
constexpr int kSkinMeshReadyOffset = 0x68;  // a byte: kSkinMeshReady once the mesh object is built
constexpr std::uint8_t kSkinMeshReady = 1;
constexpr int kSkinMeshRecordsOffset = 0x6e;  // the source records
constexpr int kSkinMeshMirroredRecordsOffset = 0x76;  // the mirrored variant's source records

// In place of the client's refresh of a skinned mesh (MeshResource::ChooseTransformRoutine): handed to
// skin_mesh_refresh.
void __attribute__((thiscall)) skin_refresh_hook(void* resource) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kTraceChooseTransformRoutine, reinterpret_cast<unsigned int>(resource)));
    // a debug build's pixel comparison (`skin ab ... new`) notes the meshes it has seen
    LAGB_DEBUG_ONLY(debug_skin_comparison_mesh_seen(resource));
    // and `debug releases` the thread of the mesh refreshes
    LAGB_DEBUG_ONLY(debug_thread_event(kDebugMeshRefresh));
    skin_mesh_refresh(resource);
}

const std::uint8_t kSkinDrawSkinnedSignature[] = {
    0x83, 0xec, 0x50, 0x53, 0x55, 0x56, 0x57, 0x8b, 0xd9, 0x6a, 0x00, 0x89, 0x5c, 0x24, 0x20, 0xe8, 0xcc, 0xcc, 0xcc,
    0xcc, 0xa1, 0xcc, 0xcc, 0xcc, 0xcc, 0x8b, 0x0d, 0xcc, 0xcc, 0xcc, 0xcc, 0xa3
};
// The refresh hook put in: the client's palette pointer read from its skinned draw, the refresh function found, a
// trampoline made of its first two instructions and its first call (re-aimed, as a call's displacement counts from
// where it lies), and a jump to the hook's thunk written over those eight bytes. False when it could not be (reported).
bool skin_refresh_hook_install() {
    constexpr int kMatchesKept = 4;  // a signature must match once; more are only counted
    constexpr int kPaletteOperandOffset = 21;  // the address in the skinned draw's `mov eax, [the client's palette]`
    constexpr SIZE_T kTrampolineBytes = 64;
    constexpr SIZE_T kTrampolineBytesFlushed = 16;  // covers the thirteen written
    if (skin_refresh_hooked_) {
        return true;
    }
    {
        std::uint8_t* draw_matches[kMatchesKept];
        int draw_match_count = find_wildcard_pattern(
            kSkinDrawSkinnedSignature, sizeof(kSkinDrawSkinnedSignature), draw_matches, kMatchesKept);
        if (draw_match_count == 1) {
            std::uint32_t palette_address;
            std::memcpy(&palette_address, draw_matches[0] + kPaletteOperandOffset, sizeof(palette_address));
            skin_client_palette_ = reinterpret_cast<std::uint8_t**>(palette_address);
        } else {
            engine_failure(kFailureMatch, "skinned draw");
            return false;
        }
    }
    std::uint8_t* matches[kMatchesKept];
    int match_count = find_wildcard_pattern(
        kSkinRefreshSignature, sizeof(kSkinRefreshSignature), matches, kMatchesKept);
    if (match_count != 1) {
        engine_failure(kFailureMatch, "skinning refresh");
        return false;
    }
    std::uint8_t* function = matches[0];
    // one page, kept across installs
    static std::uint8_t* trampoline = nullptr;
    if (!trampoline) {
        trampoline = static_cast<std::uint8_t*>(
            VirtualAlloc(nullptr, kTrampolineBytes, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    }
    if (!trampoline) {
        engine_failure(kFailureSetup, "skinning refresh");
        return false;
    }
    std::int32_t call_displacement;
    std::memcpy(&call_displacement, function + kSkinRefreshMoveBytes + 1, kDisplacementBytes);
    std::uint8_t* target = function + kSkinRefreshEntryBytes + call_displacement;  // GetSseFlag
    std::memcpy(trampoline, function, kSkinRefreshMoveBytes);  // push esi; mov esi, ecx
    trampoline[kSkinRefreshMoveBytes] = kX86CallRelative;
    std::int32_t trampoline_call_displacement = static_cast<std::int32_t>(
        target - (trampoline + kSkinRefreshEntryBytes));
    std::memcpy(trampoline + kSkinRefreshMoveBytes + 1, &trampoline_call_displacement, kDisplacementBytes);
    trampoline[kSkinRefreshEntryBytes] = kX86JumpRelative;
    std::int32_t back_displacement = static_cast<std::int32_t>(
        (function + kSkinRefreshEntryBytes) - (trampoline + kSkinRefreshEntryBytes + kRelativeBranchBytes));
    std::memcpy(trampoline + kSkinRefreshEntryBytes + 1, &back_displacement, kDisplacementBytes);
    FlushInstructionCache(GetCurrentProcess(), trampoline, kTrampolineBytesFlushed);
    skin_refresh_original_ = reinterpret_cast<SkinRefreshFn>(trampoline);
    std::memcpy(skin_refresh_saved_, function, kSkinRefreshEntryBytes);
    std::uint8_t jump[kSkinRefreshEntryBytes] = { kX86JumpRelative, 0, 0, 0, 0, kX86Nop, kX86Nop, kX86Nop };
    std::uint8_t* thunk = register_saving_thunk(reinterpret_cast<void*>(&skin_refresh_hook), 0, true);
    if (!thunk) {
        engine_failure(kFailureSetup, "skinning refresh");
        return false;
    }
    std::int32_t thunk_displacement = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(thunk) - (reinterpret_cast<std::uintptr_t>(function) + kRelativeBranchBytes));
    std::memcpy(jump + 1, &thunk_displacement, kDisplacementBytes);
    if (!write_code(function, jump, kSkinRefreshEntryBytes)) {
        engine_failure(kFailureSetup, "skinning refresh");
        return false;
    }
    skin_refresh_function_ = function;
    entry_patch_note(skin_refresh_function_, skin_refresh_saved_, kSkinRefreshEntryBytes);
    skin_refresh_hooked_ = true;
    return true;
}
// the refresh hook taken out
void skin_refresh_hook_remove() {
    if (skin_refresh_hooked_) {
        entry_unhook(skin_refresh_function_, skin_refresh_saved_, kSkinRefreshEntryBytes);
        skin_refresh_hooked_ = false;
    }
}

// ---- GPU skinning ----------------------------------------------------------------
// A type-0 mesh's source records (24-byte single-bone and 56-byte two-bone) become one static vertex buffer in the
// shader's layout; the bones a mesh names (at most kSkinMaxBones) get slots in its constant palette, which is captured
// from the client's world-space palette at every refresh. The client's draws are kept; its shader and stream 0 are
// replaced, and its CPU skinning where the refresh leaves it out (skin_refresh_left_to_client).
//
// The mesh table. An entry is made at the first build of a mesh resource and goes, its buffers and claims with it, at
// the resource's release, its buffer's death or its rebuild; the place it leaves is the next build's. Entries live in
// blocks that never move, as the buffer map and the shadow batcher's records keep their addresses, and the growing
// tables find them. Nothing in the client's code fixes how many there are: its resource manager hands out 0x10000
// handles, but its parse makes a node for every chunk whatever the handle request gives, so only its memory pools
// bound the mesh resources.
constexpr int kSkinMeshesPerBlock = 16;  // a block's entries, about 110 KB
struct SkinMeshBlock {
    SkinMesh entries[kSkinMeshesPerBlock];
};
GrowingArray<SkinMeshBlock*> skin_mesh_blocks_;  // every block made, given back by skin_meshes_release
int skin_mesh_block_used_ = 0;  // the places of the last block handed out so far
SkinMesh* skin_free_meshes_ = nullptr;  // the places dropped entries left, linked through SkinMesh::next_free
GrowingTable<SkinMesh*> skin_meshes_by_resource_;  // every entry, by its resource
GrowingTable<SkinMesh*> skin_meshes_by_object_;  // every entry, by its mesh object
GrowingTable<SkinMesh*> skin_meshes_by_handle_;  // every built entry with a shader handle, by that handle
unsigned int skin_live_meshes_ = 0;  // the built entries
// from the device caps at the first build: (MaxVertexShaderConst - 24) / 3, at most kSkinMaxBones
int skin_max_bones_ = 24;
// Handles the client draws a mesh with besides the one its mesh object names: compatible when the declaration bytes
// match (the sheen-layer records use their own handle with the same layout). The answers, by the handle drawn with and
// then by the mesh's handle; the pairs naming a mesh's handle go at the model's release (the handle may be another
// shader's next).
GrowingTable<GrowingTable<bool>> skin_handle_compatibilities_;
// the most of a declaration compared: every mesh object's is the client's fixed 7 tokens, and only a declaration of
// the same length can match it
constexpr int kSkinDeclarationDwords = 64;
// whether two handles are fixed-function shaders of the same declaration, as the device answers
bool skin_declarations_match(IDirect3DDevice8* device, DWORD other, DWORD mesh) {
    bool compatible = false;
    DWORD other_program_size = 0;
    DWORD mesh_program_size = 0;
    DWORD other_declaration_size = 0;
    DWORD mesh_declaration_size = 0;
    DWORD other_declaration[kSkinDeclarationDwords];
    DWORD mesh_declaration[kSkinDeclarationDwords];
    // fixed function: no program
    bool other_fixed_function = SUCCEEDED(
        LAGB_ORIGINAL(GetShaderDataFn, kDeviceSlotGetVertexShaderFunction)(device, other, nullptr, &other_program_size))
        && other_program_size == 0;
    bool mesh_fixed_function = SUCCEEDED(
        LAGB_ORIGINAL(GetShaderDataFn, kDeviceSlotGetVertexShaderFunction)(device, mesh, nullptr, &mesh_program_size))
        && mesh_program_size == 0;
    if (
        other_fixed_function
            && mesh_fixed_function
            && SUCCEEDED(
                LAGB_ORIGINAL(
                    GetShaderDataFn, kDeviceSlotGetVertexShaderDeclaration
                )(device, other, nullptr, &other_declaration_size))
            && SUCCEEDED(
                LAGB_ORIGINAL(
                    GetShaderDataFn, kDeviceSlotGetVertexShaderDeclaration
                )(device, mesh, nullptr, &mesh_declaration_size))
            && other_declaration_size == mesh_declaration_size
            && other_declaration_size <= sizeof(other_declaration)) {
        DWORD other_read = other_declaration_size;
        DWORD mesh_read = mesh_declaration_size;
        if (
            SUCCEEDED(
                LAGB_ORIGINAL(
                    GetShaderDataFn, kDeviceSlotGetVertexShaderDeclaration
                )(device, other, other_declaration, &other_read))
                && SUCCEEDED(
                    LAGB_ORIGINAL(
                        GetShaderDataFn, kDeviceSlotGetVertexShaderDeclaration
                    )(device, mesh, mesh_declaration, &mesh_read))) {
            compatible = std::memcmp(other_declaration, mesh_declaration, other_declaration_size) == 0;
        }
    }
    return compatible;
}
// whether the client may draw the mesh's buffers with this other handle: the answer kept for the pair, or asked of
// the device (skin_declarations_match) and kept
bool skin_handle_compatible(IDirect3DDevice8* device, DWORD other, DWORD mesh) {
    if (other == mesh) {
        return true;
    }
    if (GrowingTable<bool>* answers = skin_handle_compatibilities_.find(other)) {
        if (const bool* answer = answers->find(mesh)) {
            return *answer;
        }
    }
    const bool compatible = skin_declarations_match(device, other, mesh);
    // kept when the memory can be had; else the device is asked again at the pair's next draw
    GrowingTable<bool>* answers = skin_handle_compatibilities_.insert(other);
    if (bool* answer = answers ? answers->insert(mesh) : nullptr) {
        *answer = compatible;
    }
    return compatible;
}
// The answers naming a released mesh's handle go, on either side of the pair. An inner table left empty gives its
// memory back.
struct SkinAnswersForget {
    DWORD handle;
    void operator()(std::uintptr_t, GrowingTable<bool>& answers) const {
        answers.erase(handle);
        if (!answers.count()) {
            answers.release();
        }
    }
};
// a mesh's handle is released: every kept answer that names it goes
void skin_handle_answers_forget(DWORD handle) {
    if (GrowingTable<bool>* answers = skin_handle_compatibilities_.find(handle)) {
        answers->release();
        skin_handle_compatibilities_.erase(handle);
    }
    skin_handle_compatibilities_.walk(SkinAnswersForget { handle });
}
// skin_meshes_release's: every answer given back
void skin_answers_release(std::uintptr_t, GrowingTable<bool>& answers) {
    answers.release();
}
// every kept answer and the table's memory given back
void skin_handle_answers_release() {
    skin_handle_compatibilities_.walk(skin_answers_release);
    skin_handle_compatibilities_.release();
}
// The buffer map: a claim per game buffer a built mesh is drawn from, by the buffer. A claim is made at the mesh's
// refresh and goes with its mesh, when another mesh claims the buffer, when the buffer goes back to the pool or is
// destroyed, and when its upload is kept; the actors' pooled buffers are as many as the actors' model nodes, which the
// client's code does not count, so the map grows. Every change is on the render thread: a release from another thread
// goes through the release queue.
GrowingTable<SkinClaim> skin_claims_;
// see skin.h
extern "C" {
unsigned int lagb_skin_vbmap[kSkinClaimCounts] = {};
}
}  // namespace
