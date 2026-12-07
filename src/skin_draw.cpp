// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the GPU skinning (skin.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "skin.h"
#include "shadow.h"
namespace {
// the source records (24-byte single-bone and 56-byte two-bone) and the bone entries of a type-0 mesh
constexpr unsigned int kSkinOneBoneRecordBytes = 24;
constexpr unsigned int kSkinTwoBoneRecordBytes = 56;
constexpr unsigned int kSkinBoneEntryBytes = 4;  // two halfwords: the first bone's bits, the second bone's
constexpr int kSkinMirroredBoneShift = 7;  // the bone field: bits 0-6 for the main copy, 7-13 for the mirrored one
constexpr unsigned int kSkinBoneMask = kSkinBoneFields - 1;
constexpr std::uint8_t kSkinNoSlot = 0xff;  // SkinMeshVariant::slot_of: the bone field has no slot yet
constexpr unsigned int kSkinMaxVertices = 65535;  // the most a 16-bit index reaches
constexpr unsigned int kSkinVertexSlack = 64;  // vertices a mesh may have over its corners and extras
constexpr int kSkinPaletteFloatsPerBone = 16;  // the client's palette: a 4 x 4 matrix a bone
constexpr int kSkinMatrixTranslation = 12;  // the floats of a row-vector matrix's translation row
constexpr float kSkinIdentityTolerance = 1e-4f;
constexpr float kSkinScatteredDistance = 50.0f;  // bone translations further apart than this: a scattered palette
constexpr int kSkinClientRunsAtLoad = 2;  // the client's own refreshes of a new mesh, with its uploads
constexpr unsigned int kSkinStaleFrames = 120;  // a mesh drawn this long after its refresh is counted as stale
constexpr unsigned int kSkinCheckEvery = 64;  // one skinned draw in 64 reads the device rather than the caches
constexpr DWORD kSkinTexcoordGenerationMask = 0xffff0000u;  // TEXCOORDINDEX: the D3DTSS_TCI_ generation bits
constexpr float kSkinColourChannelMax = 255.0f;
// the record counts a mesh resource holds, two halfwords: its single-bone records, then its two-bone records
enum SkinRecordCount { kSkinOneBoneRecords = 0, kSkinTwoBoneRecords = 1 };
// What a buffer's claim holds of its mesh (SkinClaim::variant): the positions of the plain and of the mirrored
// variant, which are the two variants' numbers, then their normals
enum SkinClaimedBuffer {
    kSkinClaimedPositions = 0,
    kSkinClaimedMirroredPositions = 1,
    kSkinClaimedNormals = 2,
    kSkinClaimedMirroredNormals = 3,
    kSkinClaimedBuffers = 4
};
// A single-bone source record (24 bytes: the position and the normal) as a vertex of the shader's layout: the weight
// 1, both slots the bone's.
void skin_vertex_one_bone(SkinVertex& vertex, const std::uint8_t* record, int slot_a) {
    float fields[kSkinOneBoneRecordBytes / sizeof(float)];
    std::memcpy(fields, record, kSkinOneBoneRecordBytes);
    vertex.position_a[0] = fields[0];
    vertex.position_a[1] = fields[1];
    vertex.position_a[2] = fields[2];
    vertex.position_a[3] = 1.0f;
    vertex.normal_a[0] = fields[3];
    vertex.normal_a[1] = fields[4];
    vertex.normal_a[2] = fields[5];
    vertex.slot[0] = vertex.slot[1] = static_cast<float>(kSkinBoneBase + kSkinRegistersPerBone * slot_a);
}
// A two-bone source record (56 bytes: the two bones' positions and weights, then their normals, interleaved component
// by component) as a vertex of the shader's layout.
void skin_vertex_two_bones(SkinVertex& vertex, const std::uint8_t* record, int slot_a, int slot_b) {
    float fields[kSkinTwoBoneRecordBytes / sizeof(float)];
    std::memcpy(fields, record, kSkinTwoBoneRecordBytes);
    vertex.position_a[0] = fields[0];
    vertex.position_a[1] = fields[2];
    vertex.position_a[2] = fields[4];
    vertex.position_a[3] = fields[6];
    vertex.position_b[0] = fields[1];
    vertex.position_b[1] = fields[3];
    vertex.position_b[2] = fields[5];
    vertex.position_b[3] = fields[7];
    vertex.normal_a[0] = fields[8];
    vertex.normal_a[1] = fields[10];
    vertex.normal_a[2] = fields[12];
    vertex.normal_b[0] = fields[9];
    vertex.normal_b[1] = fields[11];
    vertex.normal_b[2] = fields[13];
    vertex.slot[0] = static_cast<float>(kSkinBoneBase + kSkinRegistersPerBone * slot_a);
    vertex.slot[1] = static_cast<float>(kSkinBoneBase + kSkinRegistersPerBone * slot_b);
}
// The variant's static buffer, made at its first build; false when the device refused it.
bool skin_variant_buffer(SkinMeshVariant& skin_variant, unsigned int vertex_count) {
    if (!skin_variant.vertex_buffer) {
        if (
            FAILED(
                device_->CreateVertexBuffer(
                    vertex_count * sizeof(SkinVertex),
                    D3DUSAGE_WRITEONLY,
                    0,
                    D3DPOOL_DEFAULT,
                    &skin_variant.vertex_buffer))
                || !skin_variant.vertex_buffer) {
            skin_variant.vertex_buffer = nullptr;
            return false;
        }
        // our own buffer: no mirror
        Mirror* mirror = mirror_find(skin_variant.vertex_buffer, true, 0);
        if (mirror) {
            mirror->is_ring = true;
        }
    }
    return true;
}
// The vertices written into the variant's buffer; false when the lock failed.
bool skin_upload_vertices(SkinMeshVariant& skin_variant, const SkinVertex* vertices, unsigned int vertex_count) {
    BYTE* locked = nullptr;
    if (FAILED(skin_variant.vertex_buffer->Lock(0, vertex_count * sizeof(SkinVertex), &locked, 0)) || !locked) {
        return false;
    }
    std::memcpy(locked, vertices, vertex_count * sizeof(SkinVertex));
    skin_variant.vertex_buffer->Unlock();
    return true;
}
// The bone field of entry `entry` (second: of its second bone).
unsigned int skin_entry_bone(const std::uint8_t* bone_entries, int bone_shift, unsigned int entry, int second) {
    std::uint16_t entry_bits = skin_read_unaligned<std::uint16_t>(
        bone_entries + entry * kSkinBoneEntryBytes + (second ? sizeof(std::uint16_t) : 0));
    return (entry_bits >> bone_shift) & kSkinBoneMask;
}
// The variant's constant slot for a bone field, given at the field's first use; -1 when the palette has no slot left.
// The bone is the field, or the remap table's halfword for it, taken whole as the client takes it (it indexes its
// palette with all 16 bits); fields that name one bone share its slot.
int skin_bone_slot(SkinMeshVariant& skin_variant, unsigned int field, const std::uint16_t* remap_table) {
    if (skin_variant.slot_of[field] != kSkinNoSlot) {
        return skin_variant.slot_of[field];
    }
    const unsigned int bone = remap_table ? remap_table[field] : field;
    int slot = 0;
    while (slot < skin_variant.slot_count && skin_variant.bone_of[slot] != bone) {
        ++slot;
    }
    if (slot == skin_variant.slot_count) {
        if (skin_variant.slot_count >= skin_max_bones_) {
            return -1;
        }
        skin_variant.bone_of[skin_variant.slot_count++] = static_cast<std::uint16_t>(bone);
    }
    skin_variant.slot_of[field] = static_cast<std::uint8_t>(slot);
    return slot;
}
// Builds one variant's static buffer. bone bits: 0-6 for the main copy, 7-13 for the mirrored one.
bool skin_mesh_build_variant(
    SkinMesh& skin_mesh,
    int variant,
    const std::uint8_t* records,
    const std::uint8_t* bone_entries,
    const std::uint16_t* remap_table,
    const std::uint16_t* extra_list) {
    SkinMeshVariant& skin_variant = skin_mesh.variants[variant];
    std::memset(skin_variant.slot_of, kSkinNoSlot, sizeof(skin_variant.slot_of));
    skin_variant.slot_count = 0;
    skin_variant.built = false;
    int bone_shift = variant ? kSkinMirroredBoneShift : 0;
    unsigned int vertex_count = skin_mesh.vertex_count;
    SkinVertex* vertices = static_cast<SkinVertex*>(std::malloc(vertex_count * sizeof(SkinVertex)));
    if (!vertices) {
        return false;
    }
    std::memset(vertices, 0, vertex_count * sizeof(SkinVertex));
    const std::uint8_t* record = records;
    bool failed = false;
    // the single-bone records first, then the two-bone ones: a bone entry a record, in the same order
    for (
        unsigned int source = 0;
        source < skin_mesh.one_bone_vertices + skin_mesh.two_bone_vertices && !failed;
        ++source) {
        SkinVertex& vertex = vertices[source];
        int slot_a = skin_bone_slot(skin_variant, skin_entry_bone(bone_entries, bone_shift, source, 0), remap_table);
        if (slot_a < 0) {
            failed = true;
            break;
        }
        if (source < skin_mesh.one_bone_vertices) {
            skin_vertex_one_bone(vertex, record, slot_a);
            record += kSkinOneBoneRecordBytes;
        } else {
            int slot_b = skin_bone_slot(
                skin_variant, skin_entry_bone(bone_entries, bone_shift, source, 1), remap_table);
            if (slot_b < 0) {
                failed = true;
                break;
            }
            skin_vertex_two_bones(vertex, record, slot_a, slot_b);
            record += kSkinTwoBoneRecordBytes;
        }
    }
    for (unsigned int extra = 0; extra < skin_mesh.extras && !failed; ++extra) {
        unsigned int copied_vertex = extra_list ? extra_list[extra] : 0;
        if (copied_vertex >= skin_mesh.one_bone_vertices + skin_mesh.two_bone_vertices) {
            failed = true;
            break;
        }
        vertices[skin_mesh.one_bone_vertices + skin_mesh.two_bone_vertices + extra] = vertices[copied_vertex];
    }
    if (failed) {
        std::free(vertices);
        ++lagb_skin_stats.too_many_bones;
        return false;
    }
    if (!skin_variant_buffer(skin_variant, vertex_count)) {
        std::free(vertices);
        return false;
    }
    if (!skin_upload_vertices(skin_variant, vertices, vertex_count)) {
        std::free(vertices);
        return false;
    }
    // nothing reads the vertices again but a debug build's validation (`skin validate`), which keeps them: then there
    // is nothing left to free
    LAGB_DEBUG_ONLY(debug_skin_keep_vertices(&skin_variant, vertices));
    LAGB_DEBUG_ONLY(vertices = nullptr);
    std::free(vertices);
    skin_variant.palette_serial = 0;
    skin_variant.built = true;
    return true;
}

// The most bones a mesh may name, from the device caps at the first build.
void skin_read_caps() {
    static bool caps_done = false;
    if (!caps_done && device_) {
        caps_done = true;
        D3DCAPS8 caps;
        std::memset(&caps, 0, sizeof(caps));
        if (
            SUCCEEDED(device_->GetDeviceCaps(&caps))
                && caps.MaxVertexShaderConst >= kSkinBoneBase + kSkinRegistersPerBone) {
            int bones = static_cast<int>((caps.MaxVertexShaderConst - kSkinBoneBase) / kSkinRegistersPerBone);
            skin_max_bones_ = bones < static_cast<int>(kSkinMaxBones) ? bones : static_cast<int>(kSkinMaxBones);
        }
    }
}
// Whether the entry of this resource still has the same mesh object, handle and vertex count.
bool skin_entry_current(const SkinMesh* skin_mesh, const std::uint8_t* mesh, const std::uint16_t* counts) {
    unsigned int extras = skin_read_unaligned<unsigned int>(mesh + kSkinMeshExtraCountOffset);
    // The client rotates the position and normal buffers between refreshes (the +0x44 pointer alternates), so they
    // are not identity.
    bool same = skin_mesh->mesh == mesh
        && skin_mesh->handle == skin_read_unaligned<DWORD>(mesh + kSkinMeshHandleOffset)
        && counts
        && skin_mesh->vertex_count
            == static_cast<unsigned int>(counts[kSkinOneBoneRecords]) + counts[kSkinTwoBoneRecords] + extras;
    return same;
}
// A place for a new entry: one a dropped entry left, else the next of the last block, else the first of a new block;
// null when the memory for a block cannot be had.
SkinMesh* skin_mesh_place() {
    if (SkinMesh* dropped = skin_free_meshes_) {
        skin_free_meshes_ = dropped->next_free;
        return dropped;
    }
    if (!skin_mesh_blocks_.count() || skin_mesh_block_used_ == kSkinMeshesPerBlock) {
        SkinMeshBlock* block = static_cast<SkinMeshBlock*>(std::malloc(sizeof(SkinMeshBlock)));
        SkinMeshBlock** listed = block ? skin_mesh_blocks_.push() : nullptr;
        if (!listed) {
            std::free(block);
            return nullptr;
        }
        *listed = block;
        skin_mesh_block_used_ = 0;
    }
    return &skin_mesh_blocks_[skin_mesh_blocks_.count() - 1]->entries[skin_mesh_block_used_++];
}
// A new entry of a mesh resource and its mesh object, found by both from here on; null when memory cannot be had (the
// client then draws the mesh, as one the builder declined).
SkinMesh* skin_mesh_new(void* resource, const std::uint8_t* mesh) {
    const std::uintptr_t resource_key = reinterpret_cast<std::uintptr_t>(resource);
    const std::uintptr_t mesh_key = reinterpret_cast<std::uintptr_t>(mesh);
    SkinMesh* skin_mesh = skin_mesh_place();
    if (!skin_mesh) {
        return nullptr;
    }
    std::memset(skin_mesh, 0, sizeof(*skin_mesh));
    SkinMesh** by_resource = skin_meshes_by_resource_.insert(resource_key);
    SkinMesh** by_object = by_resource ? skin_meshes_by_object_.insert(mesh_key) : nullptr;
    if (!by_object) {
        if (by_resource) {
            skin_meshes_by_resource_.erase(resource_key);
        }
        skin_mesh->next_free = skin_free_meshes_;
        skin_free_meshes_ = skin_mesh;
        return nullptr;
    }
    skin_mesh->resource = resource;
    skin_mesh->mesh = mesh;
    *by_resource = skin_mesh;
    *by_object = skin_mesh;
    return skin_mesh;
}
// The entry built: drawn from here on, and found by its shader handle. A handle is one live shader's (each mesh object
// makes its own, and its destructor deletes it), so another built entry holding it was left by a mesh object that is
// gone or has another shader now: it goes. False when the handle's index could get no memory: the entry goes, and the
// client draws the mesh.
bool skin_mesh_built(SkinMesh* skin_mesh) {
    if (skin_mesh->handle) {
        SkinMesh** holder = skin_meshes_by_handle_.find(skin_mesh->handle);
        if (holder && *holder != skin_mesh) {
            skin_mesh_drop(**holder);
        }
        holder = skin_meshes_by_handle_.insert(skin_mesh->handle);
        if (!holder) {
            skin_mesh_drop(*skin_mesh);
            return false;
        }
        *holder = skin_mesh;
    }
    skin_mesh->valid = true;
    ++skin_live_meshes_;
    return true;
}
// The mesh's static buffers: the plain variant, and the mirrored one when the mesh has it; false when one failed
// (counted; a built variant is released).
bool skin_mesh_build_variants(
    SkinMesh* skin_mesh,
    const std::uint8_t* records,
    const std::uint8_t* mirrored_records,
    const std::uint8_t* bone_entries,
    const std::uint16_t* remap_table,
    const std::uint16_t* extra_list,
    bool mirrored) {
    constexpr int kPlainVariant = 0;
    constexpr int kMirroredVariant = 1;
    if (!skin_mesh_build_variant(*skin_mesh, kPlainVariant, records, bone_entries, remap_table, extra_list)) {
        ++lagb_skin_stats.build_failed;
        return false;
    }
    // the plain variant was built: release it
    if (
        mirrored
            && !skin_mesh_build_variant(
                *skin_mesh, kMirroredVariant, mirrored_records, bone_entries, remap_table, extra_list)) {
        ++lagb_skin_stats.build_failed;
        skin_mesh_drop(*skin_mesh);
        return false;
    }
    return true;
}
// The entry of a mesh resource, built at its first refresh with a finished mesh object, and built again when the
// resource names another mesh object, handle or vertex count. Null when there is none to draw with: the mesh object
// is not ready, a pointer is missing, the counts are out of range, or a buffer, a slot or memory could not be had.
SkinMesh* skin_mesh_build(void* resource) {
    skin_read_caps();
    SkinMesh* skin_mesh = skin_mesh_find(resource);
    const std::uint8_t* resource_bytes = static_cast<const std::uint8_t*>(resource);
    const std::uint8_t* mesh = skin_read_unaligned<const std::uint8_t*>(resource_bytes + kSkinResourceMeshObjectOffset);
    // not built yet: try again at a later refresh
    if (!mesh || mesh[kSkinMeshReadyOffset] != kSkinMeshReady) {
        return nullptr;
    }
    const std::uint16_t* counts = skin_read_unaligned<const std::uint16_t*>(
        resource_bytes + kSkinResourceRecordCountsOffset);
    // the same resource: still the same mesh object, handle and buffers?
    if (skin_mesh) {
        if (skin_entry_current(skin_mesh, mesh, counts)) {
            return skin_mesh->valid ? skin_mesh : nullptr;
        }
        // rebuilt after a change behind the same resource pointer
        ++lagb_skin_audit[kSkinAuditRebuiltSameResource];
        skin_mesh_drop(*skin_mesh);
        skin_mesh = nullptr;
    }
    if (!device_) {
        return nullptr;
    }
    const std::uint8_t* bone_entries = skin_read_unaligned<const std::uint8_t*>(
        resource_bytes + kSkinResourceBoneEntriesOffset);
    const std::uint8_t* records = skin_read_unaligned<const std::uint8_t*>(mesh + kSkinMeshRecordsOffset);
    const std::uint8_t* mirrored_records = skin_read_unaligned<const std::uint8_t*>(
        mesh + kSkinMeshMirroredRecordsOffset);
    const std::uint16_t* extra_list = skin_read_unaligned<const std::uint16_t*>(mesh + kSkinMeshExtraListOffset);
    unsigned int extras = skin_read_unaligned<unsigned int>(mesh + kSkinMeshExtraCountOffset);
    unsigned int corners = skin_read_unaligned<unsigned int>(mesh + kSkinMeshCornersOffset);
    bool remapped = (resource_bytes[kSkinResourceFlagsOffset] & kSkinResourceRemapFlag) != 0;
    bool mirrored = (resource_bytes[kSkinResourceMirrorFlagsOffset] & kSkinResourceMirroredFlag) != 0;
    const std::uint16_t* remap_table = remapped ? skin_read_unaligned<const std::uint16_t*>(
        resource_bytes + kSkinResourceRemapTableOffset) : nullptr;
    if (!counts || !bone_entries || !records || (mirrored && !mirrored_records)) {
        return nullptr;
    }
    // A mesh object is one resource's: the client stores one into a type-0 resource (+0x5e) only right after making
    // it, so an entry another resource left on this mesh object was left by a release the hooks did not see: it goes.
    if (SkinMesh* left = skin_mesh_by_object(mesh)) {
        skin_mesh_drop(*left);
    }
    skin_mesh = skin_mesh_new(resource, mesh);
    if (!skin_mesh) {
        return nullptr;
    }
    skin_mesh->handle = skin_read_unaligned<DWORD>(mesh + kSkinMeshHandleOffset);
    skin_mesh->one_bone_vertices = counts[kSkinOneBoneRecords];
    skin_mesh->two_bone_vertices = counts[kSkinTwoBoneRecords];
    skin_mesh->extras = extras;
    skin_mesh->vertex_count = skin_mesh->one_bone_vertices + skin_mesh->two_bone_vertices + extras;
    skin_mesh->mirrored = mirrored;
    if (
        skin_mesh->vertex_count == 0
            || skin_mesh->vertex_count > kSkinMaxVertices
            || skin_mesh->vertex_count > corners + extras + kSkinVertexSlack) {
        ++lagb_skin_stats.build_failed;
        return nullptr;
    }
    if (
        !skin_mesh_build_variants(skin_mesh, records, mirrored_records, bone_entries, remap_table, extra_list, mirrored)
    ) {
        return nullptr;
    }
    if (!skin_mesh_built(skin_mesh)) {
        return nullptr;
    }
    ++lagb_skin_stats.meshes_built;
    return skin_mesh;
}

// Copies the matrices of the bones a variant uses from the client's palette
// into the variant's constant block: three columns per bone, for dp4 against
// (x, y, z, w) in the row-vector convention the client's skinning uses.
void skin_capture_palette(SkinMesh& skin_mesh, int variant, const float* palette) {
    SkinMeshVariant& skin_variant = skin_mesh.variants[variant];
    bool identity = skin_variant.slot_count > 0;
    float first_x = 0;
    float first_y = 0;
    float first_z = 0;
    bool scattered = false;
    for (int slot = 0; slot < skin_variant.slot_count; ++slot) {
        const float* bone_matrix = palette + kSkinPaletteFloatsPerBone * skin_variant.bone_of[slot];
        float* columns = skin_variant.palette + kSkinRegistersPerBone * kFloatsPerConstant * slot;
        for (int column = 0; column < kSkinRegistersPerBone; ++column) {
            columns[column * kFloatsPerConstant + 0] = bone_matrix[0 * kMatrixSide + column];
            columns[column * kFloatsPerConstant + 1] = bone_matrix[1 * kMatrixSide + column];
            columns[column * kFloatsPerConstant + 2] = bone_matrix[2 * kMatrixSide + column];
            columns[column * kFloatsPerConstant + 3] = bone_matrix[3 * kMatrixSide + column];
        }
        if (identity) {
            // an identity's three columns: 1 at the floats 0, 5 and 10 (column n's own component), 0 elsewhere
            for (int value = 0; value < kSkinRegistersPerBone * kFloatsPerConstant; ++value) {
                float expected = (value == 0 || value == 5 || value == 10) ? 1.0f : 0.0f;
                if (std::fabs(columns[value] - expected) > kSkinIdentityTolerance) {
                    identity = false;
                    break;
                }
            }
        }
        if (slot == 0) {
            first_x = bone_matrix[kSkinMatrixTranslation + 0];
            first_y = bone_matrix[kSkinMatrixTranslation + 1];
            first_z = bone_matrix[kSkinMatrixTranslation + 2];
        } else if (
            std::fabs(bone_matrix[kSkinMatrixTranslation + 0] - first_x) > kSkinScatteredDistance
                || std::fabs(bone_matrix[kSkinMatrixTranslation + 1] - first_y) > kSkinScatteredDistance
                || std::fabs(bone_matrix[kSkinMatrixTranslation + 2] - first_z) > kSkinScatteredDistance) {
            scattered = true;
        }
    }
    if (identity) {
        ++lagb_skin_watch[kSkinWatchIdentityCaptures];
    }
    if (scattered) {
        ++lagb_skin_watch[kSkinWatchScatteredCaptures];
    }
    ++skin_variant.palette_serial;
}

// skin_meshes_release's visit of each entry: its buffers given back
void skin_mesh_buffers_release(std::uintptr_t, SkinMesh*& skin_mesh) {
    for (int variant = 0; variant < kSkinVariants; ++variant) {
        SkinMeshVariant& skin_variant = skin_mesh->variants[variant];
        if (skin_variant.vertex_buffer) {
            LAGB_DEBUG_ONLY(debug_skin_buffer_before_unbind(kDebugSkinGpuRelease, skin_variant.vertex_buffer));
            skin_buffer_unbind(skin_variant.vertex_buffer);
            LAGB_DEBUG_ONLY(debug_skin_buffer_given_up(kDebugSkinGpuRelease, skin_variant.vertex_buffer));
            skin_variant.vertex_buffer->Release();
            skin_variant.vertex_buffer = nullptr;
        }
        LAGB_DEBUG_ONLY(debug_skin_free_vertices(&skin_variant));
        skin_variant.built = false;
    }
}
// Everything the skinning made given back (a device reset, the unload): every entry's buffers, the entries' blocks
// and indexes, the claims, the handles' answers and the shaders; the device first gets the client's constants and
// shader back.
void skin_meshes_release() {
    skin_releases_discard();
    // a debug build's pixel comparisons (`skin ab`, `zonebatch validate`) let their copies of the frame go
    LAGB_DEBUG_ONLY(debug_frame_copies_release());
    // a debug build's `debug releases` counts what still names the skinning's buffers and shader here
    LAGB_DEBUG_ONLY(debug_skin_release_begins());
    skin_meshes_by_resource_.walk(skin_mesh_buffers_release);
    // Every entry goes with its block. The shadow batcher's records name entries until its shadow_batch_reset: this
    // runs where none is replayed before that (h_Reset resets them first; Present and the unload replay nothing after
    // it).
    for (std::size_t block = 0; block < skin_mesh_blocks_.count(); ++block) {
        std::free(skin_mesh_blocks_[block]);
    }
    skin_mesh_blocks_.release();
    skin_mesh_block_used_ = 0;
    skin_free_meshes_ = nullptr;
    skin_meshes_by_resource_.release();
    skin_meshes_by_object_.release();
    skin_meshes_by_handle_.release();
    skin_live_meshes_ = 0;
    skin_claims_.release();
    lagb_skin_vbmap[kSkinClaimsNow] = 0;
    skin_handle_answers_release();
    // the skinning's shaders go below: the device first gets back the client's constants and the shader the client last
    // bound (as h_SetVertexShader does at the client's own next bind, and h_DrawIndexedPrimitive's fallback binds it)
    if (skin_vertex_shader_bound_ != -1 && !recording_ && device_) {
        skin_constants_back(device_);
        if (cache_.vertex_shader_known) {
            LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(device_, cache_.vertex_shader);
        }
    }
    for (int shader_variant = 0; shader_variant < skin_shader_variant_count_; ++shader_variant) {
        if (skin_shader_variants_[shader_variant].handle && device_) {
            device_->DeleteVertexShader(skin_shader_variants_[shader_variant].handle);
        }
    }
    skin_shader_variants_.release();
    skin_shader_variant_count_ = 0;
    skin_variant_by_key_.release();
    // the notes name nothing that is gone; the cache's shader may be one of the deleted ones (a refresh reads the
    // device back), and where the cache did not know the client's shader a deleted one stays bound until the client's
    // next bind
    skin_current_mesh_ = nullptr;
    skin_vertex_shader_bound_ = -1;
    skin_vertex_buffer_bound_ = nullptr;
    cache_.vertex_shader_known = false;
}

// the skinning switched on or off (`skin on|off`, taken by skin_frame_request)
void skin_set(bool on) {
    lagb_skin = on ? 1 : 0;
    // the client's uploads resume at its next refresh; the device may hold the skinning shader and buffer, so its next
    // binds are not redundant
    if (!on) {
        skin_vertex_shader_bound_ = -1;
        skin_vertex_buffer_bound_ = nullptr;
        cache_.vertex_shader_known = false;
        cache_.stream_known[0] = false;
    }
}
volatile LONG skin_asked_ = kSkinNotAsked;
// `skin on|off` as the Lua asked it (skin_asked_), at the frame's end on the render thread, between its draws
void skin_frame_request() {
    const LONG asked = InterlockedExchange(&skin_asked_, kSkinNotAsked);
    if (asked != kSkinNotAsked) {
        skin_set(asked != 0);
    }
}

// the buffers this mesh object names now are its own: any other entry still claiming one (a model that unloaded
// without a refresh of its resource, or a hand-off) lets go, before the build
void skin_release_other_claims(void* resource) {
    const std::uint8_t* mesh_object = skin_read_unaligned<const std::uint8_t*>(
        static_cast<const std::uint8_t*>(resource) + kSkinResourceMeshObjectOffset);
    SkinMesh* own_entry = skin_mesh_find(resource);
    if (mesh_object) {
        static const int kBufferOffsets[kSkinClaimedBuffers] = {
            kSkinMeshPositionsOffset,
            kSkinMeshNormalsOffset,
            kSkinMeshMirroredPositionsOffset,
            kSkinMeshMirroredNormalsOffset
        };
        for (int named = 0; named < kSkinClaimedBuffers; ++named) {
            void* buffer = skin_read_unaligned<void*>(mesh_object + kBufferOffsets[named]);
            SkinClaim* mapping = skin_claim_find(buffer);
            if (mapping && mapping->mesh != own_entry) {
                skin_claim_kill(mapping);
            }
        }
    }
}
// The mesh's buffers claimed by it, each as what it holds (SkinClaimedBuffer; the uploads of positions and normals are
// both skipped while the mesh is drawn by the shader); false when the map could get no memory for one of them. Half a
// mesh mapped would upload half of itself: then the entry goes with all its claims, and the client's routine skins
// and uploads this refresh as for a mesh the builder declined.
bool skin_map_buffers(
    SkinMesh* skin_mesh, void* positions, void* normals, void* mirrored_positions, void* mirrored_normals) {
    bool mapped = skin_claim_make(positions, skin_mesh, kSkinClaimedPositions)
        && skin_claim_make(normals, skin_mesh, kSkinClaimedNormals);
    if (mapped && skin_mesh->mirrored) {
        mapped = skin_claim_make(mirrored_positions, skin_mesh, kSkinClaimedMirroredPositions)
            && skin_claim_make(mirrored_normals, skin_mesh, kSkinClaimedMirroredNormals);
    }
    if (!mapped) {
        skin_mesh_drop(*skin_mesh);
    }
    return mapped;
}
// The refresh of one mesh with GPU skinning: its buffers are mapped to the
// mesh, the palette captured, and the client's own skinning either skipped
// (its uploads with it) or run for a debug build's validation.
void __attribute__((thiscall)) skin_mesh_refresh(void* resource) {
    EntryGuard guard;
    bool mesh_refreshed_here = lagb_skin != 0;
    // a debug build's validation (`skin validate on`) refreshes the meshes here with the skinning off too
    LAGB_DEBUG_ONLY(if (lagb_skin_validate) { mesh_refreshed_here = true; });
    if (!mesh_refreshed_here || !skin_client_palette_ || !device_) {
        skin_refresh_original_(resource);
        return;
    }
    skin_releases_apply();
    skin_release_other_claims(resource);
    SkinMesh* skin_mesh = skin_mesh_build(resource);
    const float* palette = reinterpret_cast<const float*>(*skin_client_palette_);
    // the mesh object is mid-rebuild (gear swap) or has no palette: the client skins and uploads; a built entry would
    // still take the draw with its last palette (a mesh drawn in a stale pose until the next good refresh), so it goes,
    // rebuilt from scratch at the next good refresh
    if (!skin_mesh || !palette) {
        SkinMesh* existing = skin_mesh_find(resource);
        if (existing && existing->valid) {
            skin_mesh_drop(*existing);
        }
        skin_refresh_original_(resource);
        return;
    }
    skin_mesh->refresh_frame = lagb_dev.present;
    const std::uint8_t* mesh = skin_mesh->mesh;
    void* positions = skin_read_unaligned<void*>(mesh + kSkinMeshPositionsOffset);
    void* normals = skin_read_unaligned<void*>(mesh + kSkinMeshNormalsOffset);
    void* mirrored_positions = skin_read_unaligned<void*>(mesh + kSkinMeshMirroredPositionsOffset);
    void* mirrored_normals = skin_read_unaligned<void*>(mesh + kSkinMeshMirroredNormalsOffset);
    if (!skin_map_buffers(skin_mesh, positions, normals, mirrored_positions, mirrored_normals)) {
        skin_refresh_original_(resource);
        return;
    }
    skin_capture_palette(*skin_mesh, 0, palette);
    if (skin_mesh->mirrored) {
        skin_capture_palette(*skin_mesh, 1, palette);
    }
    ++lagb_skin_stats.refreshes_gpu;
    // a newly built mesh: the client's routine runs twice with its uploads, so whatever it sets up on first load is
    // set (without this, actors loaded after a zone change are not drawn under native Direct3D 8)
    if (skin_mesh->cpu_runs < kSkinClientRunsAtLoad) {
        ++skin_mesh->cpu_runs;
        skin_refresh_original_(resource);
        return;
    }
    // a debug build's validation runs the client's skinning here and checks the mesh against what it writes
    LAGB_DEBUG_ONLY(debug_skin_validate_refresh(resource, skin_mesh, positions, mirrored_positions, palette));
}

// out = a b, 4 x 4 row-major
void skin_matrix_multiply(const float* a, const float* b, float* out) {
    for (int row = 0; row < kMatrixSide; ++row) {
        for (int column = 0; column < kMatrixSide; ++column) {
            float sum = 0;
            for (int term = 0; term < kMatrixSide; ++term) {
                sum += a[row * kMatrixSide + term] * b[term * kMatrixSide + column];
            }
            out[row * kMatrixSide + column] = sum;
        }
    }
}
// The first `column_count` columns of a matrix as constant registers, a column a register (for dp4 against a row
// vector); without the translation the fourth component of each is 0.
void skin_matrix_columns(const float* matrix, float* columns, int column_count, bool with_translation) {
    for (int column = 0; column < column_count; ++column) {
        columns[column * kFloatsPerConstant + 0] = matrix[0 * kMatrixSide + column];
        columns[column * kFloatsPerConstant + 1] = matrix[1 * kMatrixSide + column];
        columns[column * kFloatsPerConstant + 2] = matrix[2 * kMatrixSide + column];
        columns[column * kFloatsPerConstant + 3] = with_translation ? matrix[3 * kMatrixSide + column] : 0.0f;
    }
}
// The mesh object still names this pool buffer as its position buffer for the
// variant, and still carries the handle the entry was built with; otherwise the
// buffer has been handed to another model since the refresh. Out of line: h_DrawIndexedPrimitive and
// h_VertexBufferUnlock call it.
__attribute__((noinline)) bool skin_mesh_names_buffer(const SkinMesh& skin_mesh, int variant, void* buffer) {
    const std::uint8_t* mesh = skin_mesh.mesh;
    if (!mesh) {
        return false;
    }
    // where the mesh object names each buffer, in SkinClaimedBuffer's order
    static const int kBufferOffsetOfVariant[kSkinClaimedBuffers] = {
        kSkinMeshPositionsOffset,
        kSkinMeshMirroredPositionsOffset,
        kSkinMeshNormalsOffset,
        kSkinMeshMirroredNormalsOffset
    };
    if (skin_read_unaligned<void*>(mesh + kBufferOffsetOfVariant[variant & (kSkinClaimedBuffers - 1)]) != buffer) {
        if (lagb_skin_pool[kSkinPoolRejections] < kSkinPoolRejectionsCounted) {
            ++lagb_skin_pool[kSkinPoolRejections];
        }
        return false;
    }
    if (skin_read_unaligned<DWORD>(mesh + kSkinMeshHandleOffset) != skin_mesh.handle) {
        return false;
    }
    return true;
}
// The client uploads its CPU-skinned positions and normals right after the
// refresh; with the shader drawing the mesh those bytes are never read. The
// skip is decided per unlock, never remembered on the buffer (the pool hands
// buffers from mesh to mesh): the entry must come from a refresh in this very
// frame and the mesh object must still name the buffer in that slot.
bool skin_skips_upload(void* buffer) {
    if (!lagb_skin) {
        return false;
    }
    skin_releases_apply();
    // a debug build's validation (`skin validate on`) leaves the client's own skinning whole, its uploads with it
    LAGB_DEBUG_ONLY(if (lagb_skin_validate) { return false; });
    SkinClaim* mapping = skin_claim_find(buffer);
    if (!mapping || !mapping->mesh || !mapping->mesh->valid || mapping->mesh->cpu_runs < kSkinClientRunsAtLoad) {
        return false;
    }
    // the client wrote the buffer at a refresh the hook passed to its routine without claiming the buffer: it holds the
    // client's vertices of this frame and the claim's palette is an older refresh's, so the claim goes and the client
    // draws the buffer until a refresh claims it again
    if (mapping->stamp != lagb_dev.present) {
        skin_claim_kill(mapping);
        ++lagb_skin_watch[kSkinWatchClaimsDroppedAtUpload];
        return false;
    }
    if (!skin_mesh_names_buffer(*mapping->mesh, mapping->variant, buffer)) {
        return false;
    }
    return true;
}
// whether the cache holds every input of a skinned draw: the transforms, the lighting and ambient states, both stages'
// coordinate index and transform flags, every light's enable and every enabled light
bool skin_cache_complete(int texture0_index, int texture1_index) {
    bool complete = cache_.transform_known[D3DTS_WORLD]
        && cache_.transform_known[D3DTS_VIEW]
        && cache_.transform_known[D3DTS_PROJECTION]
        && cache_.transform_known[texture0_index]
        && cache_.transform_known[texture1_index]
        && cache_.render_state_known[D3DRS_LIGHTING]
        && cache_.render_state_known[D3DRS_AMBIENT]
        && cache_.stage_state_known[0][D3DTSS_TEXCOORDINDEX]
        && cache_.stage_state_known[1][D3DTSS_TEXCOORDINDEX]
        && cache_.stage_state_known[0][D3DTSS_TEXTURETRANSFORMFLAGS]
        && cache_.stage_state_known[1][D3DTSS_TEXTURETRANSFORMFLAGS];
    for (int light_index = 0; light_index < kSkinLightCount && complete; ++light_index) {
        if (!cache_.light_enabled_known[light_index]) {
            complete = false;
        } else if (cache_.light_enabled[light_index] && !cache_.light_known[light_index]) {
            complete = false;
        }
    }
    return complete;
}
// the matrix constants: world-view-projection, world-view rotation, world-view, texture 1 and texture 0, as columns
void skin_matrix_constants(
    float* constants,
    const float* world,
    const float* view,
    const float* projection,
    const float* texture0,
    const float* texture1) {
    // how many columns each matrix takes of the constants (the layout above skin_vertex_shader_build)
    constexpr int kFourColumns = 4;
    constexpr int kThreeColumns = 3;
    float world_view[kMatrixFloats];
    float world_view_projection[kMatrixFloats];
    skin_matrix_multiply(world, view, world_view);
    skin_matrix_multiply(world_view, projection, world_view_projection);
    skin_matrix_columns(
        world_view_projection, constants + kSkinConstantWorldViewProjection * kFloatsPerConstant, kFourColumns, true);
    skin_matrix_columns(
        world_view, constants + kSkinConstantWorldViewRotation * kFloatsPerConstant, kThreeColumns, false);
    skin_matrix_columns(world_view, constants + kSkinConstantWorldView * kFloatsPerConstant, kThreeColumns, true);
    skin_matrix_columns(texture1, constants + kSkinConstantTexture1 * kFloatsPerConstant, kThreeColumns, true);
    skin_matrix_columns(texture0, constants + kSkinConstantTexture0 * kFloatsPerConstant, kFourColumns, true);
}
// a light's four registers: [0] its direction towards the light or its position, in view space, then these three
enum SkinLightRow { kSkinLightDiffuseRow = 1, kSkinLightAttenuationRow = 2, kSkinLightAmbientRow = 3 };
constexpr int kSkinAxes = 3;  // x, y and z; a colour's red, green and blue
// A directional light's constants and type; its ambient goes into the sum. A light without a direction stays off.
void skin_directional_light(
    const D3DLIGHT8& light,
    const float* view,
    const float* diffuse_material,
    const float* ambient_material,
    float* light_constants,
    float* ambient,
    unsigned char& type) {
    float* diffuse = light_constants + kSkinLightDiffuseRow * kFloatsPerConstant;
    // the direction in view space (row vector by the view rotation), towards the light
    float direction[kSkinAxes];
    for (int axis = 0; axis < kSkinAxes; ++axis) {
        direction[axis] = light.Direction.x * view[0 * kMatrixSide + axis]
            + light.Direction.y * view[1 * kMatrixSide + axis]
            + light.Direction.z * view[2 * kMatrixSide + axis];
    }
    float length_squared = direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2];
    if (length_squared <= 0) {
        return;
    }
    float inverse_length = 1.0f / std::sqrt(length_squared);
    light_constants[0] = -direction[0] * inverse_length;
    light_constants[1] = -direction[1] * inverse_length;
    light_constants[2] = -direction[2] * inverse_length;
    type = kSkinLightDirectional;
    diffuse[0] = light.Diffuse.r * diffuse_material[0];
    diffuse[1] = light.Diffuse.g * diffuse_material[1];
    diffuse[2] = light.Diffuse.b * diffuse_material[2];
    ambient[0] += light.Ambient.r * ambient_material[0];
    ambient[1] += light.Ambient.g * ambient_material[1];
    ambient[2] += light.Ambient.b * ambient_material[2];
}
// A point light's constants and type: the position in view space; attenuation and ambient applied per vertex
void skin_point_light(
    const D3DLIGHT8& light,
    const float* view,
    const float* diffuse_material,
    const float* ambient_material,
    float* light_constants,
    unsigned char& type) {
    float* diffuse = light_constants + kSkinLightDiffuseRow * kFloatsPerConstant;
    float* attenuation = light_constants + kSkinLightAttenuationRow * kFloatsPerConstant;
    float* light_ambient = light_constants + kSkinLightAmbientRow * kFloatsPerConstant;
    ++lagb_skin_stats.point_lights_seen;
    type = kSkinLightPoint;
    // the position in view space: the view matrix's 3x3 and its translation row
    for (int axis = 0; axis < kSkinAxes; ++axis) {
        light_constants[axis] = light.Position.x * view[0 * kMatrixSide + axis]
            + light.Position.y * view[1 * kMatrixSide + axis]
            + light.Position.z * view[2 * kMatrixSide + axis]
            + view[3 * kMatrixSide + axis];
    }
    diffuse[0] = light.Diffuse.r * diffuse_material[0];
    diffuse[1] = light.Diffuse.g * diffuse_material[1];
    diffuse[2] = light.Diffuse.b * diffuse_material[2];
    attenuation[0] = light.Attenuation0;
    attenuation[1] = light.Attenuation1;
    attenuation[2] = light.Attenuation2;
    attenuation[3] = light.Range;
    light_ambient[0] = light.Ambient.r * ambient_material[0];
    light_ambient[1] = light.Ambient.g * ambient_material[1];
    light_ambient[2] = light.Ambient.b * ambient_material[2];
}
// The light constants and the light configuration (each enabled light's type): with lighting on, the ambient sum and
// the material's alpha in c13; with it off, c13 is 1.
void skin_light_constants(
    float* constants,
    DWORD lighting_state,
    DWORD ambient_state,
    const BOOL* light_enabled,
    const D3DLIGHT8* lights,
    const D3DMATERIAL8& material,
    const float* view,
    unsigned char* light_types) {
    bool lighting = lighting_state != 0;
    const float* diffuse_material = &material.Diffuse.r;
    const float* ambient_material = &material.Ambient.r;
    const float* emissive_material = &material.Emissive.r;
    // a D3DCOLOR's channels: red from bit 16, green from bit 8, blue the lowest byte
    constexpr unsigned kColourRedShift = 16;
    constexpr unsigned kColourGreenShift = 8;
    constexpr DWORD kColourChannelMask = 0xff;
    float ambient[kSkinAxes] = { 0, 0, 0 };
    if (lighting) {
        DWORD ambient_colour = ambient_state;
        float global_ambient[kSkinAxes] = {
            ((ambient_colour >> kColourRedShift) & kColourChannelMask) / kSkinColourChannelMax,
            ((ambient_colour >> kColourGreenShift) & kColourChannelMask) / kSkinColourChannelMax,
            (ambient_colour & kColourChannelMask) / kSkinColourChannelMax
        };
        for (int channel = 0; channel < kSkinAxes; ++channel) {
            ambient[channel] = global_ambient[channel] * ambient_material[channel] + emissive_material[channel];
        }
        for (int light_index = 0; light_index < kSkinLightCount; ++light_index) {
            float* light_constants = constants + (
                kSkinLightBase + kSkinRegistersPerLight * light_index) * kFloatsPerConstant;
            if (!light_enabled[light_index]) {
                continue;
            }
            const D3DLIGHT8& light = lights[light_index];
            if (light.Type == D3DLIGHT_DIRECTIONAL) {
                skin_directional_light(
                    light,
                    view,
                    diffuse_material,
                    ambient_material,
                    light_constants,
                    ambient,
                    light_types[light_index]);
            } else if (light.Type == D3DLIGHT_POINT) {
                skin_point_light(
                    light, view, diffuse_material, ambient_material, light_constants, light_types[light_index]);
            } else {
                // a spot light: the client never passes one (its SetLight wrapper rejects type 2); counted, not lit
                ++lagb_skin_audit[kSkinAuditSpotLights];
            }
        }
        float alpha = diffuse_material[3];
        if (alpha < 0) {
            alpha = 0;
        }
        if (alpha > 1) {
            alpha = 1;
        }
        constants[kSkinConstantAmbient * kFloatsPerConstant + 0] = ambient[0];
        constants[kSkinConstantAmbient * kFloatsPerConstant + 1] = ambient[1];
        constants[kSkinConstantAmbient * kFloatsPerConstant + 2] = ambient[2];
        constants[kSkinConstantAmbient * kFloatsPerConstant + 3] = alpha;
    } else {
        constants[kSkinConstantAmbient * kFloatsPerConstant + 0] =
            constants[kSkinConstantAmbient * kFloatsPerConstant + 1] =
                constants[kSkinConstantAmbient * kFloatsPerConstant + 2] = 1.0f;
        constants[kSkinConstantAmbient * kFloatsPerConstant + 3] = 1.0f;
    }
}
// the shader always normalises; counted if the client ever draws without
void skin_audit_normalize(IDirect3DDevice8* device) {
    DWORD normalize = 1;
    LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(device, D3DRS_NORMALIZENORMALS, &normalize);
    if (!normalize) {
        ++lagb_skin_audit[kSkinAuditNoNormalize];
    }
}
// A new light configuration: its shader assembled, dropping lights from the top while it exceeds the vs_1_1 limit, and
// created; its variant, or -1 when the memory for its place cannot be had (the client then draws).
int skin_variant_build(IDirect3DDevice8* device, unsigned key, const unsigned char* light_types) {
    int* known = skin_variant_by_key_.insert(key + kSkinVariantKeyOffset);
    SkinShaderVariant* made = known ? skin_shader_variants_.push() : nullptr;
    if (!made) {
        if (known) {
            skin_variant_by_key_.erase(key + kSkinVariantKeyOffset);
        }
        return -1;
    }
    static shader_assembly::ShaderProgram program;
    unsigned char kept_types[kSkinLightCount];
    std::memcpy(kept_types, light_types, kSkinLightCount);
    int instructions = skin_vertex_shader_build(kept_types, program);
    while (instructions > shader_assembly::kMaxInstructions) {
        int highest = kSkinLightCount - 1;
        while (highest >= 0 && !kept_types[highest]) {
            --highest;
        }
        if (highest < 0) {
            break;
        }
        kept_types[highest] = 0;
        ++lagb_skin_audit[kSkinAuditLightsDropped];
        instructions = skin_vertex_shader_build(kept_types, program);
    }
    DWORD handle = 0;
    bool failed = FAILED(
        LAGB_ORIGINAL(
            CreateVertexShaderFn, kDeviceSlotCreateVertexShader)(device, kSkinDecl, program.tokens, &handle, 0))
        || !handle;
    const int shader_variant = skin_shader_variant_count_++;
    *made = { key, failed ? 0 : handle, failed, instructions };
    *known = shader_variant;
    if (failed) {
        engine_failure(kFailureGraphics, "skinning shader");
    } else {
        lagb_skin_stats.shader_ok = 1;
    }
    return shader_variant;
}
// The shader variant of a light configuration (the key: the sum of types[i] * 3^i), made at its first draw; -1 when
// there is none to draw with.
int skin_light_variant(IDirect3DDevice8* device, const unsigned char* light_types) {
    unsigned key = 0;
    {
        unsigned power_of_three = 1;
        for (int light_index = 0; light_index < kSkinLightCount; ++light_index) {
            key += light_types[light_index] * power_of_three;
            power_of_three *= kSkinLightTypes;
        }
    }
    const int* known = skin_variant_by_key_.find(key + kSkinVariantKeyOffset);
    int shader_variant = known ? *known : skin_variant_build(device, key, light_types);
    if (shader_variant < 0) {
        return -1;
    }
    if (skin_shader_variants_[shader_variant].failed) {
        return -1;
    }
    return shader_variant;
}
// the coordinate selectors of stages 1 (c15) and 0 (c16): x the uv, y the view-space normal, z the reflection vector,
// w the view-space position; and whether each stage's texture transform applies (c14's z for stage 0, w for stage 1)
void skin_texcoord_selectors(
    float* constants,
    DWORD stage0_texcoord_index,
    DWORD stage1_texcoord_index,
    DWORD stage0_transform_flags,
    DWORD stage1_transform_flags) {
    // the two selectors in the registers' order: stage 1's (c15) first, then stage 0's (c16)
    constexpr int kSelectors = 2;
    const DWORD texcoord_indices[kSelectors] = { stage1_texcoord_index, stage0_texcoord_index };
    const int registers[kSelectors] = { kSkinConstantStage1Selector, kSkinConstantStage0Selector };
    for (int selector_index = 0; selector_index < kSelectors; ++selector_index) {
        float* selector = constants + registers[selector_index] * kFloatsPerConstant;
        DWORD generation = texcoord_indices[selector_index] & kSkinTexcoordGenerationMask;
        selector[0] = generation == D3DTSS_TCI_PASSTHRU ? 1.0f : 0.0f;
        selector[1] = generation == D3DTSS_TCI_CAMERASPACENORMAL ? 1.0f : 0.0f;
        selector[2] = generation == D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR ? 1.0f : 0.0f;
        selector[3] = generation == D3DTSS_TCI_CAMERASPACEPOSITION ? 1.0f : 0.0f;
    }
    constants[kSkinConstantFlags * kFloatsPerConstant + 0] = 0.0f;
    constants[kSkinConstantFlags * kFloatsPerConstant + 1] = 1.0f;
    constants[kSkinConstantFlags * kFloatsPerConstant + 2] = (
        stage0_transform_flags & kTransformCountMask) != 0 ? 1.0f : 0.0f;
    constants[kSkinConstantFlags * kFloatsPerConstant + 3] = (
        stage1_transform_flags & kTransformCountMask) != 0 ? 1.0f : 0.0f;
}
// fog: the factor is the shader's when the draw has linear vertex fog and no table fog; exponential vertex fog is
// counted, not reproduced
void skin_fog_constants(IDirect3DDevice8* device, float* constants) {
    float fog_start = 0;
    float fog_end = 0;
    DWORD fog_on = render_state_now(device, D3DRS_FOGENABLE);
    DWORD table_mode = render_state_now(device, D3DRS_FOGTABLEMODE);
    DWORD vertex_mode = render_state_now(device, D3DRS_FOGVERTEXMODE);
    float* fog = constants + kSkinConstantFog * kFloatsPerConstant;
    fog[0] = fog[1] = fog[2] = fog[3] = 0.0f;
    if (fog_on && table_mode == D3DFOG_NONE && vertex_mode == D3DFOG_LINEAR) {
        DWORD start_bits = render_state_now(device, D3DRS_FOGSTART);
        DWORD end_bits = render_state_now(device, D3DRS_FOGEND);
        std::memcpy(&fog_start, &start_bits, sizeof(fog_start));
        std::memcpy(&fog_end, &end_bits, sizeof(fog_end));
        if (fog_end != fog_start) {
            fog[0] = 1.0f / (fog_end - fog_start);
            fog[1] = fog_end;
            fog[2] = 1.0f;
            fog[3] = render_state_now(device, D3DRS_RANGEFOGENABLE) ? 1.0f : 0.0f;
            ++lagb_skin_audit[kSkinAuditLinearFog];
        }
    } else if (fog_on && table_mode == D3DFOG_NONE && vertex_mode) {
        ++lagb_skin_audit[kSkinAuditExponentialFog];
    }
}
// audit of the fixed-function cases the shader covers
void skin_audit_fixed_function(IDirect3DDevice8* device, DWORD stage0_texcoord_index) {
    DWORD specular = 0;
    LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(device, D3DRS_SPECULARENABLE, &specular);
    if (specular) {
        ++lagb_skin_audit[kSkinAuditSpecular];
    }
    // stage-0 texture generation (the shell overlays of effects such as Crystalline Cocoon): counted
    if (stage0_texcoord_index & kSkinTexcoordGenerationMask) {
        ++lagb_skin_audit[kSkinAuditStage0TexcoordGeneration];
    }
}
// the constants c0..c23 and the shader variant for one skinned draw, from the device state (or the cache when complete)
bool skin_draw_prepare(
    IDirect3DDevice8* device, SkinMesh& skin_mesh, int variant, float* constants, int& shader_variant_out) {
    SkinMeshVariant& skin_variant = skin_mesh.variants[variant];
    if (!skin_variant.built || !skin_variant.vertex_buffer) {
        return false;
    }
    // The cache is complete when the refresh (above) has read back what an unknown state block may have changed;
    // then the draw takes its inputs from the cache and one draw in sixty-four from the device. Otherwise the
    // device is the authority.
    static unsigned int skinned_draws = 0;
    ++skinned_draws;
    int texture0_index = D3DTS_TEXTURE0;
    int texture1_index = D3DTS_TEXTURE1;
    transform_index(D3DTS_TEXTURE0, texture0_index);
    transform_index(D3DTS_TEXTURE1, texture1_index);
    bool cache_complete = skin_cache_complete(texture0_index, texture1_index);
    bool read_device = !cache_complete || (skinned_draws & (kSkinCheckEvery - 1)) == 0;
    static const float identity[kMatrixFloats] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
    float world_read[kMatrixFloats];
    float view_read[kMatrixFloats];
    float projection_read[kMatrixFloats];
    float texture0_read[kMatrixFloats];
    float texture1_read[kMatrixFloats];
    const float* world = identity;
    const float* view = identity;
    const float* projection = identity;
    const float* texture0 = identity;
    const float* texture1 = identity;
    DWORD lighting_state = 1;
    DWORD ambient_state = 0;
    DWORD stage0_texcoord_index = 0;
    DWORD stage1_texcoord_index = 0;
    DWORD stage0_transform_flags = 0;
    DWORD stage1_transform_flags = 0;
    BOOL light_enabled[kSkinLightCount] = {};
    D3DLIGHT8 lights[kSkinLightCount];
    D3DMATERIAL8 material;
    if (!read_device) {
        // from the cache
        world = cache_.transforms[D3DTS_WORLD];
        view = cache_.transforms[D3DTS_VIEW];
        projection = cache_.transforms[D3DTS_PROJECTION];
        texture0 = cache_.transforms[texture0_index];
        texture1 = cache_.transforms[texture1_index];
        lighting_state = cache_.render_states[D3DRS_LIGHTING];
        ambient_state = cache_.render_states[D3DRS_AMBIENT];
        stage0_texcoord_index = cache_.stage_states[0][D3DTSS_TEXCOORDINDEX];
        stage1_texcoord_index = cache_.stage_states[1][D3DTSS_TEXCOORDINDEX];
        stage0_transform_flags = cache_.stage_states[0][D3DTSS_TEXTURETRANSFORMFLAGS];
        stage1_transform_flags = cache_.stage_states[1][D3DTSS_TEXTURETRANSFORMFLAGS];
        for (int light_index = 0; light_index < kSkinLightCount; ++light_index) {
            light_enabled[light_index] = cache_.light_enabled[light_index];
            if (light_enabled[light_index]) {
                lights[light_index] = cache_.light[light_index];
            } else {
                std::memset(&lights[light_index], 0, sizeof(D3DLIGHT8));
            }
        }
        std::memcpy(&material, lagb_material, sizeof(material));
    } else {
        if (
            SUCCEEDED(
                LAGB_ORIGINAL(GetTransformFn, kDeviceSlotGetTransform)(
                    device, D3DTS_WORLD, reinterpret_cast<D3DMATRIX*>(world_read)))) {
            world = world_read;
        }
        if (
            SUCCEEDED(
                LAGB_ORIGINAL(GetTransformFn, kDeviceSlotGetTransform)(
                    device, D3DTS_VIEW, reinterpret_cast<D3DMATRIX*>(view_read)))) {
            view = view_read;
        }
        if (
            SUCCEEDED(
                LAGB_ORIGINAL(GetTransformFn, kDeviceSlotGetTransform)(
                    device, D3DTS_PROJECTION, reinterpret_cast<D3DMATRIX*>(projection_read)))) {
            projection = projection_read;
        }
        if (
            SUCCEEDED(
                LAGB_ORIGINAL(GetTransformFn, kDeviceSlotGetTransform)(
                    device, D3DTS_TEXTURE0, reinterpret_cast<D3DMATRIX*>(texture0_read)))) {
            texture0 = texture0_read;
        }
        if (
            SUCCEEDED(
                LAGB_ORIGINAL(GetTransformFn, kDeviceSlotGetTransform)(
                    device, D3DTS_TEXTURE1, reinterpret_cast<D3DMATRIX*>(texture1_read)))) {
            texture1 = texture1_read;
        }
        LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(device, D3DRS_LIGHTING, &lighting_state);
        LAGB_ORIGINAL(GetRenderStateFn, kDeviceSlotGetRenderState)(device, D3DRS_AMBIENT, &ambient_state);
        LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(
            device, 0, D3DTSS_TEXCOORDINDEX, &stage0_texcoord_index);
        LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(
            device, 1, D3DTSS_TEXCOORDINDEX, &stage1_texcoord_index);
        LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(
            device, 0, D3DTSS_TEXTURETRANSFORMFLAGS, &stage0_transform_flags);
        LAGB_ORIGINAL(GetTextureStageStateFn, kDeviceSlotGetTextureStageState)(
            device, 1, D3DTSS_TEXTURETRANSFORMFLAGS, &stage1_transform_flags);
        for (int light_index = 0; light_index < kSkinLightCount; ++light_index) {
            LAGB_ORIGINAL(GetLightEnableFn, kDeviceSlotGetLightEnable)(
                device, light_index, &light_enabled[light_index]);
            std::memset(&lights[light_index], 0, sizeof(D3DLIGHT8));
            if (light_enabled[light_index]) {
                LAGB_ORIGINAL(GetLightFn, kDeviceSlotGetLight)(device, light_index, &lights[light_index]);
            }
        }
        if (FAILED(LAGB_ORIGINAL(GetMaterialFn, kDeviceSlotGetMaterial)(device, &material))) {
            std::memcpy(&material, lagb_material, sizeof(material));
        }
    }  // end of the device path
    std::memset(constants, 0, kSkinBoneBase * kFloatsPerConstant * sizeof(float));
    skin_matrix_constants(constants, world, view, projection, texture0, texture1);
    // the light configuration, which picks the shader
    unsigned char light_types[kSkinLightCount] = {};
    skin_light_constants(constants, lighting_state, ambient_state, light_enabled, lights, material, view, light_types);
    // the shader always normalises; counted if the client ever draws without
    if (read_device) {
        skin_audit_normalize(device);
    }
    int shader_variant = skin_light_variant(device, light_types);
    if (shader_variant < 0) {
        return false;
    }
    skin_texcoord_selectors(
        constants, stage0_texcoord_index, stage1_texcoord_index, stage0_transform_flags, stage1_transform_flags);
    skin_fog_constants(device, constants);
    skin_audit_fixed_function(device, stage0_texcoord_index);
    shader_variant_out = shader_variant;
    return true;
}
// the uploads and binds for one skinned draw, the constants prepared
bool skin_issue_draw(
    IDirect3DDevice8* device, SkinMesh& skin_mesh, int variant, const float* constants, int shader_variant) {
    SkinMeshVariant& skin_variant = skin_mesh.variants[variant];
    // the client's constants as the device holds them before the skinning upload, back when it binds its own shader
    if (skin_vertex_shader_bound_ == -1) {
        skin_saved_ok_ = SUCCEEDED(
            LAGB_ORIGINAL(GetConstantsFn, kDeviceSlotGetVertexShaderConstant)(
                device, 0, skin_saved_vertex_constants_, kSkinSavedConstantRegisters));
    }
    LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(device, 0, constants, kSkinBoneBase);
    if (
        (
            skin_current_mesh_ != &skin_mesh
                || skin_current_variant_ != variant
                || skin_current_palette_serial_ != skin_variant.palette_serial)) {
        LAGB_ORIGINAL(SetConstantsFn, kDeviceSlotSetVertexShaderConstant)(
            device,
            kSkinBoneBase,
            skin_variant.palette,
            static_cast<DWORD>(kSkinRegistersPerBone * skin_variant.slot_count));
        skin_current_mesh_ = &skin_mesh;
        skin_current_variant_ = variant;
        skin_current_palette_serial_ = skin_variant.palette_serial;
        ++lagb_skin_stats.palette_uploads;
    }
    if (skin_mesh.refresh_frame && lagb_dev.present - skin_mesh.refresh_frame > kSkinStaleFrames) {
        ++lagb_skin_watch[kSkinWatchStaleDraws];
    }
    {
        static unsigned issued_draws = 0;
        if (
            (++issued_draws & (kSkinCheckEvery - 1)) == 0
                && (
                    skin_vertex_shader_bound_ == shader_variant
                        || skin_vertex_buffer_bound_ == skin_variant.vertex_buffer)) {
            DWORD device_shader = 0;
            LAGB_ORIGINAL(TokenOutFn, kDeviceSlotGetVertexShader)(device, &device_shader);
            IDirect3DVertexBuffer8* device_buffer = nullptr;
            UINT stride = 0;
            if (
                SUCCEEDED(
                    LAGB_ORIGINAL(GetStreamSourceFn, kDeviceSlotGetStreamSource)(device, 0, &device_buffer, &stride))
                    && device_buffer) {
                device_buffer->Release();
            }
            // the caches say bound: is it? (a state block can rebind underneath them)
            if (
                (
                    skin_vertex_shader_bound_ == shader_variant
                        && device_shader != skin_shader_variants_[shader_variant].handle)
                    || (
                        skin_vertex_buffer_bound_ == skin_variant.vertex_buffer
                            && device_buffer != skin_variant.vertex_buffer)) {
                skin_vertex_shader_bound_ = -1;
                skin_vertex_buffer_bound_ = nullptr;
            }
        }
    }
    if (skin_vertex_shader_bound_ != shader_variant) {
        LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(
            device, skin_shader_variants_[shader_variant].handle);
        skin_vertex_shader_bound_ = shader_variant;
    }
    if (skin_vertex_buffer_bound_ != skin_variant.vertex_buffer) {
        LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(
            device, 0, skin_variant.vertex_buffer, kSkinVertexStride);
        skin_vertex_buffer_bound_ = skin_variant.vertex_buffer;
        if (!recording_) {
            cache_.stream_buffers[0] = skin_variant.vertex_buffer;
            cache_.stream_strides[0] = kSkinVertexStride;
            cache_.stream_known[0] = true;
        }
    }
    return true;
}

