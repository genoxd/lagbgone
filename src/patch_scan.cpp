// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the core (core.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "core.h"
#include "step.h"
namespace {
// ---- the entry patches as a whole: finding code under them, installing and removing the tick hooks ------------------
// Every jump the engine writes over the first bytes of one of the client's functions and notes here, through
// entry_hook (the 23 tick hooks, the POL job, the motion and strafe hooks and the three release hooks) or by itself
// (the lobby tick, the probe pass's visibility test and the skinning's refresh hook), from its write until
// entry_unhook takes it out: the function, the client's bytes the jump covers (the patch's owner keeps them) and
// their count. find_pattern_patched reads those bytes in place of the jump, so a signature search finds the function
// as the client has it. Not in it: the read-back function's jump (install) and the step hand-out's, its clone's and
// the frame-counter getter's (truestep_install): only their owners search for those functions, and only while the
// jumps are out (each returns at once while its patches are in). Nor the patches inside a function (the pacing site,
// the smoothings, the truncation stubs): the table reads a function from the patched address on, which for those is
// not the function's first byte.
struct EntryPatch {
    std::uint8_t* function;
    const std::uint8_t* saved;
    int whole;
};
// 32 entry patches at most: the 23 tick hooks, six more through entry_hook, the three written directly
constexpr int kEntryPatches = 32;
EntryPatch entry_patches_[kEntryPatches];
int entry_patch_count_ = 0;
// a patch written at a function's entry: into the table, while it has room
void entry_patch_note(std::uint8_t* function, const std::uint8_t* saved, int whole) {
    if (entry_patch_count_ < kEntryPatches) {
        entry_patches_[entry_patch_count_++] = { function, saved, whole };
    }
}
// a patch taken out: the client's bytes back, and its note out of the table (the notes after it move up)
void entry_unhook(std::uint8_t* function, const std::uint8_t* saved, int whole) {
    write_code(function, saved, static_cast<std::size_t>(whole));
    for (int index = 0; index < entry_patch_count_; ++index) {
        if (entry_patches_[index].function == function) {
            for (int later = index + 1; later < entry_patch_count_; ++later) {
                entry_patches_[later - 1] = entry_patches_[later];
            }
            --entry_patch_count_;
            return;
        }
    }
}
// find_pattern, plus the functions under an entry hook as they were
int find_pattern_patched(
    const std::uint8_t* pattern, const bool* mask, std::size_t length, std::uint8_t** matches, int max_matches) {
    int found = find_pattern(pattern, mask, length, matches, max_matches);
    for (int index = 0; index < entry_patch_count_; ++index) {
        const EntryPatch& patch = entry_patches_[index];
        // the function as the client has it: the saved bytes where the jump lies, the function's own after them
        bool match = true;
        for (std::size_t offset = 0; offset < length && match; ++offset) {
            std::uint8_t byte = offset < static_cast<std::size_t>(patch.whole)
                ? patch.saved[offset]
                : patch.function[offset];
            if (mask[offset] && byte != pattern[offset]) {
                match = false;
            }
        }
        if (match) {
            // find_pattern may have matched it already: it is counted once
            bool already_matched = false;
            for (int earlier = 0; earlier < found && earlier < max_matches; ++earlier) {
                if (matches[earlier] == patch.function) {
                    already_matched = true;
                }
            }
            if (!already_matched) {
                if (found < max_matches) {
                    matches[found] = patch.function;
                }
                ++found;
            }
        }
    }
    return found;
}
// a tick hook put in through entry_hook, as its record says; false when it could not be (entry_hook reports it)
bool tick_hook_install(TickHook& tick_hook) {
    if (tick_hook.on) {
        return true;
    }
    void* trampoline = nullptr;
    if (
        !entry_hook(
            tick_hook.signature,
            tick_hook.signature_length,
            tick_hook.whole,
            tick_hook.hook,
            tick_hook.argument_count,
            tick_hook.callee_pops,
            &tick_hook.function,
            tick_hook.saved,
            &trampoline,
            tick_hook.what)) {
        return false;
    }
    tick_hook.original = trampoline;
    tick_hook.on = true;
    entry_hook_counted();
    return true;
}
// and taken out
void tick_hook_remove(TickHook& tick_hook) {
    if (tick_hook.on) {
        entry_unhook(tick_hook.function, tick_hook.saved, tick_hook.whole);
        tick_hook.on = false;
    }
}
// the first place a byte string of `count` bytes occurs in the first `length` bytes of a function, or null
std::uint8_t* function_scan(
    std::uint8_t* function, std::size_t length, const std::uint8_t* pattern, std::size_t count) {
    for (std::size_t offset = 0; offset + count <= length; ++offset) {
        if (std::memcmp(function + offset, pattern, count) == 0) {
            return function + offset;
        }
    }
    return nullptr;
}
}  // namespace
