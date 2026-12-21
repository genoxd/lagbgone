// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the frame step (step.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "step.h"
#include "layer.h"
#include "glow.h"
namespace {
void caret_find() {
    constexpr int kWindowOperandOffset = 2;  // the address in `mov [window], esi`, after its 89 35
    // mov [window], esi; push 0x2224; mov [esi+0x1c], eax
    static const std::uint8_t pattern[] = { 0x89, 0x35, 0, 0, 0, 0, 0x68, 0x24, 0x22, 0x00, 0x00, 0x89, 0x46, 0x1c };
    static const bool mask[] = { 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1 };
    constexpr int kMatchesKept = 2;  // the pattern must match once; a second match is only counted
    std::uint8_t* matches[kMatchesKept];
    if (find_pattern(pattern, mask, sizeof(pattern), matches, kMatchesKept) == 1) {
        std::uint32_t window_global;
        std::memcpy(&window_global, matches[0] + kWindowOperandOffset, sizeof(window_global));
        caret_window_ = reinterpret_cast<std::uint8_t**>(window_global);
    } else {
        engine_failure(kFailureMatch, "chat caret window");  // the caret then blinks at frame rate
    }
}
// the motion and the strafe function's entry: the whole instructions their jump covers (six bytes in both), and the
// stack arguments each takes
constexpr int kMotionEntryBytes = 6;
constexpr int kMotionArguments = 1;
constexpr int kStrafeArguments = 2;
// What truestep_install reads in the client's code: how many matches of a signature it keeps, where the pacing pass's
// `call _ftol` sits after its signature, where the hand-out's `mov ecx, [game global]` holds the address, and the
// room for the longest function signature of the site table.
constexpr int kStepMatchesKept = 4;
constexpr int kPacingCallOffset = 12;
constexpr int kHandoutGlobalOperandOffset = 2;
constexpr int kHandoutCandidates = 2;  // the hand-out and, in some builds, its clone match its signature
constexpr std::size_t kSitePatternCapacity = 128;
// The frame step switched on: the pacing site, the hand-out and the frame-counter getter found and patched, the
// site table's call sites listed by class, and the smoothings and the two optional hooks put in.
StartResult truestep_install() {
    if (truestep_on_) {
        return kStartSucceeded;
    }
    if (lagb_teardown_done) {
        return kStartUnloadUnfinished;
    }
    std::uint8_t* matches[kStepMatchesKept];
    // The event step that waits for the player's answer begins by loading the game's flag for its choice window:
    // mov al, [flag]; push ebx; push esi; push edi; test al, al; mov esi, ecx; je (far)
    constexpr int kChoiceFlagOperandOffset = 1;  // the address in `mov al, [flag]`, after its a0
    const std::uint8_t choice_pattern[] = { 0xa0, 0, 0, 0, 0, 0x53, 0x56, 0x57, 0x84, 0xc0, 0x8b, 0xf1, 0x0f, 0x84 };
    const bool choice_mask[] = { 1, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
    choice_window_flag_ = nullptr;
    if (find_pattern(choice_pattern, choice_mask, sizeof(choice_pattern), matches, kStepMatchesKept) == 1) {
        std::uint32_t flag_address;
        std::memcpy(&flag_address, matches[0] + kChoiceFlagOperandOffset, sizeof(flag_address));
        choice_window_flag_ = reinterpret_cast<const volatile std::uint8_t*>(flag_address);
    } else {
        engine_failure(kFailureMatch, "cutscene choice window");  // a fast cutscene then does not pause for a choice
    }
    int match_count = find_wildcard_pattern(kPacingSignature, sizeof(kPacingSignature), matches, kStepMatchesKept);
    if (match_count != 1) {
        return kStartUnknownGameVersion;
    }
    pacing_site_ = matches[0] + kPacingCallOffset;
    if (pacing_site_[0] != kX86CallRelative) {
        return kStartUnknownGameVersion;
    }
    match_count = find_wildcard_pattern(kHandoutSignature, sizeof(kHandoutSignature), matches, kStepMatchesKept);
    if (match_count < 1 || match_count > kHandoutCandidates) {
        return kStartUnknownGameVersion;
    }
    // Of the one or two matching getters, take the one whose global holds the game object: its minimum is a small
    // tick count and its step lies within the client's cap.
    handout_function_ = nullptr;
    for (int candidate = 0; candidate < match_count; ++candidate) {
        std::uint32_t global_address;
        std::memcpy(&global_address, matches[candidate] + kHandoutGlobalOperandOffset, sizeof(global_address));
        std::uint8_t* game_object = *reinterpret_cast<std::uint8_t**>(global_address);
        if (!game_object) {
            continue;
        }
        int minimum_ticks = *reinterpret_cast<int*>(game_object + kGameMinimumTicksOffset);
        float step = *reinterpret_cast<float*>(game_object + kGameStepOffset);
        if (
            minimum_ticks >= 0
                && minimum_ticks <= static_cast<int>(kStepCapTicks)
                && step >= 0.0f
                && step <= kStepCapTicks) {
            handout_function_ = matches[candidate];
            game_global_ = reinterpret_cast<std::uint8_t**>(global_address);
            break;
        }
    }
    if (!handout_function_) {
        return kStartGameStillStarting;
    }
    loop_site_count_ = stream_site_count_ = native_site_count_ = pulse_site_count_ = arrival_site_count_ = 0;
    site_functions_found_ = site_sites_found_ = site_sites_total_ = 0;
    for (int function_index = 0; function_index < kSiteFunctionCount; ++function_index) {
        const SiteFunction& site_function = site_table_[function_index];
        // the 3-D scripted walk's signature is 94 bytes: its two siblings share the first 0x57
        std::uint8_t pattern_bytes[kSitePatternCapacity];
        bool pattern_mask[kSitePatternCapacity];
        std::size_t pattern_length = parse_pattern(
            site_function.pattern, pattern_bytes, pattern_mask, kSitePatternCapacity);
        bool under_other_hook = false;
        std::uint8_t* function = find_function(pattern_bytes, pattern_mask, pattern_length, &under_other_hook);
        site_sites_total_ += site_function.count;
        if (!function) {
            engine_failure(kFailureMatch, site_function.name);
            continue;
        }
        ++site_functions_found_;
        for (int site_index = 0; site_index < site_function.count; ++site_index) {
            // a call so near the start of a function another add-on has hooked runs from that hook's copy, where its
            // return address is not the one listed here: that site falls back to the fraction
            if (under_other_hook && site_function.sites[site_index].offset < kOtherHookReach) {
                engine_failure(kFailureOtherAddon, site_function.name, site_function.sites[site_index].offset);
                continue;
            }
            std::uint8_t* at = function + site_function.sites[site_index].offset;
            // the site moved in this build: that site falls back to the fraction
            if (*at != kX86CallRelative) {
                engine_failure(kFailureMatch, site_function.name, site_function.sites[site_index].offset);
                continue;
            }
            // a site is known by the address its call returns to
            if (
                !site_list_add(
                    site_function.sites[site_index].cls, reinterpret_cast<std::uintptr_t>(at) + kRelativeBranchBytes)
            ) {
                continue;
            }
            ++site_sites_found_;
        }
    }
    // the music load task reads the step through a clone of the hand-out at three truncating sites (its music-change
    // wait is 360 ticks): the sites join the stream, the clone gets the same jump
    {
        constexpr std::size_t kMusicMaskCapacity = 64;
        constexpr std::uint8_t kSignatureWildcard = 0xcc;
        std::uint8_t* music_matches[kStepMatchesKept];
        clone_function_ = nullptr;
        bool music_mask[kMusicMaskCapacity];
        for (std::size_t index = 0; index < sizeof(kMusicSignature); ++index) {
            music_mask[index] = kMusicSignature[index] != kSignatureWildcard;
        }
        if (
            find_pattern_patched(kMusicSignature, music_mask, sizeof(kMusicSignature), music_matches, kStepMatchesKept)
                == 1) {
            // the task's three calls of the clone, by their place in the task's function
            static const unsigned music_step_sites[3] = { 0x6f, 0x1a0, 0x1fb };
            for (unsigned site_offset : music_step_sites) {
                std::uint8_t* at = music_matches[0] + site_offset;
                if (*at != kX86CallRelative) {
                    engine_failure(kFailureMatch, "music task step", site_offset);  // that site gets the fraction
                    continue;
                }
                std::int32_t displacement;
                std::memcpy(&displacement, at + 1, kDisplacementBytes);
                std::uint8_t* target = at + kRelativeBranchBytes + displacement;
                if (!clone_function_) {
                    clone_function_ = target;
                }
                if (target == clone_function_) {
                    site_list_add(kStreamSiteClass, reinterpret_cast<std::uintptr_t>(at) + kRelativeBranchBytes);
                }
            }
            if (clone_function_ == handout_function_) {
                clone_function_ = nullptr;
            }
        } else {
            engine_failure(kFailureMatch, "music task step");  // its step sites get the fraction
        }
    }
    if (site_functions_found_ < kSiteFunctionCount / 2) {
        return kStartUnknownGameVersion;
    }
    std::uint8_t* game = *game_global_;
    {  // the counter getter is `mov eax,[game global]; mov eax,[eax+0x34]; ret`, exact bytes
        std::uint8_t getter[9] = { 0xa1, 0, 0, 0, 0, 0x8b, 0x40, 0x34, 0xc3 };
        std::uint32_t global_address = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(game_global_));
        std::memcpy(getter + 1, &global_address, sizeof(global_address));
        const bool every_byte[9] = { true, true, true, true, true, true, true, true, true };
        match_count = find_pattern(getter, every_byte, sizeof(getter), matches, kStepMatchesKept);
        if (match_count != 1) {
            return kStartUnknownGameVersion;
        }
        counter_function_ = matches[0];
        // the nameplate pulse, which calls the getter: its first bytes and its length
        const std::uint8_t pulse_head[] = {
            0x8b, 0x44, 0x24, 0x04, 0x83, 0xec, 0x08, 0x53, 0x8b, 0x5c, 0x24, 0x14, 0x55, 0x56, 0x8b, 0x74, 0x24, 0x20,
            0x57, 0x53, 0x50, 0x8b, 0xf9, 0xc7, 0x06, 0x00, 0x00, 0x80, 0x3f
        };
        constexpr std::uint32_t kNameplatePulseBytes = 352;
        match_count = find_wildcard_pattern(pulse_head, sizeof(pulse_head), matches, kStepMatchesKept);
        pulse_start_ = match_count == 1 ? matches[0] : nullptr;
        pulse_size_ = kNameplatePulseBytes;
        if (match_count != 1) {
            engine_failure(kFailureMatch, "nameplate pulse");  // the pulse then runs at frame rate
        }
    }
    saved_min_ticks_ = *reinterpret_cast<int*>(game + kGameMinimumTicksOffset);
    tick_counter_ = *reinterpret_cast<std::uint32_t*>(game + kGameFrameCounterOffset);
    fraction_step_ = *reinterpret_cast<float*>(game + kGameStepOffset);
    if (fraction_step_ < min_step_) {
        fraction_step_ = min_step_;
    }
    if (fraction_step_ > kStepCapTicks) {
        fraction_step_ = kStepCapTicks;
    }
    // per-call amounts are step/2 of themselves above 30 fps, as on_pacing sets it every frame
    lagb_scale_factor = fraction_step_ < kNativeFrameTicks ? fraction_step_ / kNativeFrameTicks : 1.0f;
    whole_step_ = quantum_;
    apply_frame_cap_setting();
    QueryPerformanceFrequency(&counter_frequency_);
    QueryPerformanceCounter(&last_present_);
    last_top_ = last_present_;
    accumulator_ = 0.0f;
    ring_count_ = 0;
    ring_index_ = 0;
    forget_frame_work_times();
    locked_ = false;
    cycle_ = 0;
    real_ticks_ = delivered_ticks_ = 0.0;
    // Patch 1: the hand-out (its first instruction is six bytes; the jump takes five).
    std::memcpy(handout_saved_, handout_function_, kRelativeBranchBytes);
    std::uint8_t jump[kRelativeBranchBytes];
    jump[0] = kX86JumpRelative;
    std::int32_t displacement = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(&step_handout) - (
            reinterpret_cast<std::uintptr_t>(handout_function_) + kRelativeBranchBytes));
    std::memcpy(jump + 1, &displacement, kDisplacementBytes);
    if (!write_code(handout_function_, jump, kRelativeBranchBytes)) {
        return kStartHandOutPatchRefused;
    }
    // the clone starts with the same six bytes as the hand-out, checked before patching
    if (clone_function_ && std::memcmp(clone_function_, handout_saved_, kRelativeBranchBytes) == 0) {
        std::memcpy(clone_saved_, clone_function_, kRelativeBranchBytes);
        std::uint8_t clone_jump[kRelativeBranchBytes];
        clone_jump[0] = kX86JumpRelative;
        std::int32_t clone_displacement = static_cast<std::int32_t>(
            reinterpret_cast<std::uintptr_t>(&step_handout) - (
                reinterpret_cast<std::uintptr_t>(clone_function_) + kRelativeBranchBytes));
        std::memcpy(clone_jump + 1, &clone_displacement, kDisplacementBytes);
        clone_patched_ = write_code(clone_function_, clone_jump, kRelativeBranchBytes);
        if (!clone_patched_) {
            engine_failure(kFailureSetup, "music task hand-out");
        }
    }
    // Patch 2: the pacing site: a call of the stub, the rest nops.
    std::memcpy(pacing_saved_, pacing_site_, kPacingSiteBytes);
    std::uint8_t pacing_patch[kPacingSiteBytes];
    std::memset(pacing_patch, kX86Nop, kPacingSiteBytes);
    pacing_patch[0] = kX86CallRelative;
    displacement = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(&pacing_stub) - (
            reinterpret_cast<std::uintptr_t>(pacing_site_) + kRelativeBranchBytes));
    std::memcpy(pacing_patch + 1, &displacement, kDisplacementBytes);
    if (!write_code(pacing_site_, pacing_patch, kPacingSiteBytes)) {
        write_code(handout_function_, handout_saved_, kRelativeBranchBytes);
        if (clone_patched_) {
            write_code(clone_function_, clone_saved_, kRelativeBranchBytes);
            clone_patched_ = false;
        }
        return kStartPacingPatchRefused;
    }
    // Patch 3: the frame-counter getter (nine bytes; the jump takes five).
    std::memcpy(counter_saved_, counter_function_, kRelativeBranchBytes);
    displacement = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(&counter_get) - (
            reinterpret_cast<std::uintptr_t>(counter_function_) + kRelativeBranchBytes));
    std::memcpy(jump + 1, &displacement, kDisplacementBytes);
    if (!write_code(counter_function_, jump, kRelativeBranchBytes)) {
        write_code(pacing_site_, pacing_saved_, kPacingSiteBytes);
        write_code(handout_function_, handout_saved_, kRelativeBranchBytes);
        if (clone_patched_) {
            write_code(clone_function_, clone_saved_, kRelativeBranchBytes);
            clone_patched_ = false;
        }
        return kStartCounterPatchRefused;
    }
    // the client's own minimum is held at 0 while the frame step is on (truestep_remove puts it back)
    *reinterpret_cast<int*>(game + kGameMinimumTicksOffset) = 0;
    // the stubs' bytes agree with the state above from the first frame
    truestep_on_ = true;
    lagb_pulse = 1;
    tick_bytes_update();
    smooth_install();
    if (!caret_window_) {
        caret_find();
    }
    {
        void* trampoline = nullptr;
        if (
            !motion_hooked_
                && entry_hook(
                    kMotionSignature,
                    sizeof(kMotionSignature),
                    kMotionEntryBytes,
                    reinterpret_cast<void*>(&motion_hook),
                    kMotionArguments,
                    true,
                    &motion_function_,
                    motion_saved_,
                    &trampoline,
                    "motion speed hook")) {
            motion_original_ = reinterpret_cast<MotionFn>(trampoline);
            motion_hooked_ = true;
        }
    }
    {
        void* trampoline = nullptr;
        if (
            !strafe_hooked_
                && entry_hook(
                    kStrafeSignature,
                    sizeof(kStrafeSignature),
                    kMotionEntryBytes,
                    reinterpret_cast<void*>(&strafe_hook),
                    kStrafeArguments,
                    true,
                    &strafe_function_,
                    strafe_saved_,
                    &trampoline,
                    "strafe sector hook")) {
            strafe_original_ = reinterpret_cast<StrafeFn>(trampoline);
            strafe_hooked_ = true;
        }
    }
    return kStartSucceeded;
}

