// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the core (core.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "core.h"
#include <emmintrin.h>
namespace {
// ---- patching the client: byte patterns and their search in FFXiMain, writing code bytes, the entry-hook thunks -----
// The x86 bytes the thunks, the trampolines and the entry jumps are made of.
constexpr std::uint8_t kX86PushEdx = 0x52;
constexpr std::uint8_t kX86PushEcx = 0x51;
constexpr std::uint8_t kX86PopEcx = 0x59;
constexpr std::uint8_t kX86PopEdx = 0x5a;
// push dword [esp + an 8-bit displacement]: the opcode, its ModRM byte and its SIB byte (esp the base)
constexpr std::uint8_t kX86PushMemory = 0xff;
constexpr std::uint8_t kX86DisplacedModRm = 0x74;
constexpr std::uint8_t kX86EspBaseSib = 0x24;
// add esp, an 8-bit immediate: the opcode and its ModRM byte
constexpr std::uint8_t kX86AddImmediate = 0x83;
constexpr std::uint8_t kX86ToEspModRm = 0xc4;
constexpr std::uint8_t kX86ReturnAndPop = 0xc2;  // ret with a 16-bit count of bytes to pop
constexpr std::uint8_t kX86Return = 0xc3;
// whether the masked pattern lies at these bytes
bool pattern_at(const std::uint8_t* bytes, const std::uint8_t* pattern, const bool* mask, std::size_t length) {
    for (std::size_t offset = 0; offset < length; ++offset) {
        if (mask[offset] && bytes[offset] != pattern[offset]) {
            return false;
        }
    }
    return true;
}
// The matches of a masked pattern in one run of bytes, added to those found so far: every match is counted, the first
// max_matches are kept, in the order they lie. `anchor` is the place in the pattern of one of its fixed bytes, or the
// pattern's length for a pattern without one. Only the places of the run that hold that byte there are compared in
// full, and they are picked out sixteen at a time: the engine searches the client's code many times at every load,
// on a thread the game waits for.
void find_pattern_in(
    const std::uint8_t* bytes,
    std::size_t size,
    const std::uint8_t* pattern,
    const bool* mask,
    std::size_t length,
    std::size_t anchor,
    std::uint8_t** matches,
    int max_matches,
    int* found) {
    if (size < length) {
        return;
    }
    constexpr std::size_t kBlockPlaces = 16;  // the bytes of an SSE2 register
    const std::size_t starts = size - length + 1;  // the places a match can begin at
    const auto compare = [&](std::size_t start) {
        if (!pattern_at(bytes + start, pattern, mask, length)) {
            return;
        }
        if (*found < max_matches) {
            matches[*found] = const_cast<std::uint8_t*>(bytes + start);
        }
        ++*found;
    };
    std::size_t start = 0;
    if (anchor < length) {
        const __m128i anchor_bytes = _mm_set1_epi8(static_cast<char>(pattern[anchor]));
        // A block is sixteen places and the byte each has where the pattern has its anchor. The last of those bytes
        // lies inside the run: start + 16 <= starts gives start + anchor + 16 <= size - length + 1 + anchor <= size.
        for (; start + kBlockPlaces <= starts; start += kBlockPlaces) {
            const __m128i block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(bytes + start + anchor));
            // a bit for each place of the block, set where the byte is the anchor's
            unsigned int candidates = static_cast<unsigned int>(_mm_movemask_epi8(_mm_cmpeq_epi8(block, anchor_bytes)));
            while (candidates) {
                compare(start + static_cast<std::size_t>(__builtin_ctz(candidates)));
                candidates &= candidates - 1;  // the lowest set bit off
            }
        }
    }
    // the places after the last whole block; every place, for a pattern without a fixed byte
    for (; start < starts; ++start) {
        compare(start);
    }
}
// How often each byte value occurs in FFXiMain's executable sections, counted at the first search. The counts choose
// which of a pattern's bytes a search goes by and nothing else: with counts that are off (the engine's own patches,
// two threads counting at once) a search is slower and finds the same.
constexpr int kByteValues = 256;
unsigned int code_byte_counts_[kByteValues];
bool code_bytes_counted_ = false;
// Every match of a masked pattern in FFXiMain's executable sections. The search goes by the pattern's fixed byte that
// is rarest in the client's code, which leaves the fewest places to compare in full.
int find_pattern(
    const std::uint8_t* pattern, const bool* mask, std::size_t length, std::uint8_t** matches, int max_matches) {
    HMODULE module = GetModuleHandleA("FFXiMain.dll");
    if (!module) {
        return 0;
    }
    const std::uint8_t* base = reinterpret_cast<const std::uint8_t*>(module);
    const IMAGE_NT_HEADERS32* nt_headers = reinterpret_cast<const IMAGE_NT_HEADERS32*>(
        base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const IMAGE_SECTION_HEADER* sections = IMAGE_FIRST_SECTION(nt_headers);
    if (!code_bytes_counted_) {
        for (unsigned section = 0; section < nt_headers->FileHeader.NumberOfSections; ++section) {
            if (!(sections[section].Characteristics & IMAGE_SCN_MEM_EXECUTE)) {
                continue;
            }
            const std::uint8_t* section_bytes = base + sections[section].VirtualAddress;
            for (std::size_t at = 0; at < sections[section].Misc.VirtualSize; ++at) {
                ++code_byte_counts_[section_bytes[at]];
            }
        }
        code_bytes_counted_ = true;
    }
    std::size_t anchor = length;
    for (std::size_t offset = 0; offset < length; ++offset) {
        if (
            mask[offset]
                && (anchor == length || code_byte_counts_[pattern[offset]] < code_byte_counts_[pattern[anchor]])) {
            anchor = offset;
        }
    }
    int found = 0;
    for (unsigned section = 0; section < nt_headers->FileHeader.NumberOfSections; ++section) {
        if (!(sections[section].Characteristics & IMAGE_SCN_MEM_EXECUTE)) {
            continue;
        }
        find_pattern_in(
            base + sections[section].VirtualAddress,
            sections[section].Misc.VirtualSize,
            pattern,
            mask,
            length,
            anchor,
            matches,
            max_matches,
            &found);
    }
    return found;
}
// whether an address lies inside the client's image
bool in_client_image(const void* address) {
    HMODULE module = GetModuleHandleA("FFXiMain.dll");
    if (!module) {
        return false;
    }
    const std::uint8_t* base = reinterpret_cast<const std::uint8_t*>(module);
    const IMAGE_NT_HEADERS32* nt_headers = reinterpret_cast<const IMAGE_NT_HEADERS32*>(
        base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const std::uint8_t* at = static_cast<const std::uint8_t*>(address);
    return at >= base && at < base + nt_headers->OptionalHeader.SizeOfImage;
}
// "a1 ?? ?? ?? ?? 8b 40" -> the bytes and the mask: a wildcard is a 0 byte with false in the mask (find_pattern reads
// the mask; a 0 is no wildcard to find_wildcard_pattern)
std::size_t parse_pattern(const char* text, std::uint8_t* bytes, bool* mask, std::size_t capacity) {
    constexpr int kHexDigitsPerByte = 2;
    constexpr int kHexBase = 16;
    constexpr int kHexLetterValue = 10;  // a and A
    std::size_t count = 0;
    while (*text && count < capacity) {
        while (*text == ' ') {
            ++text;
        }
        if (!*text) {
            break;
        }
        if (text[0] == '?' && text[1] == '?') {
            bytes[count] = 0;
            mask[count] = false;
            text += kHexDigitsPerByte;
        } else {
            // a hex digit's value; 0 for any other character
            auto hex = [](char character) {
                return character >= '0' && character <= '9' ? character - '0'
                    : character >= 'a' && character <= 'f' ? character - 'a' + kHexLetterValue
                    : character >= 'A' && character <= 'F' ? character - 'A' + kHexLetterValue
                    : 0;
            };
            bytes[count] = static_cast<std::uint8_t>(hex(text[0]) * kHexBase + hex(text[1]));
            mask[count] = true;
            text += kHexDigitsPerByte;
        }
        ++count;
    }
    return count;
}

// find_pattern for a pattern whose 0xcc bytes are wildcards; a pattern longer than the mask's room matches nothing
int find_wildcard_pattern(const std::uint8_t* pattern, std::size_t length, std::uint8_t** matches, int max_matches) {
    constexpr std::size_t kMaxPatternBytes = 64;
    constexpr std::uint8_t kWildcardByte = 0xcc;
    bool mask[kMaxPatternBytes];
    if (length > kMaxPatternBytes) {
        return 0;
    }
    for (std::size_t offset = 0; offset < length && offset < kMaxPatternBytes; ++offset) {
        mask[offset] = pattern[offset] != kWildcardByte;
    }
    return find_pattern(pattern, mask, length, matches, max_matches);
}
// writes code bytes into the client (or a page of ours): the page made writable for the copy, its protection put back
bool write_code(std::uint8_t* at, const std::uint8_t* bytes, std::size_t size) {
    DWORD old_protection;
    if (!VirtualProtect(at, size, PAGE_EXECUTE_READWRITE, &old_protection)) {
        return false;
    }
    std::memcpy(at, bytes, size);
    DWORD ignored;
    VirtualProtect(at, size, old_protection, &ignored);
    FlushInstructionCache(GetCurrentProcess(), at, size);
    return true;
}
// executable bytes for thunks, trampolines and stubs: one page for the DLL's life, never freed (core.h says why)
std::uint8_t* code_allocate(std::size_t size) {
    constexpr std::size_t kCodePageBytes = 4096;
    constexpr std::size_t kCodeAlignment = 16;
    static std::uint8_t* page = nullptr;
    static std::size_t used = 0;
    if (!page) {
        page = static_cast<std::uint8_t*>(
            VirtualAlloc(nullptr, kCodePageBytes, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!page) {
            return nullptr;
        }
    }
    size = (size + kCodeAlignment - 1) & ~static_cast<std::size_t>(kCodeAlignment - 1);
    if (used + size > kCodePageBytes) {
        return nullptr;
    }
    std::uint8_t* stub = page + used;
    used += size;
    return stub;
}
// A C hook under an entry jump must leave every register but eax as the client's function did. The client's compiler
// keeps a register live across a call to a function it knows leaves it alone (the lobby idle-tick touches only eax and
// ecx, and its caller reads edx straight after the call), and a C function may use edx. So every hook is entered
// through a thunk that saves ecx and edx, re-pushes the stack arguments, calls the hook and restores them.
// ebx/esi/edi/ebp are callee-saved in both conventions already.
// The thunk's code for the hook (register_saving_thunk keeps one a hook); null when no room is left.
std::uint8_t* emit_thunk(void* hook, int argument_count, bool callee_pops) {
    // the thunk's instructions' bytes: two pushes, one push an argument, the call, add esp, two pops, ret with a count
    constexpr std::size_t kSaveRegistersBytes = 2;
    constexpr std::size_t kPushArgumentBytes = 4;
    constexpr std::size_t kAddEspBytes = 3;
    constexpr std::size_t kRestoreRegistersBytes = 2;
    constexpr std::size_t kReturnAndPopBytes = 3;
    // a stack argument's bytes, and the two registers the thunk saves above the arguments
    constexpr int kArgumentBytes = 4;
    constexpr int kSavedRegistersBytes = 8;
    std::size_t size = kSaveRegistersBytes
        + kPushArgumentBytes * static_cast<std::size_t>(argument_count)
        + kRelativeBranchBytes
        + kAddEspBytes
        + kRestoreRegistersBytes
        + kReturnAndPopBytes;
    std::uint8_t* stub = code_allocate(size);
    if (!stub) {
        return nullptr;
    }
    std::uint8_t* out = stub;
    // push edx; push ecx
    *out++ = kX86PushEdx;
    *out++ = kX86PushEcx;
    // push dword [esp+8+4n], last argument first: each push moves the next one into the same slot
    for (int argument = 0; argument < argument_count; ++argument) {
        *out++ = kX86PushMemory;
        *out++ = kX86DisplacedModRm;
        *out++ = kX86EspBaseSib;
        *out++ = static_cast<std::uint8_t>(kSavedRegistersBytes + kArgumentBytes * argument_count);
    }
    // call hook (ecx still the client's: `this` for a thiscall hook)
    *out++ = kX86CallRelative;
    std::int32_t relative = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(hook) - reinterpret_cast<std::uintptr_t>(out + kDisplacementBytes));
    std::memcpy(out, &relative, kDisplacementBytes);
    out += kDisplacementBytes;
    // add esp, 4n
    if (argument_count && !callee_pops) {
        *out++ = kX86AddImmediate;
        *out++ = kX86ToEspModRm;
        *out++ = static_cast<std::uint8_t>(kArgumentBytes * argument_count);
    }
    // pop ecx; pop edx
    *out++ = kX86PopEcx;
    *out++ = kX86PopEdx;
    // ret [4n]
    if (argument_count && callee_pops) {
        *out++ = kX86ReturnAndPop;
        std::uint16_t pop_bytes = static_cast<std::uint16_t>(kArgumentBytes * argument_count);
        std::memcpy(out, &pop_bytes, sizeof(pop_bytes));
        out += sizeof(pop_bytes);
    } else {
        *out++ = kX86Return;
    }
    FlushInstructionCache(GetCurrentProcess(), stub, size);
    return stub;
}
// argument_count stack arguments; callee_pops: thiscall/stdcall (the hook's `ret 4n` takes the copies, the thunk's
// takes the originals), else the thunk cleans the copies
std::uint8_t* register_saving_thunk(void* hook, int argument_count, bool callee_pops) {
    // one thunk per hook for the DLL's life, however often it is installed. Not for a hook whose function returns in
    // edx:eax (none does): the pop would discard the high half
    struct MadeThunk {
        void* hook;
        int argument_count;
        bool callee_pops;
        std::uint8_t* thunk;
    };
    // Room for every hook the source installs through register_saving_thunk, and no more: 32, the 23 tick hooks, six
    // more through entry_hook (the POL job, the motion and strafe hooks, the three release hooks) and the three whose
    // parts write their own entry jump (pol_frame.cpp, probe_pass.cpp, skin_meshes.cpp). A hook past the table is
    // refused: a thunk the table does not remember would be written into the code page again at every install of its
    // hook, until the page is full.
    constexpr int kMaxThunks = 32;
    static MadeThunk thunks[kMaxThunks];
    static int thunk_count = 0;
    for (int made = 0; made < thunk_count; ++made) {
        if (
            thunks[made].hook == hook
                && thunks[made].argument_count == argument_count
                && thunks[made].callee_pops == callee_pops) {
            return thunks[made].thunk;
        }
    }
    if (thunk_count == kMaxThunks) {
        engine_failure(kFailureSetup, "hook thunk table");  // kMaxThunks hooks are in: this one is left out
        return nullptr;
    }
    std::uint8_t* stub = emit_thunk(hook, argument_count, callee_pops);
    if (!stub) {
        return nullptr;
    }
    thunks[thunk_count++] = { hook, argument_count, callee_pops, stub };
    return stub;
}
// the trampoline holds 16: the prefix and a 5-byte jump back, so a prefix is 5 to 11 bytes; the entry overwrite is the
// prefix, all `whole` of its bytes (write_entry_jump)
constexpr int kTrampolineBytes = 16;
// The trampoline a hooked function's original is called through: its first `whole` bytes, then a jump back to the
// rest of it; null when no room is left. One trampoline per function for the DLL's life (its bytes are the function's
// own, the same at every install).
std::uint8_t* trampoline_for(std::uint8_t* function, int whole) {
    struct Trampoline {
        std::uint8_t* function;
        std::uint8_t* trampoline;
    };
    constexpr int kMaxTrampolines = 32;
    static Trampoline trampolines[kMaxTrampolines];
    static int trampoline_count = 0;
    std::uint8_t* trampoline = nullptr;
    for (int made = 0; made < trampoline_count; ++made) {
        if (trampolines[made].function == function) {
            trampoline = trampolines[made].trampoline;
        }
    }
    if (!trampoline) {
        trampoline = code_allocate(kTrampolineBytes);
        if (!trampoline) {
            return nullptr;
        }
        std::memcpy(trampoline, function, whole);
        trampoline[whole] = kX86JumpRelative;
        std::int32_t relative = static_cast<std::int32_t>(
            (function + whole) - (trampoline + whole + kRelativeBranchBytes));
        std::memcpy(trampoline + whole + sizeof(kX86JumpRelative), &relative, kDisplacementBytes);
        FlushInstructionCache(GetCurrentProcess(), trampoline, kTrampolineBytes);
        if (trampoline_count < kMaxTrampolines) {
            trampolines[trampoline_count++] = { function, trampoline };
        }
    }
    return trampoline;
}
// The jump to the thunk written over a function's first `whole` bytes; false when its page could not be made writable.
bool write_entry_jump(std::uint8_t* function, std::uint8_t* thunk, int whole) {
    // the jump to the thunk, then nops to the end of the prefix (only `whole` bytes are written)
    constexpr int kEntryJumpBufferBytes = 16;
    std::uint8_t jump[kEntryJumpBufferBytes] = {
        kX86JumpRelative, 0, 0, 0, 0, kX86Nop, kX86Nop, kX86Nop, kX86Nop, kX86Nop, kX86Nop, kX86Nop, kX86Nop, kX86Nop,
        kX86Nop, kX86Nop
    };
    std::int32_t entry_relative = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(thunk) - (reinterpret_cast<std::uintptr_t>(function) + kRelativeBranchBytes));
    std::memcpy(jump + sizeof(kX86JumpRelative), &entry_relative, kDisplacementBytes);
    return write_code(function, jump, whole);
}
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
    const char* what) {
    if (whole < kRelativeBranchBytes || whole > kTrampolineBytes - kRelativeBranchBytes) {
        engine_failure(kFailureSetup, what);  // a trampoline's prefix is 5 to 11 bytes
        return false;
    }
    // only "exactly one" matters: a few places are enough to tell
    constexpr int kMatchesKept = 4;
    std::uint8_t* matches[kMatchesKept];
    int count = find_wildcard_pattern(signature, signature_length, matches, kMatchesKept);
    if (count != 1) {
        // an entry another add-on has hooked is left to it: the engine's jump would run that hook's jump from a copy
        bool other_addon = count == 0 && wildcard_function_under_other_hook(signature, signature_length);
        engine_failure(other_addon ? kFailureOtherAddon : kFailureMatch, what);
        return false;
    }
    std::uint8_t* function = matches[0];
    std::uint8_t* thunk = register_saving_thunk(hook, argument_count, callee_pops);
    if (!thunk) {
        engine_failure(kFailureSetup, what);
        return false;
    }
    std::uint8_t* trampoline = trampoline_for(function, whole);
    if (!trampoline) {
        engine_failure(kFailureSetup, what);
        return false;
    }
    // the whole prefix: the overwrite and the restore are both `whole` bytes
    std::memcpy(saved, function, static_cast<std::size_t>(whole));
    if (!write_entry_jump(function, thunk, whole)) {
        engine_failure(kFailureSetup, what);
        return false;
    }
    entry_patch_note(function, saved, whole);
    *function_out = function;
    *original_out = trampoline;
    return true;
}
}  // namespace
