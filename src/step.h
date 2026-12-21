// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone, the frame step: an honest step for the client at any frame rate (the pacing callback, the step hand-out,
// the smoothings, the truncation stubs and tick hooks, the POL budget, the frame cap), as the other parts may use it.
#ifndef LAGB_STEP_H
#define LAGB_STEP_H
#include "core.h"

namespace {
constexpr int kTicksPerSecond = 60;  // the client's step is counted in ticks of 1/60 s
constexpr int kNativeFrameTicks = 2;  // a frame of the client's native 30 fps is two ticks
// The per-site table (src/site_table.h): every hand-out call site that truncates the step, as a loop count (L) or
// into a counter (S). Sites that use the step as a float are not listed and get the fraction.
#include "site_table.h"
constexpr int kSiteFunctionCount = sizeof(site_table_) / sizeof(site_table_[0]);

// ---- for the engine's start, unload and frame -----------------------------------------------------------------------
// the step hand-out, the pacing site, the counter getter and the smoothings put in (`truestep on`), and taken out
StartResult truestep_install();
void truestep_remove();
// a tick hook put in (the core's tick_hook_install): counted for `pol`
void entry_hook_counted();
// the two frame-counted budgets on the zoning path, gated by the 30 Hz pulse, and the tick hooks with them; and taken
// out
bool pol_install();
void pol_remove();
// once a frame (Present): the hooks asked for since the last frame, the POL budget's probe, the release queue
void pol_frame();
// `truestep on|off` and `fps N` taken (pol_frame, through engine_requests_take), as truestep_asked_ and
// frame_cap_asked_ say
void truestep_frame_request();
void frame_cap_frame_request();
// the unload's second half (teardown_release), every hook out: the frame step's tables given back
void step_release();
// the 60 Hz stream's ticks this frame: the pacing pass's whole step, or the clock's tick while no pass runs
inline float stream_step();
// the client released a probe state (the probe's release hook, on whatever thread destroys the state's object): the
// frame step's entries of the actor it belongs to go
void step_probe_state_released(const void* state);

// ---- settings and counters of the Lua interface ---------------------------------------------------------------------
constexpr int kFrameCapAuto = -1;  // frame_cap_setting_: the add-on picks the cap
extern int frame_cap_setting_;  // what the player chose: kFrameCapAuto, kFrameCapOff or a cap in fps
extern int frame_cap_fps_;  // the cap in force now, in fps; 0 means no cap
// Puts the cap the player's setting asks for in force (auto starts from kAutoCapStartFps and adjusts).
void apply_frame_cap_setting();
// `truestep on|off` (1 or 0) and `fps N` (the setting) as the Lua asked them, taken at the frame's end by the render
// thread (truestep_frame_request, frame_cap_frame_request): the frame step's patches go in and out there, where the
// haze, glow and POL hooks go in and out, and the cap's setting and the auto cap's state are the pacing's, which runs
// on that thread
constexpr LONG kTruestepNotAsked = -1;
extern volatile LONG truestep_asked_;
constexpr LONG kFrameCapNotAsked = -2;  // frame_cap_asked_: nothing asked (kFrameCapAuto is a setting)
extern volatile LONG frame_cap_asked_;
extern bool truestep_on_;
extern bool clone_patched_;  // the music load task's clone of the hand-out is patched too
extern float quantum_;  // whole-tick consumers advance in multiples of this (1 = 60 Hz, 2 = 30 Hz)
// set by the Lua while a cutscene plays (status 4, outside a zone change): cutscene_active_ puts the cutscene cap
// cutscene_fps_ (0 = none) in force; cutscene_fast_ (the fastcs setting) runs the client's own one-tick-a-frame step
// for the duration
extern bool cutscene_active_;
extern bool cutscene_fast_;
extern int cutscene_fps_;
// the game's own flag for an event's choice window, found by truestep_install (null when it was not): while it is set
// a fast cutscene runs on the normal clock and cap
extern const volatile std::uint8_t* choice_window_flag_;
// the locked cadence: one event every n frames
extern bool locked_;
extern int cadence_frames_;
// drift between the clock and the ticks handed out
extern double real_ticks_;
extern double delivered_ticks_;
// at or below 60 fps: one truncated whole step for every routine, every frame, as the client does
extern bool stock_mode_;
extern float fraction_step_;  // the step handed out as a fraction
extern float whole_step_;  // the whole ticks of this frame
struct TruestepStats {
    std::uint32_t frames;
};
extern TruestepStats truestep_stats_;
// the hand-out's call sites found at install: functions found, sites found, sites listed
extern int site_functions_found_;
extern int site_sites_found_;
extern int site_sites_total_;
// the chat caret's window, found at install (its blink is paced from the tick clock)
extern std::uint8_t** caret_window_;
// What lagb_pol counts, by position.
enum PolStat {
    kPolStatHighestRetries = 0,  // the highest retry count seen
    kPolStatLastErrorResult = 1,  // the last negative result code
    kPolStatFramesActive = 2,  // frames with an active job (a debug build only)
    kPolStatHolds = 3,  // holds applied
    kPolStatJobsAtBudget = 4,  // jobs that reached 50
    kPolStatTableFound = 5,  // 1 once the table is found
    kPolStatLongestRetryMs = 6,  // the longest retry run, in ms
    kPolStatActiveJobs = 7,  // active jobs now (a debug build only)
    kPolStatLobbyHighest = 8,  // the lobby idle-tick counter's highest value seen
    kPolStatLobbyHolds = 9,  // its holds applied
    kPolStatLobbyLongestMs = 10,  // its longest run, in ms
    kPolStatLobbyFound = 11,  // 1 once it is found
    kPolStatCount = 12
};
// What lagb_tick_undo (tick_counters.cpp) counts, by position.
enum TickUndo {
    kTickUndoShutdownFlush = 0,  // undos applied per hook, [0] to [8]
    kTickUndoMusicCountdown = 1,  // music cases 2 and 7
    kTickUndoMusicHold = 2,  // music case 4
    kTickUndoAvatarFade = 3,
    kTickUndoMouseCursor = 4,
    kTickUndoWatchdog = 5,
    kTickUndoStartupPause = 6,
    kTickUndoIndicatorRamps = 7,
    kTickUndoCameraHold = 8,
    kTickHooksInstalled = 9,  // hooks installed (counted by entry_hook_counted)
    kTickEffectColourStepsAtZero = 10,  // effect colour steps seen as 0 ticks
    kTickUndoCount = 11
};
// What lagb_trunc counts, by position.
enum TruncationStat {
    kTruncationStatSitesMatched = 0,
    kTruncationStatSitesPatched = 1,
    kTruncationStatStubCalls = 2,  // calls through the stubs
    kTruncationStatStreamAnswers = 3,  // of them, calls answered with the stream
    kTruncationStatCount = 4
};
// What lagb_smooth_stats counts, by position.
enum SmoothStat {
    kSmoothStatSitesPatched = 0,
    kSmoothStatSitesListed = 1,
    kSmoothStatTurnLoopCalls = 2,  // turn-loop stub calls
    kSmoothStatTurnLoopFractions = 3,  // of them, calls at a fraction of a tick
    kSmoothStatCount = 4
};
extern "C" {
extern unsigned int lagb_pol[kPolStatCount];  // see PolStat
// a toggle of the POL budget asked from Lua: applied at Present, on the render thread, where no hooked function is
// running
extern volatile LONG lagb_pol_req;
extern unsigned int lagb_smooth_stats[kSmoothStatCount];  // see SmoothStat
// `motionhold on|off`, and the ticks of zero after which a zero motion result stands
extern int lagb_motion_hold;
extern float lagb_motion_hold_ticks;
// `strafeband on|off`, and the band around a strafe sector's boundary in which the previous code is kept
extern int lagb_strafe_band;
extern float lagb_strafe_band_deg;
extern unsigned int lagb_trunc[kTruncationStatCount];  // see TruncationStat
extern unsigned int lagb_tick_undo[kTickUndoCount];  // see TickUndo
}

// the lobby tick, the POL job and the strafe hooks are in place (read by the Lua interface)
extern bool lobby_hooked_;
extern bool pol_job_hooked_;
extern bool strafe_hooked_;
}  // namespace

#if LAGB_DEBUG
namespace {
// read by the debug files: debug_command.inl the zone-change tick hook's record
extern TickHook zone_tick_hook_;
}  // namespace
#endif
#endif
