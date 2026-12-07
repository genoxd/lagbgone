// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the effects layer (layer.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "layer.h"
namespace {
// ---- the draw wrapper's caller -------------------------------------------------------------------------------------
// The client's draw wrapper (Renderer::DrawPrimitivesStream) issues every DrawPrimitive of the zone, actor-model and
// effect code, at thirteen call sites: the zone element draws (XiZone::DrawElement), the zone post-pass item draw
// (XiZone::DrawPostPassItem), the actor mesh draws, the effect batcher's draw (VertexBatch::BindAndDraw, which draws
// the particle sprites) and the zone-format models drawn for effect elements (XiZone::DrawEffectElementModel); three
// more sites are never reached. The effects layer's state test admits a blended, depth-test-only zone element as
// readily as an effect, and such an element drawn before a wall in front of it would come back over the wall at the
// composite. A hook at the wrapper's entry keeps the caller's return address while the draw runs, and the layer takes
// a draw only from a site of layer_effect_sites_ (found by the bytes around its call; a site not found stays on the
// client's path). The four draw wrappers share their first 57 bytes; the argument load at byte 57 (mov ebx,
// [esp+0x24]) is this one's
const std::uint8_t kDrawPrimitiveWrapperSignature[] = {
    0x83, 0xec, 0x08, 0x8d, 0x44, 0x24, 0x00, 0x56, 0x8b, 0xf1, 0x8d, 0x4c, 0x24, 0x08, 0x50, 0x51, 0x8b, 0xce, 0xe8,
    0xcc, 0xcc, 0xcc, 0xcc, 0x84, 0xc0, 0x0f, 0x84, 0xcc, 0xcc, 0xcc, 0xcc, 0x53, 0x55, 0x57, 0x8b, 0xbe, 0x10, 0x08,
    0x00, 0x00, 0x8b, 0xce, 0xc7, 0x86, 0x10, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe8, 0xcc, 0xcc, 0xcc, 0xcc,
    0x8b, 0x5c, 0x24, 0x24, 0x8b, 0x46, 0x0c
};
// the wrapper's entry: the whole instructions the hook's jump covers (`sub esp,8; lea eax,[esp+0]`), and its three
// stack arguments
constexpr int kDrawWrapperEntryBytes = 7;
constexpr int kDrawWrapperArguments = 3;
TickHook layer_caller_entry_hook_ = {
    kDrawPrimitiveWrapperSignature,
    sizeof(kDrawPrimitiveWrapperSignature),
    kDrawWrapperEntryBytes,
    nullptr,
    nullptr,
    {},
    nullptr,
    false,
    "draw wrapper",
    kDrawWrapperArguments,
    true
};
unsigned layer_caller_ = 0;  // the return address the wrapper was called from, while one of its draws runs
typedef HRESULT (__attribute__((thiscall))* DrawPrimitiveWrapperFn)(void*, D3DPRIMITIVETYPE, UINT, UINT);
// In place of the draw wrapper: the caller's return address is kept while the wrapper runs, so that the DrawPrimitive
// hook can tell which of the client's paths the draw comes from (layer_caller_is_effect).
HRESULT __attribute__((thiscall)) layer_caller_hook(
    void* self, D3DPRIMITIVETYPE primitive_type, UINT start, UINT primitive_count) {
    EntryGuard guard;
    // this frame: [1] the thunk's return, [2..4] its copies of the three arguments, [5] its saved ecx (this), [6] edx,
    // [7] the caller's return address (the compiler copies a stack argument to a local, so its address is no guide)
    constexpr int kFrameFirstArgument = 2;
    constexpr int kFrameSavedThis = 5;
    constexpr int kFrameCallerReturn = 7;
    unsigned* frame = static_cast<unsigned*>(__builtin_frame_address(0));
    layer_caller_ = (
        frame[kFrameFirstArgument] == static_cast<unsigned>(primitive_type)
            && frame[kFrameSavedThis] == reinterpret_cast<unsigned>(self)) ? frame[kFrameCallerReturn] : 0u;
    HRESULT result = reinterpret_cast<DrawPrimitiveWrapperFn>(layer_caller_entry_hook_.original)(
        self, primitive_type, start, primitive_count);
    layer_caller_ = 0;
    return result;
}
// A call of the draw wrapper the layer takes draws from: the bytes around the call, where its return address lies
// from their start, its name in a failure's report, and the return address once found (0: not found). A site not
// found leaves its effects on the client's path.
struct LayerEffectSite {
    const std::uint8_t* signature;
    std::size_t signature_length;
    std::size_t return_offset;
    const char* name;
    unsigned address;
};
// The call 0x259 bytes into XiZone::DrawModelAtMatrix. No draw comes from it: nothing in the client calls its one
// caller. XiZone::DrawEffectElementModel's call has other bytes.
const std::uint8_t kEffectSiteModelSignature[] = {
    0x8b, 0x46, 0xf0, 0x8b, 0x4f, 0x2c, 0x50, 0x6a, 0x00, 0x51, 0x8b, 0x0d, 0xcc, 0xcc, 0xcc, 0xcc, 0xe8, 0xcc, 0xcc,
    0xcc, 0xcc, 0x8b, 0x44, 0x24, 0x10, 0x8b, 0x56, 0xf0, 0x01
};
// VertexBatch::BindAndDraw, its call of the draw wrapper
const std::uint8_t kEffectSiteBatchSignature[] = {
    0x03, 0xce, 0x51, 0x8b, 0x88, 0xc8, 0x0d, 0x00, 0x00, 0x52, 0xe8, 0xcc, 0xcc, 0xcc, 0xcc, 0x5d, 0x5f, 0x5e, 0x5b,
    0xc2, 0x14, 0x00, 0x90
};
// where each signature's call of the wrapper returns to, from the signature's start (the byte after the call's five)
constexpr std::size_t kEffectSiteModelReturnOffset = 21;
constexpr std::size_t kEffectSiteBatchReturnOffset = 15;
enum LayerEffectSiteIndex { kEffectSiteModel = 0, kEffectSiteBatch = 1, kEffectSites = 2 };
LayerEffectSite layer_effect_sites_[kEffectSites] = {
    {
        kEffectSiteModelSignature,
        sizeof(kEffectSiteModelSignature),
        kEffectSiteModelReturnOffset,
        "effect model draw",
        0
    },
    {
        kEffectSiteBatchSignature,
        sizeof(kEffectSiteBatchSignature),
        kEffectSiteBatchReturnOffset,
        "effect batch draw",
        0
    }
};
// The hook on the draw wrapper put in (with the tick hooks), and the effect sites' return addresses found.
void layer_caller_hook_install() {
    constexpr int kMatchesKept = 4;  // a signature must match once; more are only counted
    layer_caller_entry_hook_.hook = reinterpret_cast<void*>(&layer_caller_hook);
    tick_hook_install(layer_caller_entry_hook_);  // without it the layer takes no draws
    for (int site = 0; site < kEffectSites; ++site) {
        std::uint8_t* matches[kMatchesKept];
        int match_count = find_wildcard_pattern(
            layer_effect_sites_[site].signature, layer_effect_sites_[site].signature_length, matches, kMatchesKept);
        layer_effect_sites_[site].address = match_count == 1
            ? reinterpret_cast<unsigned>(matches[0] + layer_effect_sites_[site].return_offset)
            : 0u;
        if (match_count != 1) {
            engine_failure(kFailureMatch, layer_effect_sites_[site].name);
        }
    }
}
// and taken out (with the tick hooks: tick_hooks_remove)
void layer_caller_hook_remove() {
    tick_hook_remove(layer_caller_entry_hook_);
}
// The zone-format models drawn for effect elements (XiZone::DrawEffectElementModel) are left to the client: a layer
// draw is depth-tested at the layer's size, which leaves steps along every silhouette it meets, and taking them saves
// the graphics card nothing.
inline bool layer_caller_is_effect() {
    return layer_caller_
        && (
            layer_caller_ == layer_effect_sites_[kEffectSiteModel].address
                || layer_caller_ == layer_effect_sites_[kEffectSiteBatch].address);
}
}  // namespace
