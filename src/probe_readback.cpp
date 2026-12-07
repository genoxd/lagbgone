// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the probe (probe.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "probe.h"
#include "step.h"
namespace {
// ---- the read-back the engine replaces, and the signature it is found by ------------------------------------------
// The read-back we replace: thiscall on the probe state, one stack argument
// (a flag, always 0), `ret 4`, returns the visible count 0..256.
typedef int (__attribute__((thiscall)) *ReadbackFn)(ProbeState* self, int flag);

// Its signature. The first instruction is `mov eax, [the shared probe target]`, five bytes, which the jump
// overwrites whole.
const std::uint8_t kProbeReadbackSignature[] = {
    0xa1, 0, 0, 0, 0, 0x83, 0xec, 0x10, 0x8d, 0x54, 0x24, 0x00, 0x8b, 0x40, 0x0c, 0x55, 0x56, 0x57, 0x33, 0xff, 0x8b,
    0xe9, 0x8b, 0x08
};
const bool kProbeReadbackSignatureMask[] = {
    true, false, false, false, false, true, true, true, true, true, true, true, true, true, true, true, true, true,
    true, true, true, true, true, true
};

// ---- per-state records --------------------------------------------------------

constexpr int kProbeRingSurfaces = 4;  // surfaces per probe state; the depth in use adapts to the frame rate
// A probe state's record, keyed in probe_records_ by the state's address: made at the state's first call, removed when
// the client destroys the state (probe_state_released). Its birth tells it from an earlier record at the same address:
// what the probe pass queued or read back for a state carries the birth, and is dropped when the record is not that
// one.
struct ProbeRecord {
    IDirect3DSurface8* surface[kProbeRingSurfaces];
    int head;  // next surface to copy into
    int queued;  // copies issued and not yet read (at most depth - 1)
    int last_count;  // what the last read gave (256 = visible until known)
    int answer;  // what the visibility test returns for this state (deferred pass)
    std::uint32_t birth;  // the record's number among those made since the load
};
constexpr std::uintptr_t kRelativeJumpSize = kRelativeBranchBytes;  // the opcode and its 32-bit displacement
// probe_ring_depth_set: the mean frame step, in ticks, at 150 and 300 fps, and the depths below, between and above
constexpr float kProbeStepAt150Fps = 0.4f;
constexpr float kProbeStepAt300Fps = 0.2f;
constexpr int kProbeRingDepthBelow150Fps = 2;
constexpr int kProbeRingDepthBelow300Fps = 3;
constexpr int kProbeRingDepthAbove300Fps = 4;
int probe_ring_depth_ = kProbeRingDepthBelow150Fps;  // set from the frame step (probe_ring_depth_set)

GrowingTable<ProbeRecord> probe_records_;
std::uint32_t probe_record_births_ = 0;  // records made since the load: the next record's birth

// ---- engine state -------------------------------------------------------------

std::uint8_t* probe_readback_function_ = nullptr;  // the hooked function
std::uint8_t probe_readback_saved_[kRelativeJumpSize];  // the bytes the engine's jump replaces
bool probe_readback_hooked_ = false;
bool probe_readback_deferred_ = true;  // false = behave exactly like the client
ProbeTarget** probe_target_global_ = nullptr;  // the client's pointer to the shared probe target
D3DFORMAT probe_format_ = D3DFMT_UNKNOWN;
bool probe_ring_surfaces_failed_ = false;  // creation failed once: stay synchronous

ProbeReadbackStats probe_readback_stats_;
// the probe's 16 x 16 texture and the client's way of counting it: every second row and every second pixel of a row,
// 8 x 8 samples, each set sample counting 4 (the top bit of a byte, 0x80, shifted right by five), 0 to 256
constexpr int kProbeTextureSize = 16;
constexpr int kProbeSamplesPerSide = 8;
constexpr int kProbeSampleStep = 2;
constexpr std::uint32_t kProbeSampleBit = 0x80u;
constexpr int kProbeSampleShift = 5;
constexpr int kProbeFullyVisible = 256;  // the count of a probe all of whose samples are set; also "not known yet"

// ---- the client's own algorithm, kept for the synchronous path -----------------
// Copies the 16 x 16 probe texture into `destination`.
bool probe_copy(IDirect3DSurface8* destination) {
    ProbeTarget* probe_target = probe_target_global_ ? *probe_target_global_ : nullptr;
    if (!probe_target || !probe_target->texture || !device_) {
        return false;
    }
    IDirect3DSurface8* level = nullptr;
    if (FAILED(probe_target->texture->GetSurfaceLevel(0, &level)) || !level) {
        return false;
    }
    RECT rectangle = { 0, 0, kProbeTextureSize, kProbeTextureSize };
    POINT origin = { 0, 0 };
    HRESULT result = device_->CopyRects(level, &rectangle, 1, destination, &origin);
    level->Release();
    return SUCCEEDED(result);
}

// Locks `source` and counts set pixels the way the client does: eight rows (every
// second), eight dwords a row (every second pixel), the sum of `dword & 0x80`
// shifted right by five, so 4 per sample and at most 256.
int probe_count(IDirect3DSurface8* source, bool* ok) {
    D3DLOCKED_RECT locked_rect;
    RECT rectangle = { 0, 0, kProbeTextureSize, kProbeTextureSize };
    if (FAILED(source->LockRect(&locked_rect, &rectangle, D3DLOCK_READONLY)) || !locked_rect.pBits) {
        *ok = false;
        return kProbeFullyVisible;
    }
    std::uint32_t sum = 0;
    const std::uint8_t* rows = static_cast<const std::uint8_t*>(locked_rect.pBits);
    for (int y = 0; y < kProbeSamplesPerSide; ++y) {
        const std::uint32_t* row = reinterpret_cast<const std::uint32_t*>(
            rows + static_cast<std::ptrdiff_t>(y) * kProbeSampleStep * locked_rect.Pitch);
        for (int x = 0; x < kProbeSamplesPerSide; ++x) {
            sum += row[x * kProbeSampleStep] & kProbeSampleBit;
        }
    }
    source->UnlockRect();
    *ok = true;
    return static_cast<int>(sum >> kProbeSampleShift);
}

// The read-back as the client makes it: the copy into the state's own surface and the count from it at once. A copy
// or a lock that fails counts as fully visible.
int probe_read_synchronous(ProbeState* self) {
    ++probe_readback_stats_.synchronous;
    if (!self->surface || !probe_copy(self->surface)) {
        ++probe_readback_stats_.copy_failures;
        return kProbeFullyVisible;
    }
    bool ok;
    int count = probe_count(self->surface, &ok);
    if (!ok) {
        ++probe_readback_stats_.lock_failures;
    }
    return count;
}

// ---- the client's probe-state release: a state's record goes when the state does ---------------------------------
// The client's probe-state release, thiscall on the state: it releases the surface at +4. The destructors of the
// effect element (the state at +0x17f), the door (+0x88c) and the skeleton actor (+0x8f0) call it on their probe
// state, and the render globals' shut-down on a state no code of the client sets; those are its only callers. Its
// first two instructions, `mov eax, [ecx + 4]; test eax, eax`, are five bytes with no relative operand.
const std::uint8_t probe_release_signature_[] = {
    0x8b, 0x41, 0x04, 0x85, 0xc0, 0x74, 0x06, 0x8b, 0x08, 0x50, 0xff, 0x51, 0x08, 0xc3
};
constexpr int kProbeReleaseWhole = 5;  // the bytes the entry jump overwrites, run in the trampoline
typedef void (__attribute__((thiscall)) *ProbeReleaseFn)(ProbeState* self);
ProbeReleaseFn probe_release_original_ = nullptr;  // the trampoline into the client's release
std::uint8_t* probe_release_function_ = nullptr;
std::uint8_t probe_release_saved_[kProbeReleaseWhole];
bool probe_release_hooked_ = false;

// Which threads destroy actors, doors and effect elements is not established from the client's code. A state destroyed
// on another thread than the render thread waits here, under the lock, and the render thread forgets its record before
// its next lookup: the table is the render thread's alone.
GrowingArray<ProbeState*> probe_deaths_;
volatile LONG probe_deaths_lock_ = 0;
volatile LONG probe_deaths_waiting_ = 0;  // 1 while probe_deaths_ holds any
volatile LONG probe_deaths_lost_ = 0;  // a death could not be kept for want of memory: every record goes
// a debug build counts the releases, and those that came on another thread than the render thread
LAGB_DEBUG_ONLY(volatile LONG probe_deaths_seen_ = 0, probe_deaths_off_thread_ = 0);

// ---- records ------------------------------------------------------------------
// every surface of a record given back
void probe_record_release(ProbeRecord& record) {
    for (int slot = 0; slot < kProbeRingSurfaces; ++slot) {
        if (record.surface[slot]) {
            record.surface[slot]->Release();
            record.surface[slot] = nullptr;
            --probe_readback_stats_.surfaces;
        }
    }
}
// the state's record removed, its surfaces given back (the render thread)
void probe_record_forget(ProbeState* self) {
    const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(self);
    if (ProbeRecord* record = probe_records_.find(key)) {
        probe_record_release(*record);
        probe_records_.erase(key);
    }
}
// every record removed and the table's memory given back (the unload, or a death that could not be kept)
void probe_records_drop() {
    probe_records_.walk([](std::uintptr_t, ProbeRecord& record) { probe_record_release(record); });
    probe_records_.release();
}
// the list's lock, taken and given back
void probe_deaths_lock() {
    while (InterlockedExchange(&probe_deaths_lock_, 1)) {
        YieldProcessor();
    }
}
void probe_deaths_unlock() {
    InterlockedExchange(&probe_deaths_lock_, 0);
}
// a state destroyed on another thread, kept for the render thread; dropped once the hook is out (the teardown gives the
// list back)
void probe_death_hand_over(ProbeState* self) {
    probe_deaths_lock();
    if (probe_release_hooked_) {
        if (ProbeState** death = probe_deaths_.push()) {
            *death = self;
        } else {
            probe_deaths_lost_ = 1;
        }
        probe_deaths_waiting_ = 1;
    }
    probe_deaths_unlock();
}
// the deaths other threads handed over, applied (the render thread)
void probe_deaths_apply() {
    probe_deaths_lock();
    for (std::size_t index = 0; index < probe_deaths_.count(); ++index) {
        probe_record_forget(probe_deaths_[index]);
    }
    probe_deaths_.clear();
    const bool lost = probe_deaths_lost_ != 0;
    probe_deaths_lost_ = 0;
    probe_deaths_waiting_ = 0;
    probe_deaths_unlock();
    if (lost) {
        probe_records_drop();
    }
}
// before every lookup: no record of a state destroyed on another thread is found
inline void probe_deaths_settle() {
    if (probe_deaths_waiting_) {
        probe_deaths_apply();
    }
}

// The state's record, made at its first call. Null when none can be had: no memory, or no release hook (a record that
// could never leave is not made). Every caller then answers as the client does.
ProbeRecord* probe_record_find_or_make(ProbeState* self) {
    probe_deaths_settle();
    const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(self);
    if (ProbeRecord* found = probe_records_.find(key)) {
        return found;
    }
    if (!probe_release_hooked_) {
        return nullptr;
    }
    ProbeRecord* made = probe_records_.insert(key);
    if (made) {
        made->last_count = kProbeFullyVisible;
        made->answer = kProbeFullyVisible;
        made->birth = ++probe_record_births_;
        ++probe_readback_stats_.states;
    }
    return made;
}
// the state's record if it is still the one born `birth` (what the probe pass queued, or reads back flushes later)
ProbeRecord* probe_record_of(ProbeState* self, std::uint32_t birth) {
    probe_deaths_settle();
    ProbeRecord* found = probe_records_.find(reinterpret_cast<std::uintptr_t>(self));
    return found && found->birth == birth ? found : nullptr;
}

// inline, as probe_read_back is: the client's every read-back runs it
__attribute__((always_inline)) inline bool probe_record_surfaces(ProbeRecord* record) {
    // All kProbeRingSurfaces surfaces, whatever the depth in use: the head index cycles
    // over all of them, and the depth may grow between two calls.
    bool complete = true;
    for (int slot = 0; slot < kProbeRingSurfaces; ++slot) {
        if (!record->surface[slot]) {
            complete = false;
        }
    }
    if (complete) {
        return true;
    }
    if (probe_ring_surfaces_failed_ || !device_ || probe_format_ == D3DFMT_UNKNOWN) {
        return false;
    }
    for (int slot = 0; slot < kProbeRingSurfaces; ++slot) {
        if (record->surface[slot]) {
            continue;
        }
        // A system-memory image surface, not a lockable render target: under
        // DXVK a lock on a render target issues a fresh GPU-to-host copy and
        // waits for it behind everything queued, which is the stall again.
        // CopyRects into a system-memory surface queues the readback at copy
        // time, so a lock one call later finds the data already arrived.
        IDirect3DSurface8* surface = nullptr;
        if (
            FAILED(device_->CreateImageSurface(kProbeTextureSize, kProbeTextureSize, probe_format_, &surface))
                || !surface) {
            probe_ring_surfaces_failed_ = true;
            engine_failure(kFailureGraphics, "probe read-back surface");  // the read-back stays synchronous
            return false;
        }
        record->surface[slot] = surface;
        ++probe_readback_stats_.surfaces;
    }
    return true;
}

// ---- the replacement ------------------------------------------------------------
// A state's read-back, the client's call or the probe pass's own probe of it: through its record's ring of copies, or
// the client's own way without a record (or without the ring's surfaces). Inline: the client's every read-back runs it.
__attribute__((always_inline)) inline int probe_read_back(ProbeState* self, ProbeRecord* record) {
    ++probe_readback_stats_.calls;
    if (!record || !probe_record_surfaces(record)) {
        return probe_read_synchronous(self);
    }

    // 1. When the ring holds depth - 1 unread copies, read the oldest: it was
    //    queued depth - 1 calls ago, far enough back for the GPU to be done
    //    with it even when it runs a frame or two behind.
    int depth = probe_ring_depth_;
    // depth shrank: drop the extra history
    if (record->queued > depth - 1) {
        record->queued = depth - 1;
    }
    if (record->queued >= depth - 1 && record->queued > 0) {
        int oldest = (record->head - record->queued + kProbeRingSurfaces) % kProbeRingSurfaces;
        bool ok;
        int count = probe_count(record->surface[oldest], &ok);
        if (ok) {
            record->last_count = count;
        } else {
            ++probe_readback_stats_.lock_failures;
        }
        --record->queued;
    }
    // 2. Queue this call's result into the next surface; it is read depth - 1 calls from now.
    if (probe_copy(record->surface[record->head])) {
        record->head = (record->head + 1) % kProbeRingSurfaces;
        ++record->queued;
        ++probe_readback_stats_.deferred;
    } else {
        ++probe_readback_stats_.copy_failures;
    }
    return record->last_count;
}
// In place of the client's read-back (its one stack argument, the flag, is not used): through the state's record
// while the deferral is on, the client's own way otherwise.
int __attribute__((thiscall)) probe_readback_hook(ProbeState* self, int) {
    HookGuard guard;
    LAGB_DEBUG_ONLY(trace(kTraceProbeReadBack, reinterpret_cast<unsigned int>(self)));
    // the client never passes null; stay harmless if it ever does
    if (!self) {
        ++probe_readback_stats_.calls;
        return kProbeFullyVisible;
    }
    return probe_read_back(self, probe_readback_deferred_ ? probe_record_find_or_make(self) : nullptr);
}

// The client destroys a probe state, on whatever thread destroys its actor, door or effect element: the state's record
// goes, so a new state at the same address starts with none (a dead state's last answer would show or hide it).
void __attribute__((thiscall)) probe_state_released(ProbeState* self) {
    EntryGuard guard;
    LAGB_DEBUG_ONLY(InterlockedIncrement(&probe_deaths_seen_));
    if (on_render_thread()) {
        probe_record_forget(self);
    } else {
        LAGB_DEBUG_ONLY(if (lagb_render_tid) { InterlockedIncrement(&probe_deaths_off_thread_); });
        probe_death_hand_over(self);
    }
    step_probe_state_released(self);
    probe_release_original_(self);
}
// The release hook put in, once the read-back is patched. Without it a record could never leave, so none is made: the
// read-back stays the client's own, the probe pass is not started (probe_install), and entry_hook reports it.
void probe_release_install() {
    void* original = nullptr;
    if (
        !entry_hook(
            probe_release_signature_,
            sizeof(probe_release_signature_),
            kProbeReleaseWhole,
            reinterpret_cast<void*>(&probe_state_released),
            0,
            true,
            &probe_release_function_,
            probe_release_saved_,
            &original,
            "probe-state release hook")) {
        return;
    }
    probe_release_original_ = reinterpret_cast<ProbeReleaseFn>(original);
    probe_release_hooked_ = true;
}

// ---- locating and patching -----------------------------------------------------
// Where the relative jump at `jump` goes: its displacement counts from the end of the instruction.
std::uintptr_t relative_jump_target(const std::uint8_t* jump) {
    std::int32_t displacement;
    std::memcpy(&displacement, jump + sizeof(kX86JumpRelative), sizeof(displacement));
    return reinterpret_cast<std::uintptr_t>(jump) + kRelativeJumpSize + static_cast<std::uintptr_t>(displacement);
}

// Whether `address` lies inside a loaded module whose file is named _lagbgone.dll, in any folder and any letter case.
bool inside_lagbgone_module(std::uintptr_t address) {
    HMODULE containing_module = nullptr;
    const DWORD flags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
    if (!GetModuleHandleExA(flags, reinterpret_cast<LPCSTR>(address), &containing_module)) {
        return false;
    }
    char path[MAX_PATH];
    const DWORD length = GetModuleFileNameA(containing_module, path, MAX_PATH);
    // a path cut short at the buffer's end has lost its file name
    if (length == 0 || length >= MAX_PATH) {
        return false;
    }
    const char* file_name = path;
    for (const char* character = path; *character; ++character) {
        if (*character == '\\' || *character == '/') {
            file_name = character + 1;
        }
    }
    return _stricmp(file_name, "_lagbgone.dll") == 0;
}

// Why the read-back signature was not found. install() writes a relative jump over the first five bytes of the
// function, and the signature compares the first of them, so a copy of lagbgone that has patched the function hides it
// from every other copy. With that byte not compared either, the five bytes of the jump are all skipped and the patched
// function is found again.
StartResult probe_readback_missing_cause() {
    bool mask_without_first_byte[sizeof(kProbeReadbackSignature)];
    std::copy(
        kProbeReadbackSignatureMask,
        kProbeReadbackSignatureMask + sizeof(kProbeReadbackSignature),
        mask_without_first_byte);
    mask_without_first_byte[0] = false;
    std::uint8_t* match = nullptr;
    if (
        find_pattern(kProbeReadbackSignature, mask_without_first_byte, sizeof(kProbeReadbackSignature), &match, 1) != 1
    ) {
        return kStartUnknownGameVersion;
    }
    if (match[0] != kX86JumpRelative) {
        return kStartUnknownGameVersion;
    }
    if (!inside_lagbgone_module(relative_jump_target(match))) {
        return kStartReadBackJumpElsewhere;
    }
    return kStartAnotherCopyLoaded;
}

// The read-back function: the one place in FFXiMain's code that matches its signature. On failure, `failure` says why.
std::uint8_t* probe_readback_find(StartResult* failure) {
    if (!GetModuleHandleA("FFXiMain.dll")) {
        *failure = kStartGameModuleMissing;
        return nullptr;
    }
    std::uint8_t* match = nullptr;
    const int found = find_pattern(
        kProbeReadbackSignature, kProbeReadbackSignatureMask, sizeof(kProbeReadbackSignature), &match, 1);
    if (found == 1) {
        return match;
    }
    *failure = found ? kStartUnknownGameVersion : probe_readback_missing_cause();
    return nullptr;
}
// Whether the shared probe target's two objects are Direct3D's: their method tables lie inside the loaded d3d8 module.
StartResult probe_readback_objects_checked(const ProbeTarget& probe_target) {
    HMODULE d3d8 = GetModuleHandleA("d3d8.dll");
    if (!d3d8) {
        return kStartDirect3dModuleMissing;
    }
    const std::uint8_t* module_start = reinterpret_cast<const std::uint8_t*>(d3d8);
    const IMAGE_NT_HEADERS32* nt_headers = reinterpret_cast<const IMAGE_NT_HEADERS32*>(
        module_start + reinterpret_cast<const IMAGE_DOS_HEADER*>(module_start)->e_lfanew);
    const std::uint8_t* module_end = module_start + nt_headers->OptionalHeader.SizeOfImage;
    const std::uint8_t* texture_table = *reinterpret_cast<const std::uint8_t* const*>(probe_target.texture);
    const std::uint8_t* surface_table = *reinterpret_cast<const std::uint8_t* const*>(probe_target.shared);
    const bool inside = texture_table >= module_start
        && texture_table < module_end
        && surface_table >= module_start
        && surface_table < module_end;
    return inside ? kStartSucceeded : kStartProbeObjectsNotDirect3d;
}
// The client's device and the probe surfaces' format, from the shared surface; the device is AddRef'd (device_).
StartResult probe_readback_device_taken(const ProbeTarget& probe_target) {
    if (FAILED(probe_target.shared->GetDevice(&device_)) || !device_) {
        return kStartGetDeviceFailed;
    }
    D3DSURFACE_DESC description;
    if (FAILED(probe_target.shared->GetDesc(&description))) {
        device_->Release();
        device_ = nullptr;
        return kStartGetDescFailed;
    }
    probe_format_ = description.Format;
    return kStartSucceeded;
}
// The relative jump to probe_readback_hook written over the function's first instruction, its bytes kept; false when
// its page could not be made writable.
bool probe_readback_jump_written(std::uint8_t* function) {
    std::memcpy(probe_readback_saved_, function, kRelativeJumpSize);
    std::uint8_t jump[kRelativeJumpSize];
    jump[0] = kX86JumpRelative;
    const std::int32_t displacement = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(&probe_readback_hook) - (
            reinterpret_cast<std::uintptr_t>(function) + kRelativeJumpSize));
    std::memcpy(jump + sizeof(kX86JumpRelative), &displacement, sizeof(displacement));
    return write_code(function, jump, kRelativeJumpSize);
}
// The read-back function patched (the engine's start, install): found, its shared probe target read from its first
// instruction (`mov eax, [imm32]`) and checked, the client's device taken, the jump written, then the release hook
// put in.
StartResult probe_readback_install() {
    StartResult failure = kStartSucceeded;
    std::uint8_t* function = probe_readback_find(&failure);
    if (!function) {
        return failure;
    }
    // the address after the one-byte opcode of `mov eax, [imm32]`
    constexpr int kReadbackTargetOperandOffset = 1;
    std::uint32_t probe_target_address;
    std::memcpy(&probe_target_address, function + kReadbackTargetOperandOffset, sizeof(probe_target_address));
    probe_target_global_ = reinterpret_cast<ProbeTarget**>(probe_target_address);
    const ProbeTarget* probe_target = *probe_target_global_;
    if (!probe_target || !probe_target->shared || !probe_target->texture) {
        return kStartGameStillStarting;
    }
    const StartResult objects = probe_readback_objects_checked(*probe_target);
    if (objects != kStartSucceeded) {
        return objects;
    }
    const StartResult device = probe_readback_device_taken(*probe_target);
    if (device != kStartSucceeded) {
        return device;
    }
    if (!probe_readback_jump_written(function)) {
        device_->Release();
        device_ = nullptr;
        return kStartReadBackPatchRefused;
    }
    probe_readback_function_ = function;
    probe_readback_hooked_ = true;
    probe_release_install();
    return kStartSucceeded;
}
// whether the read-back function is patched
inline bool readback_hooked() {
    return probe_readback_hooked_;
}
// the release hook and the read-back's jump taken out, the client's bytes back
void probe_readback_remove() {
    if (probe_release_hooked_) {
        entry_unhook(probe_release_function_, probe_release_saved_, kProbeReleaseWhole);
        probe_release_hooked_ = false;
    }
    if (probe_readback_hooked_) {
        write_code(probe_readback_function_, probe_readback_saved_, kRelativeJumpSize);
        probe_readback_hooked_ = false;
    }
}
// Every record and its surfaces given back, and the list of deaths handed over (under its lock: a thread that entered
// the release hook before it came out may still be handing one over).
void probe_records_release() {
    probe_records_drop();
    probe_deaths_lock();
    probe_deaths_.release();
    probe_deaths_waiting_ = 0;
    probe_deaths_lost_ = 0;
    probe_deaths_unlock();
}
// 2 up to ~150 fps, 3 to ~300, 4 above
void probe_ring_depth_set(float mean) {
    probe_ring_depth_ = mean >= kProbeStepAt150Fps ? kProbeRingDepthBelow150Fps
        : mean >= kProbeStepAt300Fps ? kProbeRingDepthBelow300Fps
        : kProbeRingDepthAbove300Fps;
}
}  // namespace
