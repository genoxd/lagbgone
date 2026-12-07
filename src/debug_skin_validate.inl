// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the debug build only: this file is included by debug.inl, which lagbgone.cpp includes when LAGB_DEBUG is set.
// ---- the skinning validation (`skin validate on|off`) ----
// what the validation has compared since the load: vertices, those more than 0.01 off on an axis, the largest error
struct DebugSkinValidation {
    unsigned int validated, mismatches;
    float max_error;
};
// read by name from outside, so with C linkage, in a block: a lone extern "C" declaration with a value draws a warning
extern "C" {
int lagb_skin_validate = 0;
DebugSkinValidation lagb_skin_validation = {};
int lagb_skin_all_unreproduced = 0;
}

namespace {
// The record parsing checked against what the client's own CPU skinning
// wrote (its output went into our mirror of the position buffer).
void skin_validate(SkinMesh& gm, int variant, const float* palette, const float* cpu_pos) {
    SkinMeshVariant& gv = gm.variants[variant];
    if (!gv.built_vertices || !cpu_pos) {
        return;
    }
    for (unsigned int i = 0; i < gm.vertex_count; ++i) {
        const SkinVertex& v = gv.built_vertices[i];
        int sa = (
            static_cast<int>(v.slot[0]) - static_cast<int>(kSkinBoneBase)
        ) / 3, sb = (static_cast<int>(v.slot[1]) - static_cast<int>(kSkinBoneBase)) / 3;
        const float* A = palette + 16 * gv.bone_of[sa];
        const float* B = palette + 16 * gv.bone_of[sb];
        float out[3];
        for (int k = 0; k < 3; ++k) {
            out[k] =
                v.position_a[0] * A[0 * 4 + k] + v.position_a[1] * A[1 * 4 + k] + v.position_a[2] * A[2 * 4 + k] +
                    v.position_a[3] * A[3 * 4 + k] + v.position_b[0] * B[0 * 4 + k] + v.position_b[1] * B[1 * 4 + k] +
                    v.position_b[2] * B[2 * 4 + k] + v.position_b[3] * B[3 * 4 + k];
        }
        float err = 0.0f;
        for (int k = 0; k < 3; ++k) {
            float e = out[k] - cpu_pos[i * 3 + k];
            if (e < 0) {
                e = -e;
            }
            if (e > err) {
                err = e;
            }
        }
        if (err > lagb_skin_validation.max_error) {
            lagb_skin_validation.max_error = err;
        }
        if (err > 0.01f) {
            ++lagb_skin_validation.mismatches;
        }
        ++lagb_skin_validation.validated;
    }
}
// One variant compared with the positions in the mirror of its position buffer, taken only while a lock of that buffer
// is open.
void validate_variant(SkinMesh& gm, int variant, void* positions, const float* palette) {
    Mirror* mirror = positions ? mirror_find(positions, false, 0) : nullptr;
    if (mirror && mirror->data && mirror->locked) {
        skin_validate(gm, variant, palette, reinterpret_cast<const float*>(mirror->data));
    }
}
int lua_api_skin_validate(lua_State* L) {
    lagb_skin_validate = lua_toboolean(L, 1) ? 1 : 0;
    lua_pushboolean(L, true);
    return 1;
}
// `skin unreproduced on|off`
int lua_api_skin_unreproduced(lua_State* L) {
    lagb_skin_all_unreproduced = lua_toboolean(L, 1) ? 1 : 0;
    lua_pushboolean(L, true);
    return 1;
}
// ---- the client's animation mode (`skin mode [1|2|3|back]`) ----
// The dword XiSkeletonActor::Draw reads to leave the skinning of an actor's draw out on some frames (modes 1, 2 and 3;
// any other value never): `mov eax, [mode]; dec eax; je; dec eax; je; dec eax; jne`, then the actor's group +0x9fc. The
// client sets it from its Config item 0x40 (3 - the item's value).
const std::uint8_t kDebugAnimationModeSignature[] = {
    0xa1, 0xcc, 0xcc, 0xcc, 0xcc, 0x48, 0x0f, 0x84, 0xcc, 0xcc, 0xcc, 0xcc, 0x48, 0x0f, 0x84, 0xcc, 0xcc, 0xcc, 0xcc,
    0x48, 0x75, 0xcc, 0x8b, 0xbe, 0xfc, 0x09, 0x00, 0x00
};
constexpr int kDebugAnimationModeOperand = 1;  // the address in the `mov eax, [mode]`
constexpr int kDebugAnimationModeLeast = 1;
constexpr int kDebugAnimationModeMost = 3;
volatile LONG* debug_animation_mode_ = nullptr;
bool debug_animation_mode_looked_for_ = false;
// the client's own value, kept while `skin mode N` holds another
LONG debug_animation_mode_kept_ = 0;
bool debug_animation_mode_set_ = false;
// the mode's dword, found once by its signature; null when it does not match exactly once
volatile LONG* debug_animation_mode_find() {
    if (!debug_animation_mode_looked_for_) {
        debug_animation_mode_looked_for_ = true;
        // only "exactly one" matters: two places are enough to tell
        constexpr int kMatchesKept = 2;
        std::uint8_t* matches[kMatchesKept];
        const int count = find_wildcard_pattern(
            kDebugAnimationModeSignature, sizeof(kDebugAnimationModeSignature), matches, kMatchesKept);
        if (count == 1) {
            std::uint32_t address;
            std::memcpy(&address, matches[0] + kDebugAnimationModeOperand, sizeof(address));
            debug_animation_mode_ = reinterpret_cast<volatile LONG*>(address);
        }
    }
    return debug_animation_mode_;
}
void debug_skin_animation_mode_back() {
    if (debug_animation_mode_set_ && debug_animation_mode_) {
        InterlockedExchange(debug_animation_mode_, debug_animation_mode_kept_);
        debug_animation_mode_set_ = false;
    }
}
// `skin mode`: the mode (nil when its signature does not match once) and the client's own value while another is set;
// `skin mode N` (1 to 3): N set, the client's own value kept; `skin mode back`: the client's own value back
int lua_api_skin_animation_mode(lua_State* L) {
    volatile LONG* mode = debug_animation_mode_find();
    if (!mode) {
        lua_pushnil(L);
        return 1;
    }
    if (lua_isnumber(L, 1)) {
        const LONG asked = static_cast<LONG>(lua_tointeger(L, 1));
        if (asked >= kDebugAnimationModeLeast && asked <= kDebugAnimationModeMost) {
            const LONG before = InterlockedExchange(mode, asked);
            if (!debug_animation_mode_set_) {
                debug_animation_mode_kept_ = before;
                debug_animation_mode_set_ = true;
            }
        }
    } else if (lua_toboolean(L, 1)) {
        debug_skin_animation_mode_back();
    }
    lua_pushinteger(L, static_cast<lua_Integer>(*mode));
    if (debug_animation_mode_set_) {
        lua_pushinteger(L, static_cast<lua_Integer>(debug_animation_mode_kept_));
        return 2;
    }
    return 1;
}
// `skin validate` alone: whether the validation is on, and what it has compared
int lua_api_skin_validate_stats(lua_State* L) {
    lua_newtable(L);
    lua_pushboolean(L, lagb_skin_validate != 0);
    lua_setfield(L, -2, "on");
    lua_pushinteger(L, static_cast<lua_Integer>(lagb_skin_validation.validated));
    lua_setfield(L, -2, "validated");
    lua_pushinteger(L, static_cast<lua_Integer>(lagb_skin_validation.mismatches));
    lua_setfield(L, -2, "mismatches");
    lua_pushnumber(L, lagb_skin_validation.max_error);
    lua_setfield(L, -2, "max_error");
    return 1;
}
}  // namespace

void debug_skin_validate_refresh(
    void* resource, void* mesh, void* positions, void* mirrored_positions, const float* palette) {
    if (!lagb_skin_validate) {
        return;
    }
    skin_refresh_original_(resource);
    SkinMesh& gm = *static_cast<SkinMesh*>(mesh);
    validate_variant(gm, 0, positions, palette);
    if (gm.mirrored) {
        validate_variant(gm, 1, mirrored_positions, palette);
    }
}
void debug_skin_keep_vertices(void* variant, void* vertices) {
    SkinMeshVariant& gv = *static_cast<SkinMeshVariant*>(variant);
    if (gv.built_vertices) {
        std::free(gv.built_vertices);
    }
    gv.built_vertices = static_cast<SkinVertex*>(vertices);
}
void debug_skin_free_vertices(void* variant) {
    SkinMeshVariant& gv = *static_cast<SkinMeshVariant*>(variant);
    if (gv.built_vertices) {
        std::free(gv.built_vertices);
        gv.built_vertices = nullptr;
    }
}
