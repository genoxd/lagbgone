// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the actor glow (glow.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "glow.h"
#include "step.h"
namespace {
// ---- the avatar glow through targets of its own ----------------------------------------------------------------
// The client builds an avatar's glow from a 256 x 256 copy of the actor's offscreen image
// (ActorImageHelper::ShrinkImage: one bilinear quad from the world texture) and draws that copy back over the whole
// viewport n times, shifted around a circle by a fixed number of pixels and tinted from the avatar's resource
// (ActorImageHelper::DrawTintedRing); the last copy is opaque with an alpha test, and the actor's own image is
// composited over it. That is sized for a 512-wide frame: on a wide frame the shrink reads a few of every hundred
// pixels, the copies come back as blocks and the ring is far tighter than meant. `glow on` replaces the two passes:
// the shrink runs in 2:1 steps through targets of the addon's own down to the offscreen image's size / div (a
// destination pixel centre on the corner shared by four source texels, so each bilinear tap is their mean), and the
// ring draws from the last of them with its shifts times the spread (glow_ring). Spread 0 is the ring's viewport width
// x 1.85 / 3840: 1.85 at a 3840-wide viewport, in proportion on other widths; a spread above 0 is used as it is, at
// every width. Gate, resource layout and states are the client's own. `glow on|off` and `glow div` are asked from the
// Lua and taken at the frame's end (glow_frame_request, glow_divisor_apply); the pass hooks go in at the first `glow
// on`.
extern "C" {
int lagb_glow = 0;
volatile LONG lagb_glow_req = kGlowNotAsked;
int lagb_glow_div = 2;
}
// the `glow div` asked from Lua and not yet taken (glow_divisor_apply); 0: nothing asked
volatile LONG glow_divisor_asked_ = 0;
extern "C" {
float lagb_glow_spread = 0.0f;
// [0] shrinks drawn by the addon, [1] rings, [2] copies, [3] helper width, [4] height, [5] failures, [6] hooks on
// (bits), [7] calls left to the client while on
unsigned int lagb_glow_stats[kGlowStats] = {};
// What lagb_glow_stats holds, by position
enum GlowStat {
    kGlowStatShrinks = 0,
    kGlowStatRings = 1,
    kGlowStatCopies = 2,
    kGlowStatTargetWidth = 3,
    kGlowStatTargetHeight = 4,
    kGlowStatFailures = 5,
    kGlowStatHooksOn = 6,  // the two tick hooks in place (bits)
    kGlowStatLeftToClient = 7
};
}
// the client's objects as the glow reads them: the settings object's table (glow_config_), the image helper (the pass
// hooks' this) inside its owner, the avatar's resource with its count of copies and its colour list
constexpr int kGlowConfigTableIndex = 1;  // the table's pointer at object +4
constexpr int kGlowConfigEntry = 0xc8;
constexpr int kGlowConfigEntryBytes = 0x2c;
constexpr int kGlowConfigValueOffset = 8;
constexpr int kGlowHelperInOwner = 0x9c;
constexpr int kGlowHelperHandleOffset = 4;
constexpr int kGlowHelperCounterOffset = 8;  // the ring's angle
constexpr int kGlowOwnerImageOffset = 0x7c;  // the offscreen image
constexpr int kGlowCopyCountOffset = 0x31;
constexpr int kGlowColourListOffset = 0x40;
constexpr int kGlowColourEntryBytes = 8;  // r, g, b, a and the next entry's shift (a float)
constexpr int kGlowTargets = 4;  // the 2:1 chain's targets, at most
constexpr unsigned kGlowShrinkPerStep = 2;
constexpr UINT kGlowQuadTriangles = 2;
constexpr int kGlowQuadVertices = 4;
constexpr float kGlowHalfTexel = 0.5f;  // a destination pixel centre on the corner shared by four source texels
constexpr DWORD kGlowWhite = 0xffffffffu;
constexpr float kGlowDegreesPerTurn = 360.0f;
constexpr float kGlowDegreesPerHalfTurn = 180.0f;
constexpr float kGlowPi = 3.14159265f;
constexpr float kGlowShiftScale = 0.0625f;  // a colour entry's shift, to viewport pixels before the spread
constexpr DWORD kGlowOpaqueAlphaRef = 0x60;  // the last copy's alpha test, as the client's pass leaves it
// spread 0: 1.85 at a 3840-wide viewport, in proportion on other widths
constexpr float kGlowDefaultSpread = 1.85f;
constexpr float kGlowDefaultSpreadWidth = 3840.0f;
// ActorImageHelper::ShrinkImage: sub esp,0x70; push esi; push 0xc8; mov esi,ecx; call GetConfig
const std::uint8_t kGlowShrinkSignature[] = {
    0x83, 0xec, 0x70, 0x56, 0x68, 0xc8, 0x00, 0x00, 0x00, 0x8b, 0xf1, 0xe8, 0xcc, 0xcc, 0xcc, 0xcc, 0x83, 0xc4, 0x04,
    0x85, 0xc0, 0x74, 0x19, 0x8b, 0x46, 0x04
};
// ActorImageHelper::DrawTintedRing
const std::uint8_t kGlowRingSignature[] = {
    0x81, 0xec, 0xa8, 0x00, 0x00, 0x00, 0x53, 0x57, 0x8b, 0xd9, 0x68, 0xc8, 0x00, 0x00, 0x00, 0x89, 0x5c, 0x24, 0x20,
    0xe8, 0xcc, 0xcc, 0xcc, 0xcc
};
// GetConfig and SetConfigDefault beside it: both load the settings object's global first
const std::uint8_t kGlowSettingsReaderSignature[] = {
    0x8b, 0x0d, 0xcc, 0xcc, 0xcc, 0xcc, 0x85, 0xc9, 0x74, 0xcc, 0x8b, 0x44, 0x24, 0x04, 0x50, 0xe8, 0xcc, 0xcc, 0xcc,
    0xcc, 0xc3, 0x83, 0xc8, 0xff, 0xc3
};
// the whole instructions each hook's jump covers: `sub esp,0x70; push esi; push 0xc8` at the shrink's entry, `sub
// esp,0xa8; push ebx; push edi` at the ring's
constexpr int kGlowShrinkEntryBytes = 9;
constexpr int kGlowRingEntryBytes = 8;
TickHook glow_shrink_entry_hook_ = {
    kGlowShrinkSignature,
    sizeof(kGlowShrinkSignature),
    kGlowShrinkEntryBytes,
    nullptr,
    nullptr,
    {},
    nullptr,
    false,
    "actor glow shrink",
    0,
    true
};
TickHook glow_ring_entry_hook_ = {
    kGlowRingSignature,
    sizeof(kGlowRingSignature),
    kGlowRingEntryBytes,
    nullptr,
    nullptr,
    {},
    nullptr,
    false,
    "actor glow ring",
    0,
    true
};
// the settings object's global: entry 0xc8 of the table at object +4, 0x2c bytes an entry, the value at +8
// (`/localconfig blureffect`)
std::uint32_t** glow_config_ = nullptr;
IDirect3DTexture8* glow_textures_[kGlowTargets] = {};
IDirect3DSurface8* glow_surfaces_[kGlowTargets] = {};
unsigned glow_widths_[kGlowTargets] = {};
unsigned glow_heights_[kGlowTargets] = {};
int glow_steps_ = 0;  // the chain's steps made: its first that many targets
// the offscreen image's size the chain was made for
unsigned glow_source_width_ = 0;
unsigned glow_source_height_ = 0;
bool glow_took_ = false;  // the shrink hook drew this pass: the ring hook draws its part
// the glow's targets given up (a device reset, the unload, and before a chain of another size is made)
void glow_release() {
    // a debug build's `debug releases` counts the textures still named by the state cache or the device here
    LAGB_DEBUG_ONLY(debug_glow_given_up());
    for (int target = 0; target < kGlowTargets; ++target) {
        if (glow_surfaces_[target]) {
            glow_surfaces_[target]->Release();
        }
        if (glow_textures_[target]) {
            glow_textures_[target]->Release();
        }
        glow_surfaces_[target] = nullptr;
        glow_textures_[target] = nullptr;
    }
    glow_steps_ = 0;
    glow_source_width_ = glow_source_height_ = 0;
    glow_took_ = false;
}
// at the frame's end (pol_frame), as `glow on|off` is: the next shrink makes its targets at the size asked for
// (glow_targets), with no glow texture bound or in the state cache by then (glow_shrink, glow_ring)
void glow_divisor_apply() {
    if (!glow_divisor_asked_) {
        return;
    }
    const LONG asked = InterlockedExchange(&glow_divisor_asked_, 0);
    if (asked) {
        lagb_glow_div = asked;
    }
}
// the client's own switch of the effect (`/localconfig blureffect`), as its settings object holds it
inline bool glow_config_on() {
    if (!glow_config_ || !*glow_config_) {
        return false;
    }
    std::uint8_t* table = reinterpret_cast<std::uint8_t*>((*glow_config_)[kGlowConfigTableIndex]);
    return table
        && *reinterpret_cast<std::uint32_t*>(
            table + kGlowConfigEntry * kGlowConfigEntryBytes + kGlowConfigValueOffset) != 0;
}
// the 2:1 chain below the offscreen image, down to its size / div
bool glow_targets(IDirect3DDevice8* device, IDirect3DTexture8* source) {
    D3DSURFACE_DESC description;
    if (!source || FAILED(source->GetLevelDesc(0, &description))) {
        return false;
    }
    // one 2:1 step a halving the divisor holds: div 2 and 3 one, 4 to 7 two, from 8 on three (kGlowTargets)
    int steps = 1;
    while (steps < kGlowTargets && static_cast<int>(kGlowShrinkPerStep << steps) <= lagb_glow_div) {
        ++steps;
    }
    if (
        glow_steps_ == steps
            && glow_source_width_ == description.Width
            && glow_source_height_ == description.Height
            && glow_textures_[steps - 1]) {
        return true;
    }
    glow_release();
    unsigned width = description.Width;
    unsigned height = description.Height;
    for (int step = 0; step < steps; ++step) {
        width = width / kGlowShrinkPerStep > 1 ? width / kGlowShrinkPerStep : 1;
        height = height / kGlowShrinkPerStep > 1 ? height / kGlowShrinkPerStep : 1;
        if (
            FAILED(
                device->CreateTexture(
                    width, height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &glow_textures_[step]))
                || !glow_textures_[step]
                || FAILED(glow_textures_[step]->GetSurfaceLevel(0, &glow_surfaces_[step]))
                || !glow_surfaces_[step]) {
            glow_release();
            ++lagb_glow_stats[kGlowStatFailures];
            engine_failure(kFailureGraphics, "glow texture");  // the client's passes run
            return false;
        }
        glow_widths_[step] = width;
        glow_heights_[step] = height;
    }
    glow_steps_ = steps;
    glow_source_width_ = description.Width;
    glow_source_height_ = description.Height;
    lagb_glow_stats[kGlowStatTargetWidth] = width;
    lagb_glow_stats[kGlowStatTargetHeight] = height;
    return true;
}
struct GlowVertex {
    float x, y, z, w;
    DWORD colour;
    float u, v;
};
// a screen-space quad in one colour, the bound texture across it from corner to corner
inline void glow_quad(IDirect3DDevice8* device, float left, float top, float right, float bottom, DWORD colour) {
    GlowVertex vertices[kGlowQuadVertices] = {
        { left, top, 0, 1, colour, 0, 0 },
        { right, top, 0, 1, colour, 1, 0 },
        { left, bottom, 0, 1, colour, 0, 1 },
        { right, bottom, 0, 1, colour, 1, 1 }
    };
    device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, kGlowQuadTriangles, vertices, sizeof(GlowVertex));
}
// for ActorImageHelper::ShrinkImage: this = the helper at owner +0x9c (its +4 the resource handle); the offscreen image
// at owner +0x7c
bool glow_shrink(void* self) {
    IDirect3DDevice8* device = device_;
    if (!device) {
        return false;
    }
    std::uint8_t* owner = static_cast<std::uint8_t*>(self) - kGlowHelperInOwner;
    void* handle = *reinterpret_cast<void**>(static_cast<std::uint8_t*>(self) + kGlowHelperHandleOffset);
    IDirect3DTexture8* source = *reinterpret_cast<IDirect3DTexture8**>(owner + kGlowOwnerImageOffset);
    // the client's gate: its own pass returns without drawing
    if (!handle || !source || !glow_config_on()) {
        return true;
    }
    if (!glow_targets(device, source)) {
        return false;
    }
    IDirect3DSurface8* client_target = nullptr;
    IDirect3DSurface8* client_depth_stencil = nullptr;
    D3DVIEWPORT8 viewport = {};
    device->GetRenderTarget(&client_target);
    device->GetDepthStencilSurface(&client_depth_stencil);
    device->GetViewport(&viewport);
    DWORD alpha_test = 0;
    DWORD alpha_blend = 0;
    device->GetRenderState(D3DRS_ALPHATESTENABLE, &alpha_test);
    device->GetRenderState(D3DRS_ALPHABLENDENABLE, &alpha_blend);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
    device->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
    device->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    device->SetPixelShader(0);
    IDirect3DTexture8* from = source;
    for (int step = 0; step < glow_steps_; ++step) {
        device->SetRenderTarget(glow_surfaces_[step], nullptr);
        D3DVIEWPORT8 target_viewport = { 0, 0, glow_widths_[step], glow_heights_[step], 0.0f, 1.0f };
        device->SetViewport(&target_viewport);
        device->SetTexture(0, from);
        glow_quad(
            device,
            -kGlowHalfTexel,
            -kGlowHalfTexel,
            static_cast<float>(glow_widths_[step]) - kGlowHalfTexel,
            static_cast<float>(glow_heights_[step]) - kGlowHalfTexel,
            kGlowWhite);
        from = glow_textures_[step];
    }
    device->SetTexture(0, nullptr);
    device->SetRenderTarget(client_target, client_depth_stencil);
    device->SetViewport(&viewport);
    if (client_target) {
        client_target->Release();
    }
    if (client_depth_stencil) {
        client_depth_stencil->Release();
    }
    // depth back on, as the client's pass leaves it
    device->SetRenderState(D3DRS_ALPHATESTENABLE, alpha_test);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, alpha_blend);
    device->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    device->SetRenderState(D3DRS_ZENABLE, TRUE);
    ++lagb_glow_stats[kGlowStatShrinks];
    return true;
}
// the ring's render states, stage states and shaders, as the client's pass sets them
void glow_ring_states(IDirect3DDevice8* device) {
    device->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
    device->SetRenderState(D3DRS_ALPHAREF, 0);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE2X);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE4X);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_TEXTURE);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
    device->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
    device->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    device->SetPixelShader(0);
}
// Copy `copy` of `copies`: shifted around the circle and tinted from its entry of the resource's list; the last one
// the image itself, opaque where its alpha passes.
void glow_ring_copy(
    IDirect3DDevice8* device,
    const std::uint8_t* resource,
    int copy,
    int copies,
    const int* counter,
    float scale,
    float width,
    float height) {
    float shift_x = 0.0f;
    float shift_y = 0.0f;
    DWORD colour = kGlowWhite;
    if (copy < copies - 1) {
        // the copy's entry: r, g, b, a bytes; its shift from the float of the entry before (resource +0x3c for the
        // first)
        const std::uint8_t* entry = resource + kGlowColourListOffset + kGlowColourEntryBytes * copy;
        float distance;
        std::memcpy(&distance, entry - sizeof(distance), sizeof(distance));
        float angle = (
            static_cast<float>(copy) * kGlowDegreesPerTurn / static_cast<float>(copies) + static_cast<float>(*counter)
        ) * kGlowPi / kGlowDegreesPerHalfTurn;
        shift_x = std::sin(angle) * distance * kGlowShiftScale * scale;
        shift_y = std::cos(angle) * distance * kGlowShiftScale * scale;
        colour = D3DCOLOR_ARGB(entry[3], entry[0], entry[1], entry[2]);
    } else {
        // the last copy: the image itself, opaque where its alpha passes
        device->SetRenderState(D3DRS_ALPHAREF, kGlowOpaqueAlphaRef);
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    }
    glow_quad(device, shift_x, shift_y, width + shift_x, height + shift_y, colour);
    ++lagb_glow_stats[kGlowStatCopies];
}
// the states the ring changed, back as the client's pass leaves them
void glow_ring_restore(IDirect3DDevice8* device) {
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHAREF, kGlowOpaqueAlphaRef);
    device->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    device->SetRenderState(D3DRS_ZENABLE, TRUE);
    device->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_ALWAYS);
}
// for ActorImageHelper::DrawTintedRing: n copies of the shrunk image over the viewport from the resource's colour list,
// the shifts scaled to the frame
bool glow_ring(void* self) {
    IDirect3DDevice8* device = device_;
    if (!device || !glow_steps_ || !glow_textures_[glow_steps_ - 1]) {
        return false;
    }
    void* handle = *reinterpret_cast<void**>(static_cast<std::uint8_t*>(self) + kGlowHelperHandleOffset);
    if (!handle || !glow_config_on()) {
        return true;
    }
    const std::uint8_t* resource = *reinterpret_cast<const std::uint8_t* const*>(handle);
    if (!resource) {
        return true;
    }
    // the shifts are in viewport pixels, times the spread (spread 0: in proportion to the viewport's width)
    int copies = resource[kGlowCopyCountOffset];
    D3DVIEWPORT8 viewport = {};
    device->GetViewport(&viewport);
    float width = static_cast<float>(viewport.Width);
    float height = static_cast<float>(viewport.Height);
    float scale = lagb_glow_spread > 0.0f ? lagb_glow_spread : width * (kGlowDefaultSpread / kGlowDefaultSpreadWidth);
    glow_ring_states(device);
    device->SetTexture(0, glow_textures_[glow_steps_ - 1]);
    // the ring's angle, advanced by the floored frame step as the client does
    int* counter = reinterpret_cast<int*>(static_cast<std::uint8_t*>(self) + kGlowHelperCounterOffset);
    for (int copy = 0; copy < copies; ++copy) {
        glow_ring_copy(device, resource, copy, copies, counter, scale, width, height);
    }
    // as glow_shrink leaves none: no glow texture stays bound, or in the state cache, after a glow pass, so one can be
    // given up between passes without a later bind of the cache's record of it handing the device a freed texture
    device->SetTexture(0, nullptr);
    // a debug build's `debug releases` counts the client's draws that come with stage 0 as the ring leaves it
    LAGB_DEBUG_ONLY(debug_glow_ring_drawn());
    // the floored step, or the 60 Hz stream above 60 fps, as the client's patched site answers
    *counter += static_cast<int>(stream_step());
    glow_ring_restore(device);
    ++lagb_glow_stats[kGlowStatRings];
    return true;
}
typedef unsigned char (__attribute__((thiscall))* GlowPassFn)(void*);
// In place of the client's two passes. The shrink: the engine's own when the glow is on and both hooks are in, the
// client's otherwise (counted while the glow is on). The ring: the engine's own after its own shrink, the client's
// after the client's.
unsigned char __attribute__((thiscall)) glow_shrink_hook(void* self) {
    EntryGuard guard;
    glow_took_ = lagb_glow && glow_ring_entry_hook_.on && glow_shrink(self);
    if (glow_took_) {
        return 1;
    }
    if (lagb_glow) {
        ++lagb_glow_stats[kGlowStatLeftToClient];
    }
    return reinterpret_cast<GlowPassFn>(glow_shrink_entry_hook_.original)(self);
}
unsigned char __attribute__((thiscall)) glow_ring_hook(void* self) {
    EntryGuard guard;
    if (glow_took_ && glow_ring(self)) {
        return 1;
    }
    return reinterpret_cast<GlowPassFn>(glow_ring_entry_hook_.original)(self);
}
// The glow's two pass hooks put in: the client's settings object found through its reader, then both entries
// hooked, or neither.
void glow_install() {
    constexpr int kMatchesKept = 4;  // GetConfig and SetConfigDefault both match; either holds the global
    constexpr int kSettingsOperandOffset = 2;  // the address in the reader's `mov ecx, [the settings object]`
    glow_shrink_entry_hook_.hook = reinterpret_cast<void*>(&glow_shrink_hook);
    glow_ring_entry_hook_.hook = reinterpret_cast<void*>(&glow_ring_hook);
    std::uint8_t* matches[kMatchesKept];
    int match_count = find_wildcard_pattern(
        kGlowSettingsReaderSignature, sizeof(kGlowSettingsReaderSignature), matches, kMatchesKept);
    glow_config_ = nullptr;
    if (match_count >= 1) {
        std::uint32_t settings_address;
        std::memcpy(&settings_address, matches[0] + kSettingsOperandOffset, sizeof(settings_address));
        glow_config_ = reinterpret_cast<std::uint32_t**>(settings_address);
    }
    if (!glow_config_) {
        engine_failure(kFailureMatch, "glow settings reader");  // `glow on` then has no effect
        return;
    }
    // without both pass entries `glow on` has no effect
    if (!tick_hook_install(glow_shrink_entry_hook_) || !tick_hook_install(glow_ring_entry_hook_)) {
        tick_hook_remove(glow_shrink_entry_hook_);
        tick_hook_remove(glow_ring_entry_hook_);
    }
    // kGlowStatHooksOn's bits: the shrink's hook, the ring's
    constexpr unsigned kShrinkHookBit = 1u;
    constexpr unsigned kRingHookBit = 2u;
    lagb_glow_stats[kGlowStatHooksOn] = (glow_shrink_entry_hook_.on ? kShrinkHookBit : 0u)
        | (glow_ring_entry_hook_.on ? kRingHookBit : 0u);
}
// the two pass hooks taken out (with the tick hooks: tick_hooks_remove)
void glow_hooks_remove() {
    tick_hook_remove(glow_shrink_entry_hook_);
    tick_hook_remove(glow_ring_entry_hook_);
}
// `glow on|off` as the Lua asked (lagb_glow_req), taken at the frame's end: the pass hooks put in, and the glow on only
// while both are in place
void glow_frame_request() {
    if (lagb_glow_req >= 0) {
        const LONG want = InterlockedExchange(&lagb_glow_req, kGlowNotAsked);
        if (want && !(glow_shrink_entry_hook_.on && glow_ring_entry_hook_.on)) {
            glow_install();
        }
        lagb_glow = (want && glow_shrink_entry_hook_.on && glow_ring_entry_hook_.on) ? 1 : 0;
    }
}
}  // namespace
