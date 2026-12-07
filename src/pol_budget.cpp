// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the frame step (step.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "step.h"
namespace {
// ---- the POL job retry budget (`pol`) ---------------------------------------------------------------------------
// The client's POL jobs (lobby and status requests, which zoning waits on) retry a transient error on the next call,
// up to 50 calls, then treat it as fatal (`cmp ecx, 0x32` on the job's retry count at +0x28). The caller runs once per
// frame, so the budget is 50 frames: 1.7 s at the native 30 fps and less as the frame rate rises, too little for a
// lobby that answers within half a second. Here a retry counts only on a frame that carries the 30 Hz pulse
// (pol_job_hook puts the count back on the others), so the 50 retries take 1.7 s at any frame rate. The probe
// records what the jobs do whether the hook is in or not (`pol off` takes it out).
// [0] highest retry count seen, [1] last negative result code, [2] frames with an active job (a debug build only), [3]
// holds applied, [4] jobs that reached 50, [5] table found (1), [6] longest retry run in ms, [7] active jobs now (a
// debug build only); the lobby idle-tick counter (+1 per call, a login or lobby error at 3600, which the zone change's
// client-init proc runs under): [8] highest value seen, [9] holds applied, [10] longest run in ms, [11] found (1)
extern "C" {
unsigned int lagb_pol[kPolStatCount] = {};  // see PolStat
}
// The client's POL job table: a 4-byte head and jobs of 0x2c bytes. The table holds 64, but the client steps only the
// first twelve: its per-frame loop, the function pol_find matches, ends at `add edi, 0x2c; cmp edi, 0x210; jl`, and
// the job step has no other caller. So the probe reads the jobs the client runs.
constexpr int kPolJobs = 12;
constexpr int kPolJobsOffset = 4;
constexpr int kPolJobBytes = 0x2c;
constexpr int kPolJobActiveOffset = 1;  // byte: the job is active
constexpr int kPolJobResultOffset = 0x20;
constexpr int kPolJobRetriesOffset = 0x28;
constexpr unsigned int kPolRetryBudget = 50;  // the client's `cmp ecx, 0x32`
constexpr int kLobbyIdleLimit = 0xe10;  // the lobby idle tick's `counter >= 0xe10`: 3600 counts
constexpr long long kPacingStallMs = 50;  // no pacing pass for this long: the clock stands in
constexpr int kPolRequestNone = -1;  // lagb_pol_req: no toggle asked
unsigned int* lobby_counter_ = nullptr;
DWORD lobby_started_ = 0;
std::uint8_t* lobby_function_ = nullptr;
constexpr int kPolSavedBytes = 8;  // room for the bytes an entry jump covers (5 of the lobby tick, 7 of the job step)
std::uint8_t lobby_saved_[kPolSavedBytes];
bool lobby_hooked_ = false;
// the per-call counter hooks (`pol on|off`): on by default
extern "C" {
int lagb_pol_on = 1;
// a toggle asked from Lua: applied at Present, on the render thread, where no hooked function is running
volatile LONG lagb_pol_req = kPolRequestNone;
}
extern LARGE_INTEGER pacing_at_;
extern LARGE_INTEGER counter_frequency_;
// should a loop present without a pacing pass, ticks come from the clock, one per 1/60 s, decided once a frame at
// Present, and the 30 Hz pulse from every second of them
bool fallback_tick_ = false;
LARGE_INTEGER fallback_at_ = {};
unsigned int fallback_ticks_ = 0;
extern "C" unsigned char lagb_pulse;
// no pacing pass for 50 ms (a load, a stall): the clock stands in for the step and the pulse
inline bool pacing_stalled() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return counter_frequency_.QuadPart > 0
        && (now.QuadPart - pacing_at_.QuadPart) * kMillisecondsPerSecond / counter_frequency_.QuadPart > kPacingStallMs;
}
// the 60 Hz stream's ticks this frame: the pacing pass's whole step, or the clock's tick while no pass runs, so the
// stream sites, the truncation stubs and the tick byte agree within a frame
inline float stream_step() {
    if (pacing_stalled()) {
        return fallback_tick_ ? quantum_ : 0.0f;
    }
    return whole_step_;
}
// whole-tick users (the site table's stream, the effect colour and seconds steps, the truncation stubs) get a tick
// on these frames: 60 a second at any frame rate, as the client's own 1/60 s logic (unchanged by the 30 Hz rule
// below: ticks are ticks)
// the staleness test comes first, so a stale whole_step_ (1 one frame in eight uncapped) cannot open the gate every
// frame of a loop without a pass
inline bool tick_frame() {
    if (!truestep_on_) {
        return true;
    }
    if (pacing_stalled()) {
        return fallback_tick_;
    }
    return stock_mode_ || whole_step_ >= 1.0f;
}
// call-counted code (budgets, holds, cadences, per-call amounts) runs on these frames only: every frame at the client's
// native 30 fps, once per 30 Hz pulse above it (at 60 fps too: the game caps at 30, so 30 calls a second is the
// reference)
inline bool pulse_frame() {
    return !truestep_on_ ? true : lagb_pulse != 0;
}
void fallback_frame() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (
        counter_frequency_.QuadPart > 0
            && (now.QuadPart - fallback_at_.QuadPart) * kTicksPerSecond >= counter_frequency_.QuadPart) {
        fallback_tick_ = true;
        fallback_at_ = now;
        ++fallback_ticks_;
    } else {
        fallback_tick_ = false;
    }
    // no pass for 50 ms: the pulse too comes from the clock
    if (pacing_stalled()) {
        lagb_pulse = (fallback_tick_ && fallback_ticks_ % kNativeFrameTicks) ? 1 : 0;
    }
}
std::uint8_t** pol_table_ = nullptr;
bool pol_searched_ = false;
DWORD pol_started_[kPolJobs] = {};
unsigned int pol_last_retries_[kPolJobs] = {};
constexpr int kPolMatchesKept = 2;  // a pattern must match once; a second match is only counted
constexpr int kPolAddressAt = 1;  // both patterns begin with `mov eax, [address]`: the address after its opcode
// The client's job table and its lobby idle counter, found once by the code that reads them.
void pol_find() {
    if (pol_searched_) {
        return;
    }
    pol_searched_ = true;
    // the client's per-frame loop over its jobs, which begins with `mov eax, [table]`; the mask leaves out the two
    // addresses
    static const std::uint8_t job_loop[] = {
        0xa1, 0, 0, 0, 0, 0x53, 0x33, 0xdb, 0x85, 0xc0, 0x75, 0x04, 0x33, 0xc0, 0x5b, 0xc3, 0x56, 0x57, 0x33, 0xff,
        0xa1, 0, 0, 0, 0, 0x8d, 0x74, 0x07, 0x04, 0x8a, 0x44, 0x07, 0x05, 0x84, 0xc0, 0x74, 0x2c
    };
    static const bool job_loop_mask[] = {
        1, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1
    };
    std::uint8_t* job_loop_matches[kPolMatchesKept];
    int job_loop_count = find_pattern(job_loop, job_loop_mask, sizeof(job_loop), job_loop_matches, kPolMatchesKept);
    if (job_loop_count != 1) {
        return;
    }
    std::uint32_t table_address;
    std::memcpy(&table_address, job_loop_matches[0] + kPolAddressAt, sizeof(table_address));
    pol_table_ = reinterpret_cast<std::uint8_t**>(table_address);
    lagb_pol[kPolStatTableFound] = 1;
    // the lobby's idle tick, whole: `mov eax, [counter]; ...; mov [counter], eax; ...; ret`
    static const std::uint8_t lobby_tick[] = {
        0xa1, 0, 0, 0, 0, 0x33, 0xc9, 0x40, 0x3d, 0x10, 0x0e, 0x00, 0x00, 0xa3, 0, 0, 0, 0, 0x0f, 0x9d, 0xc1, 0x8b,
        0xc1, 0xc3
    };
    static const bool lobby_tick_mask[] = {
        1, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1
    };
    std::uint8_t* lobby_tick_matches[kPolMatchesKept];
    if (find_pattern(lobby_tick, lobby_tick_mask, sizeof(lobby_tick), lobby_tick_matches, kPolMatchesKept) == 1) {
        std::uint32_t counter_address;
        std::memcpy(&counter_address, lobby_tick_matches[0] + kPolAddressAt, sizeof(counter_address));
        lobby_counter_ = reinterpret_cast<unsigned int*>(counter_address);
        lobby_function_ = lobby_tick_matches[0];
        lagb_pol[kPolStatLobbyFound] = 1;
    }
}
// the client's lobby idle tick, 24 bytes: `++counter; return counter >= 0xe10`, with the increment gated by the pulse
// (3600 counts: 120 s at the native 30 fps, and at any frame rate on the 30 Hz pulse)
int __attribute__((cdecl)) lobby_tick_hook() {
    EntryGuard guard;
    if (!lobby_counter_) {
        return 0;
    }
    if (pulse_frame()) {
        ++*lobby_counter_;
    } else {
        ++lagb_pol[kPolStatLobbyHolds];
    }
    unsigned int count = *lobby_counter_;
    if (count > lagb_pol[kPolStatLobbyHighest]) {
        lagb_pol[kPolStatLobbyHighest] = count;
    }
    return count >= kLobbyIdleLimit ? 1 : 0;
}
void lobby_frame() {  // the probe: how long a run of the counter lasts
    // pol[10] the highest seen, hooked or not
    if (!lobby_counter_) {
        return;
    }
    unsigned int count = *lobby_counter_;
    DWORD now = GetTickCount();
    if (count > lagb_pol[kPolStatLobbyHighest]) {
        lagb_pol[kPolStatLobbyHighest] = count;
    }
    if (!count) {
        lobby_started_ = 0;
        return;
    }
    if (!lobby_started_) {
        lobby_started_ = now;
    }
    DWORD run = now - lobby_started_;
    if (run > lagb_pol[kPolStatLobbyLongestMs]) {
        lagb_pol[kPolStatLobbyLongestMs] = run;
    }
}
typedef int (__attribute__((cdecl)) *PolJobFn)(int);
PolJobFn pol_job_original_ = nullptr;
std::uint8_t* pol_job_function_ = nullptr;
std::uint8_t pol_job_saved_[kPolSavedBytes];
bool pol_job_hooked_ = false;
constexpr int kPolJobEntryBytes = 7;  // the whole instructions the job step's entry jump covers
constexpr int kPolJobArguments = 1;  // the job step takes the job on the stack and leaves it there
const std::uint8_t kPolJobSignature[] = {
    0x53, 0x56, 0x8b, 0x74, 0x24, 0x0c, 0x57, 0x33, 0xdb, 0x33, 0xff, 0x8b, 0x46, 0x24, 0x83, 0xf8, 0x03, 0x0f, 0x87
};
int __attribute__((cdecl)) pol_job_hook(int job) {
    EntryGuard guard;
    int* retries = reinterpret_cast<int*>(job + kPolJobRetriesOffset);
    int before = *retries;
    int result = pol_job_original_(job);
    if (!pulse_frame() && *retries == before + 1) {
        *retries = before;
        ++lagb_pol[kPolStatHolds];
    }
    return result;
}
}  // namespace