void truestep_remove() {
    if (clone_patched_) {
        write_code(clone_function_, clone_saved_, kRelativeBranchBytes);
        clone_patched_ = false;
    }
    if (!truestep_on_) {
        return;
    }
    if (motion_hooked_) {
        entry_unhook(motion_function_, motion_saved_, kMotionEntryBytes);
        motion_hooked_ = false;
    }
    if (strafe_hooked_) {
        entry_unhook(strafe_function_, strafe_saved_, kMotionEntryBytes);
        strafe_hooked_ = false;
    }
    smooth_remove();
    write_code(pacing_site_, pacing_saved_, kPacingSiteBytes);
    write_code(handout_function_, handout_saved_, kRelativeBranchBytes);
    write_code(counter_function_, counter_saved_, kRelativeBranchBytes);
    if (game_global_ && *game_global_) {
        *reinterpret_cast<int*>(*game_global_ + kGameMinimumTicksOffset) = saved_min_ticks_;
    }
    truestep_on_ = false;
}
volatile LONG truestep_asked_ = kTruestepNotAsked;
// `truestep on|off` as the Lua asked it (truestep_asked_), at the frame's end on the render thread; a failure to switch
// the frame step on is the engine's last error
void truestep_frame_request() {
    const LONG asked = InterlockedExchange(&truestep_asked_, kTruestepNotAsked);
    if (asked == kTruestepNotAsked) {
        return;
    }
    if (!asked) {
        truestep_remove();
    } else {
        const StartResult result = truestep_install();
        if (result != kStartSucceeded) {
            engine_failure(result == kStartUnknownGameVersion ? kFailureMatch : kFailureSetup, "frame step");
        }
    }
}
}  // namespace