// One skinned draw readied on the device: its constants prepared and uploaded, its shader and buffer bound. False:
// the client draws the mesh its own way.
bool skin_mesh_draw(IDirect3DDevice8* device, SkinMesh& skin_mesh, int variant) {
    float constants[kSkinBoneBase * kFloatsPerConstant];
    int shader_variant = 0;
    if (!skin_draw_prepare(device, skin_mesh, variant, constants, shader_variant)) {
        return false;
    }
    return skin_issue_draw(device, skin_mesh, variant, constants, shader_variant);
}
// h_DrawIndexedPrimitive: an indexed draw of a buffer the skinning maps, through the skinning shader (or into the
// shadow mask's recording); true: drawn, *result the hook's answer. A draw it does not take has the client's shader and
// streams back.
bool skin_indexed_draw(
    IDirect3DDevice8* device,
    D3DPRIMITIVETYPE primitive_type,
    UINT min_index,
    UINT vertex_count,
    UINT start_index,
    UINT primitive_count,
    HRESULT* result) {
    if (lagb_skin && cache_.vertex_shader_known && cache_.stream_known[0]) {
        skin_releases_apply();
        // the claim's fields, not the pointer: an entry of the buffer map moves when the map changes
        const SkinClaim* mapping = skin_claim_find(cache_.stream_buffers[0]);
        SkinMesh* mapped_mesh = mapping ? mapping->mesh : nullptr;
        const int variant = mapping ? mapping->variant : 0;
        const unsigned int mapped_at = mapping ? mapping->stamp : 0;
        // a draw of the mesh through an incompatible handle: not covered; recorded
        if (
            mapped_mesh
                && mapped_mesh->valid
                && mapped_mesh->handle != cache_.vertex_shader
                && !skin_handle_compatible(device, cache_.vertex_shader, mapped_mesh->handle)) {
            ++lagb_skin_audit[kSkinAuditIncompatibleHandle];
        }
        // a pool buffer the mesh no longer names is another model's: its draw is the game's own
        if (
            mapped_mesh
                && variant < kSkinVariants
                && mapped_mesh->valid
                && skin_mesh_names_buffer(*mapped_mesh, variant, cache_.stream_buffers[0])
                && skin_handle_compatible(device, cache_.vertex_shader, mapped_mesh->handle)) {
            if (
                shadow_batch_take(
                    device,
                    *mapped_mesh,
                    variant,
                    primitive_type,
                    min_index,
                    vertex_count,
                    start_index,
                    primitive_count)) {
                *result = D3D_OK;
                return true;
            }
            LAGB_DEBUG_ONLY(const unsigned long long skinned_draw_start = time_stamp_counter());
            bool drawn = skin_mesh_draw(device, *mapped_mesh, variant);
            LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuSkinnedDraws] += time_stamp_counter() - skinned_draw_start);
            if (drawn) {
                ++lagb_skin_stats.draws_gpu;
                LAGB_DEBUG_ONLY(const unsigned long long draw_start = time_stamp_counter());
                HRESULT draw_result = LAGB_ORIGINAL(DrawIndexedPrimitiveFn, kDeviceSlotDrawIndexedPrimitive)(
                    device, primitive_type, min_index, vertex_count, start_index, primitive_count);
                LAGB_DEBUG_ONLY(lagb_cpu[kDebugCpuDrawIndexedPrimitiveOriginals] += time_stamp_counter() - draw_start);
                LAGB_DEBUG_ONLY(++lagb_cpu[kDebugCpuDrawIndexedPrimitiveCalls]);
                *result = draw_result;
                return true;
            }
            ++lagb_skin_stats.draws_fallback;
            LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(device, cache_.vertex_shader);
            skin_vertex_shader_bound_ = -1;
            // the client's streams 0 and 1 bound again where the cache knows them
            constexpr int kClientStreams = 2;
            for (int stream = 0; stream < kClientStreams; ++stream) {
                if (cache_.stream_known[stream]) {
                    LAGB_ORIGINAL(SetStreamSourceFn, kDeviceSlotSetStreamSource)(
                        device, stream, cache_.stream_buffers[stream], cache_.stream_strides[stream]);
                }
            }
            skin_vertex_buffer_bound_ = nullptr;
            // the client's bind of this handle was swallowed (h_SetVertexShader) for a draw the shader path does not
            // take (a pool buffer handed to another model, or an unmapped one): the device still held the previous
            // shader
        } else if (skin_mesh_by_handle(cache_.vertex_shader)) {
            LAGB_ORIGINAL(SetVertexShaderFn, kDeviceSlotSetVertexShader)(device, cache_.vertex_shader);
            skin_vertex_shader_bound_ = -1;
            if (mapped_mesh && mapped_mesh->valid) {
                ++lagb_skin_watch[kSkinWatchClientDrawsOfMapped];
                if (mapped_at == lagb_dev.present) {
                    ++lagb_skin_watch[kSkinWatchClientDrawsAfterSkip];
                }
            }
        }
    }
    return false;
}
}  // namespace
