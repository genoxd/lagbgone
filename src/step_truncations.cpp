// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the frame step (step.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "step.h"
#include "layer.h"
namespace {
// ---- truncations of the step that the site table cannot reach ----
// The site table serves a hand-out call either the fraction or the stream by its return address. These five
// functions store the step in a local, hand it to helpers as a float (which need the fraction) and then truncate the
// same value with `_ftol` for one integer use: two controlled-actor countdowns decremented by (int)step, which never
// move above 60 fps; the effect generator's restart, at its end and at its stop, writing (int)(step + 1) into its
// first emission delay; and the dancer's animation channel rounding the frame's time to whole ticks
// (truncation_sites_ below). Each `call _ftol` becomes a call to a stub that keeps the CRT's semantics at or below 60
// fps and above it answers with the 60 Hz stream (bias 1: the value a 60 fps client gets).
struct TruncationSite {
    const char* pattern;
    std::uint32_t offset;
    int bias;
    const char* what;  // the site's name in a failure's report
    std::uint8_t* at;
    std::uint8_t saved[kRelativeBranchBytes];
    bool on;
};
TruncationSite truncation_sites_[] = {
    {
        // controlled actor: a 1,800-tick countdown (+0x5ae) decremented by the truncated step
        "81 ec 8c 00 00 00 56 8b f1 e8 ?? ?? ?? ?? d9 5c 24 24 8b ce e8 ?? ?? ?? ??",
        0x41c,
        0,
        "controlled actor countdown 1",
        nullptr,
        {},
        false
    },
    {
        // controlled actor: a countdown (+0x5ac) decremented by the truncated step
        "83 ec 1c 55 56 57 8b f9 e8 ?? ?? ?? ?? d9 5c 24 0c 8b cf 33 ed e8 ?? ?? ?? ??",
        0x201,
        0,
        "controlled actor countdown 2",
        nullptr,
        {},
        false
    },
    {
        // effect generator restart (end hook): (step + 1) truncated into the first emission delay
        "83 ec 08 53 8b 5c 24 10 55 56 0f bf 93 76 01 00 00 8b b1 ec 00 00 00 03 d3",
        0x10f,
        1,
        "effect generator restart (end hook)",
        nullptr,
        {},
        false
    },
    {
        // effect generator restart (stop): (step + 1) truncated into the first emission delay
        "51 53 57 8b f9 33 db 32 c0 8a 4f 1a 88 44 24 0b d0 e9 f6 c1 01 0f 85 ?? ?? ?? ??",
        0x99,
        1,
        "effect generator restart (stop)",
        nullptr,
        {},
        false
    },
    {
        // dancer animation channel: the frame's microseconds rounded to whole 1/60 s ticks per call (0 above 120 fps)
        "56 8b 74 24 08 57 8b 7c 24 10 85 ff 7d 0e d9 86 b0 00 00 00 d8 8e a0 00 00 00",
        0x170,
        2,
        "dancer animation channel",
        nullptr,
        {},
        false
    },
};
extern "C" {
unsigned int lagb_trunc[kTruncationStatCount] = {};  // see TruncationStat
}
constexpr int kTruncationBiases = 3;  // a stub for each bias, 0 to 2
constexpr int kDancerClockBias = 2;
// the half the client adds before `_ftol` to round, and the half that rounds here
constexpr double kRoundingHalf = 0.5;
// bias 2: the dancer channel's own clock (microseconds x 6e-5, rounded per call), carried across frames so the ticks
// come out whole and 60 a second at every rate
double dancer_tick_accumulator_ = 0.0, dancer_frame_ticks_ = 0.0;
LONGLONG dancer_frame_at_ = 0;  // the pacing instant of the frame the accumulator last advanced
int dancer_whole_ticks_ = 0;
// what `_ftol` returns for v, except above 60 fps under the honest step, where a fractional step becomes the whole-tick
// stream
extern "C" int __attribute__((cdecl)) lagb_ftol_stream(int bias, double value) {
    ++lagb_trunc[kTruncationStatStubCalls];
    // every playing channel asks once a frame with the same frame delta: the first asker advances the accumulator, the
    // rest get the same answer; a different delta in the same frame falls back to the client's own rounding
    if (bias == kDancerClockBias) {
        if (!truestep_on_) {
            return static_cast<int>(value);
        }
        double ticks = value - kRoundingHalf;
        if (pacing_at_.QuadPart != dancer_frame_at_) {
            dancer_tick_accumulator_ += ticks;
            dancer_whole_ticks_ = static_cast<int>(std::floor(dancer_tick_accumulator_ + kRoundingHalf));
            dancer_tick_accumulator_ -= dancer_whole_ticks_;
            dancer_frame_at_ = pacing_at_.QuadPart;
            dancer_frame_ticks_ = ticks;
        } else if (ticks != dancer_frame_ticks_) {
            return static_cast<int>(value);
        }
        ++lagb_trunc[kTruncationStatStreamAnswers];
        return dancer_whole_ticks_;
    }
    double ticks = value - bias;
    if (truestep_on_ && !stock_mode_ && ticks >= 0.0 && ticks < 1.0) {
        ++lagb_trunc[kTruncationStatStreamAnswers];
        return bias ? bias + 1 : static_cast<int>(stream_step());
    }
    return static_cast<int>(value);
}
std::uint8_t* truncation_stubs_[kTruncationBiases] = {};
// st0 in, eax out, st0 popped, ecx and edx kept: the CRT helper's contract as these callers use it
std::uint8_t* truncation_stub(int bias) {
    constexpr std::size_t kStubBytes = 24;
    if (truncation_stubs_[bias]) {
        return truncation_stubs_[bias];
    }
    std::uint8_t* stub = code_allocate(kStubBytes);
    if (!stub) {
        return nullptr;
    }
    std::uint8_t* out = stub;
    // push edx; push ecx; sub esp,8; fstp qword [esp]; push bias
    *out++ = 0x52;
    *out++ = 0x51;
    *out++ = 0x83;
    *out++ = 0xec;
    *out++ = 0x08;
    *out++ = 0xdd;
    *out++ = 0x1c;
    *out++ = 0x24;
    *out++ = 0x6a;
    *out++ = static_cast<std::uint8_t>(bias);
    // call lagb_ftol_stream
    *out++ = kX86CallRelative;
    std::int32_t relative = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(&lagb_ftol_stream) - reinterpret_cast<std::uintptr_t>(
            out + kDisplacementBytes));
    std::memcpy(out, &relative, kDisplacementBytes);
    out += kDisplacementBytes;
    // add esp,12; pop ecx; pop edx; ret
    *out++ = 0x83;
    *out++ = 0xc4;
    *out++ = 0x0c;
    *out++ = 0x59;
    *out++ = 0x5a;
    *out++ = 0xc3;
    FlushInstructionCache(GetCurrentProcess(), stub, kStubBytes);
    truncation_stubs_[bias] = stub;
    return stub;
}
// the CRT's _ftol: push ebp; mov ebp,esp; add esp,-0xc; wait; fnstcw [ebp-2]
static const std::uint8_t kFtolHead[10] = { 0x55, 0x8b, 0xec, 0x83, 0xc4, 0xf4, 0x9b, 0xd9, 0x7d, 0xfe };
constexpr std::size_t kTruncationPatternCapacity = 64;  // the longest function signature of the table, in bytes
// Each site's `call _ftol` becomes a call of its bias's stub, once the function is found by its signature and the
// call there is seen to go to the CRT's _ftol. A site that fails either test is reported and left as it is.
void truncation_sites_install() {
    LAGB_DEBUG_ONLY(if (debug_pol_mask_leaves_out(kDebugPolMaskTruncationStubs)) { return; });
    lagb_trunc[kTruncationStatSitesMatched] = lagb_trunc[kTruncationStatSitesPatched] = 0;
    for (TruncationSite& site : truncation_sites_) {
        if (site.on) {
            ++lagb_trunc[kTruncationStatSitesMatched];
            ++lagb_trunc[kTruncationStatSitesPatched];
            continue;
        }
        std::uint8_t pattern_bytes[kTruncationPatternCapacity];
        bool pattern_mask[kTruncationPatternCapacity];
        std::size_t pattern_length = parse_pattern(
            site.pattern, pattern_bytes, pattern_mask, kTruncationPatternCapacity);
        bool under_other_hook = false;
        std::uint8_t* function = find_function(pattern_bytes, pattern_mask, pattern_length, &under_other_hook);
        if (!function) {
            engine_failure(kFailureMatch, site.what);
            continue;
        }
        // so near the start of a function another add-on has hooked, the client's code runs from that hook's copy
        if (under_other_hook && site.offset < kOtherHookReach) {
            engine_failure(kFailureOtherAddon, site.what);
            continue;
        }
        std::uint8_t* at = function + site.offset;
        ++lagb_trunc[kTruncationStatSitesMatched];
        // the call's target: its displacement counts from the instruction's end
        std::int32_t displacement;
        std::memcpy(&displacement, at + 1, kDisplacementBytes);
        const std::uint8_t* target = at + kRelativeBranchBytes + displacement;
        if (
            at[0] != kX86CallRelative
                || IsBadReadPtr(target, sizeof(kFtolHead))
                || std::memcmp(target, kFtolHead, sizeof(kFtolHead)) != 0) {
            engine_failure(kFailureMatch, site.what);
            continue;
        }
        std::uint8_t* stub = truncation_stub(site.bias);
        if (!stub) {
            engine_failure(kFailureSetup, site.what);
            continue;
        }
        std::memcpy(site.saved, at, kRelativeBranchBytes);
        std::uint8_t code[kRelativeBranchBytes] = { kX86CallRelative, 0, 0, 0, 0 };
        std::int32_t stub_displacement = static_cast<std::int32_t>(stub - (at + kRelativeBranchBytes));
        std::memcpy(code + 1, &stub_displacement, kDisplacementBytes);
        if (!write_code(at, code, kRelativeBranchBytes)) {
            engine_failure(kFailureSetup, site.what);
            continue;
        }
        site.at = at;
        site.on = true;
        ++lagb_trunc[kTruncationStatSitesPatched];
    }
}
void truncation_sites_remove() {
    for (TruncationSite& site : truncation_sites_) {
        if (site.on) {
            write_code(site.at, site.saved, kRelativeBranchBytes);
            site.on = false;
        }
    }
}
// What tick_hooks_install reads out of the client's functions before it patches them: how many matches of a signature
// are kept (it must match once), how far into each function its instruction is looked for, and where in an
// instruction the address or the immediate sits.
constexpr int kTickHookMatchesKept = 4;
constexpr std::size_t kMouseScanBytes = 0x200;
constexpr std::ptrdiff_t kStartupPauseScanBytes = 0x340;
constexpr std::ptrdiff_t kZoneScanBytes = 0x400;
constexpr std::ptrdiff_t kCameraHoldScanBytes = 0x1400;
constexpr std::size_t kCameraClampScanBytes = 0x1d40;
constexpr std::size_t kFishingScanBytes = 0x400;
// `mov dword [address], immediate`: its two opcode bytes, then the address, then the immediate
const std::uint8_t kStoreImmediate[] = { 0xc7, 0x05 };
constexpr int kStoreImmediateAddressAt = 2;
constexpr int kStoreImmediateValueAt = 6;
constexpr std::uint32_t kStartupPauseArmedTicks = 0x3c;  // the pause is armed to 60
constexpr std::uint32_t kIndicatorRampStart = 0x2fa8;  // what the first ramp is set to
constexpr std::uint32_t kCameraHoldArmedCalls = 8;  // the recentre hold is armed to 8
constexpr int kEffectWorldAddressAt = 3;  // in the effect colour function: after `push ecx; push ebx; mov eax,`
constexpr int kWheelAddressAt = 1;  // in the wheel drain: after the opcode of `mov eax,[accumulator]`
constexpr std::uint8_t kX86LoadEaxAbsolute = 0xa1;  // mov eax,[address]
constexpr int kLoadEaxBytes = 5;  // its opcode and the address
constexpr int kIconCountAt = 0x38;  // in the icon stepper: `inc esi; mov [counter], esi`, then the counter's address
bool tick_hooks_install() {
    flush_tick_hook_.hook = reinterpret_cast<void*>(&sh_flush_hook);
    music_tick_hook_.hook = reinterpret_cast<void*>(&sh_music_hook);
    fade_tick_hook_.hook = reinterpret_cast<void*>(&sh_fade_hook);
    mouse_tick_hook_.hook = reinterpret_cast<void*>(&sh_mouse_hook);
    watchdog_tick_hook_.hook = reinterpret_cast<void*>(&sh_watch_hook);
    startup_pause_tick_hook_.hook = reinterpret_cast<void*>(&sh_start_hook);
    zone_tick_hook_.hook = reinterpret_cast<void*>(&sh_zone_hook);
    camera_tick_hook_.hook = reinterpret_cast<void*>(&sh_camera_hook);
    effect_colour_tick_hook_.hook = reinterpret_cast<void*>(&sh_effect_colour_hook);
    gamepad_tick_hook_.hook = reinterpret_cast<void*>(&sh_gamepad_hook);
    effect_seconds_tick_hook_.hook = reinterpret_cast<void*>(&sh_effect_seconds_hook);
    wheel_tick_hook_.hook = reinterpret_cast<void*>(&sh_wheel_hook);
    fishing_tick_hook_.hook = reinterpret_cast<void*>(&sh_fishing_hook);
    fishing_sibling_tick_hook_.hook = reinterpret_cast<void*>(&sh_fishing_sibling_hook);
    emote_tick_hook_.hook = reinterpret_cast<void*>(&sh_emote_hook);
    macro_tick_hook_.hook = reinterpret_cast<void*>(&sh_macro_hook);
    breadcrumb_tick_hook_.hook = reinterpret_cast<void*>(&sh_breadcrumb_hook);
    game_master_trace_tick_hook_.hook = reinterpret_cast<void*>(&sh_game_master_trace_hook);
    sprite_tick_hook_.hook = reinterpret_cast<void*>(&sh_sprite_hook);
    std::uint8_t* matches[kTickHookMatchesKept];
    bool ok = true;
    // the globals the hooks restore, read from the functions' own instructions before patching
    // mov [eax+table],dx
    if (find_wildcard_pattern(kMouseSignature, sizeof(kMouseSignature), matches, kTickHookMatchesKept) == 1) {
        static const std::uint8_t store_to_table[] = { 0x66, 0x89, 0x90 };
        std::uint8_t* at = function_scan(matches[0], kMouseScanBytes, store_to_table, sizeof(store_to_table));
        if (at) {
            std::uint32_t address;
            std::memcpy(&address, at + sizeof(store_to_table), sizeof(address));
            mouse_table_ = reinterpret_cast<std::uint16_t*>(address);
        }
    }
    // mov dword [pause],0x3c
    if (
        find_wildcard_pattern(kStartupPauseSignature, sizeof(kStartupPauseSignature), matches, kTickHookMatchesKept)
            == 1) {
        for (
            std::uint8_t* at = matches[0];
            at && at < matches[0] + kStartupPauseScanBytes;
            at = function_scan(
                at + 1,
                static_cast<std::size_t>(matches[0] + kStartupPauseScanBytes - at - 1),
                kStoreImmediate,
                sizeof(kStoreImmediate))) {
            std::uint32_t immediate;
            std::memcpy(&immediate, at + kStoreImmediateValueAt, sizeof(immediate));
            if (immediate == kStartupPauseArmedTicks) {
                std::uint32_t address;
                std::memcpy(&address, at + kStoreImmediateAddressAt, sizeof(address));
                startup_pause_ = reinterpret_cast<int*>(address);
                break;
            }
        }
    }
    // ramp A from `mov dword [A], 0x2fa8` (c7 05), ramp B from a `mov ecx, [B]` (8b 0d) of the neighbouring global (the
    // function compares in registers, so there is no `cmp dword [mem], imm` to find)
    if (find_wildcard_pattern(kZoneSignature, sizeof(kZoneSignature), matches, kTickHookMatchesKept) == 1) {
        for (
            std::uint8_t* at = matches[0];
            at && at < matches[0] + kZoneScanBytes;
            at = function_scan(
                at + 1,
                static_cast<std::size_t>(matches[0] + kZoneScanBytes - at - 1),
                kStoreImmediate,
                sizeof(kStoreImmediate))) {
            std::uint32_t immediate;
            std::memcpy(&immediate, at + kStoreImmediateValueAt, sizeof(immediate));
            if (immediate == kIndicatorRampStart) {
                std::uint32_t address;
                std::memcpy(&address, at + kStoreImmediateAddressAt, sizeof(address));
                indicator_ramp_a_ = reinterpret_cast<int*>(address);
                break;
            }
        }
        if (indicator_ramp_a_) {
            static const std::uint8_t load_ecx[] = { 0x8b, 0x0d };
            for (
                std::uint8_t* at = matches[0];
                at && at < matches[0] + kZoneScanBytes;
                at = function_scan(
                    at + 1, static_cast<std::size_t>(matches[0] + kZoneScanBytes - at - 1), load_ecx, sizeof(load_ecx))
            ) {
                std::uint32_t address;
                std::memcpy(&address, at + sizeof(load_ecx), sizeof(address));
                int* neighbour = reinterpret_cast<int*>(address);
                if (
                    neighbour != indicator_ramp_a_
                        && (neighbour == indicator_ramp_a_ + 1 || neighbour == indicator_ramp_a_ - 1)) {
                    indicator_ramp_b_ = neighbour;
                    break;
                }
            }
        }
    }
    // mov dword [hold],8
    if (find_wildcard_pattern(kCameraSignature, sizeof(kCameraSignature), matches, kTickHookMatchesKept) == 1) {
        for (
            std::uint8_t* at = matches[0];
            at && at < matches[0] + kCameraHoldScanBytes;
            at = function_scan(
                at + 1,
                static_cast<std::size_t>(matches[0] + kCameraHoldScanBytes - at - 1),
                kStoreImmediate,
                sizeof(kStoreImmediate))) {
            std::uint32_t immediate;
            std::memcpy(&immediate, at + kStoreImmediateValueAt, sizeof(immediate));
            if (immediate == kCameraHoldArmedCalls) {
                std::uint32_t address;
                std::memcpy(&address, at + kStoreImmediateAddressAt, sizeof(address));
                camera_hold_ = reinterpret_cast<int*>(address);
                break;
            }
        }
    }
    // test eax,eax; jle +6; dec eax; mov [clamp],eax: the forced ground-clamp window's countdown
    camera_clamp_window_ = nullptr;
    if (find_wildcard_pattern(kCameraSignature, sizeof(kCameraSignature), matches, kTickHookMatchesKept) == 1) {
        static const std::uint8_t count_down[] = { 0x85, 0xc0, 0x7e, 0x06, 0x48, 0xa3 };
        std::uint8_t* at = function_scan(matches[0], kCameraClampScanBytes, count_down, sizeof(count_down));
        if (at) {
            std::uint32_t address;
            std::memcpy(&address, at + sizeof(count_down), sizeof(address));
            camera_clamp_window_ = reinterpret_cast<int*>(address);
        }
    }
    // mov eax,[effect world]
    if (
        find_wildcard_pattern(kEffectColourSignature, sizeof(kEffectColourSignature), matches, kTickHookMatchesKept)
            == 1) {
        std::uint32_t address;
        std::memcpy(&address, matches[0] + kEffectWorldAddressAt, sizeof(address));
        effect_world_ = reinterpret_cast<std::uint8_t**>(address);
    } else {
        effect_world_ = nullptr;
    }
    if (!effect_world_) {
        engine_failure(kFailureMatch, "effect colour increment");  // effect colour ramps then stall above 60 fps
    }
    // mov eax,[accumulator]
    if (find_wildcard_pattern(kWheelSignature, sizeof(kWheelSignature), matches, kTickHookMatchesKept) == 1) {
        std::uint32_t address;
        std::memcpy(&address, matches[0] + kWheelAddressAt, sizeof(address));
        wheel_accumulator_ = reinterpret_cast<int*>(address);
    } else {
        wheel_accumulator_ = nullptr;
    }
    fish_counter_ = nullptr;
    // mov eax,[counter]; mov ecx,eax; and cl,0x3f; inc eax; test cl,cl; mov [counter],eax
    if (find_wildcard_pattern(kFishingSignature, sizeof(kFishingSignature), matches, kTickHookMatchesKept) == 1) {
        static const std::uint8_t count_up[] = { 0x8b, 0xc8, 0x80, 0xe1, 0x3f, 0x40, 0x84, 0xc9, 0xa3 };
        std::uint8_t* at = function_scan(matches[0], kFishingScanBytes, count_up, sizeof(count_up));
        // the `mov eax,[counter]` just before them: its opcode, then the counter's address
        if (at && at[-kLoadEaxBytes] == kX86LoadEaxAbsolute) {
            std::uint32_t address;
            std::memcpy(&address, at - static_cast<int>(sizeof(address)), sizeof(address));
            fish_counter_ = reinterpret_cast<int*>(address);
        }
    }
    icon_frame_counter_ = nullptr;
    // inc esi; mov [counter], esi at +0x38
    if (
        find_wildcard_pattern(kSpriteSignature, sizeof(kSpriteSignature), matches, kTickHookMatchesKept) == 1
            && matches[0][kIconCountAt] == 0x46
            && matches[0][kIconCountAt + 1] == 0x89
            && matches[0][kIconCountAt + 2] == 0x35) {
        std::uint32_t address;
        std::memcpy(&address, matches[0] + kIconCountAt + 3, sizeof(address));
        icon_frame_counter_ = reinterpret_cast<std::uint32_t*>(address);
    } else {
        engine_failure(kFailureMatch, "network icon counter");  // its icon then animates at frame rate
    }
    if (!mouse_table_) {
        engine_failure(kFailureMatch, "mouse cursor table");  // the cursor then animates at frame rate
    }
    if (!startup_pause_) {
        engine_failure(kFailureMatch, "start-up pause global");
    }
    if (!indicator_ramp_a_ || !indicator_ramp_b_) {
        engine_failure(kFailureMatch, "indicator ramp globals");
    }
    if (!camera_hold_) {
        engine_failure(kFailureMatch, "camera hold global");
    }
    if (!camera_clamp_window_) {
        engine_failure(kFailureMatch, "camera clamp window global");
    }
    TickHook* all[] = {
        &flush_tick_hook_,
        &music_tick_hook_,
        &fade_tick_hook_,
        mouse_table_ ? &mouse_tick_hook_ : nullptr,
        &watchdog_tick_hook_,
        startup_pause_ ? &startup_pause_tick_hook_ : nullptr,
        (indicator_ramp_a_ && indicator_ramp_b_) ? &zone_tick_hook_ : nullptr,
        camera_hold_ ? &camera_tick_hook_ : nullptr,
        effect_world_ ? &effect_colour_tick_hook_ : nullptr,
        &gamepad_tick_hook_,
        &effect_seconds_tick_hook_,
        wheel_accumulator_ ? &wheel_tick_hook_ : nullptr,
        fish_counter_ ? &fishing_tick_hook_ : nullptr,
        fish_counter_ ? &fishing_sibling_tick_hook_ : nullptr,
        &emote_tick_hook_,
        &macro_tick_hook_,
        &breadcrumb_tick_hook_,
        &game_master_trace_tick_hook_,
        icon_frame_counter_ ? &sprite_tick_hook_ : nullptr
    };
    for (int position = 0; position < static_cast<int>(sizeof(all) / sizeof(all[0])); ++position) {
        TickHook* hook = all[position];
        LAGB_DEBUG_ONLY(if (debug_pol_mask_leaves_out_tick_hook(position)) { continue; });
        if (hook && !tick_hook_install(*hook)) {
            ok = false;
        }
    }
    truncation_sites_install();
    tag_gate_install();
    layer_caller_hook_install();
    return ok;
}
}  // namespace
