// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone debug build only (build.sh debug): diagnostics and test hooks. A release build compiles none of this file.
//
// //lagbgone debug frames
//     Prints the frames presented since the last call, their mean rate and the slowest single frame, then starts over.
//
// //lagbgone debug grab N
//     Writes the frame of the N-th haze frame from now (C:\\lagbgone_frame.bmp, a quarter size).
//
// //lagbgone debug shader
//     Tests what the haze pass needs from the layer under the game (see debug_shader_test).
//
// //lagbgone debug hazet [N]
//     A haze run goes to the pass at N steps (haze_commit_); a number no run reaches leaves every run to the fan batch.
//
// //lagbgone debug hazeverify
//     On and off. While on, every step the hook would skip runs in the client instead, and the twelve vertices the hook
//     would have added to the fan batch are compared with the twelve the client's own fan then adds. Prints the counts.
//
// //lagbgone debug hazedump <path prefix> [skip [every [count]]]
//     Records haze frames as the client draws them. A haze frame is one in which the client makes a haze capture (the
//     copy of the area under a screen-distortion element; a whole-frame capture belongs to another effect and is left
//     out). Counting the haze frames from the command on, it records number `skip` (default 0, the first) and then
//     every `every`-th (default 1) until `count` (default 1) are recorded. Run it with `fx share off` and
//     `fx lowres off`, so that every capture and fan in the record is the client's own. For haze frame n:
//       <prefix>_f<n>.txt             the frame's size; per run its capture quad and every fan with the state it was
//       drawn under
//       <prefix>_f<n>_r<k>_start.raw  the frame under run k's capture box, plus a margin, before the run's first
//       capture
//       <prefix>_f<n>_r<k>_end.raw    the same pixels after the run's last fan
//       <prefix>_f<n>_r<k>_mask.raw   white where the fan passes the client's depth test (the fan drawn once more,
//       alone)
//     A run is consecutive capture + fan pairs that share one capture quad, with nothing else drawn on the frame in
//     between. The .raw files are the crop's rows, four bytes a pixel, in the frame's own format.
//
// //lagbgone debug hazepair <path prefix> [nodraw] [skip [every [count]]]
//     hazedump, and each run whose pictures are written drawn a second time by the haze pass, from the same pixels. Run
//     it with `fx share off` (every capture and fan is the client's own) and `fx lowres on` (the pass reads the frame's
//     depth from the effects layer's depth texture). Run k's crop is its capture box joined to the frame pixels its
//     first fan covers, plus the margin (the .txt line `pair crop`); every .raw file of the run is that crop, and a run
//     that draws no fan has none. START is read at the first fan, before it is drawn: the frame stands as at the run's
//     first capture, since anything else drawn on it in between ends the run. At the run's end, after END (the client's
//     own drawing of the run) is read, START goes back into the frame, the pass draws the whole run over it as haze_end
//     draws a run (haze_ set up as haze_open, haze_first_step, haze_count and haze_commit leave it, every fan's opacity
//     counted, the run never open), the crop is read back, and END goes back, so the frame goes on as the client left
//     it:
//       <prefix>_f<n>_r<k>_ours.raw   the crop with the pass's drawing of run k over START
//     In the .txt: `pair share <0|1> layer <mode> nodraw <0|1> frame_texture <0|1>` after the frame line (frame_texture
//     1: the frame target is the top level of the texture the capture samples, which the pass reads); per run `sums k n
//     <steps> s1 .. s2 .. s3 .. s4 .. op_max .. capped_sum ..` (the opacities as the pass counted them) and `ours k
//     drawn`, or `ours none <why>` with no _ours.raw when the pass cannot draw the run (a run below haze_commit_ steps
//     is drawn all the same; one whose every step is fully transparent is drawn as nothing, as haze_end does). The
//     effects layer about to paint onto the frame ends the open run (`pair ended by composite`). With `nodraw` the pass
//     draws nothing and the line is `ours k nodraw`: _ours.raw must equal _start.raw byte for byte, and the frame
//     afterwards holds END again.

#include "debug_test_ps.h"
#include "debug_trace.inl"
#include "debug_cpu.inl"

namespace {
#include "debug_helpers.inl"
#include "debug_hazepair.inl"
}  // namespace

#include "debug_haze.inl"
#include "debug_calls.inl"
#include "debug_sprites.inl"
#include "debug_texels.inl"
#include "debug_haze_stats.inl"
#include "debug_checks.inl"
#include "debug_bmp.inl"
#include "debug_frame_dump.inl"
#include "debug_frame.inl"
#include "debug_rt_census.inl"
#include "debug_count_only.inl"
#include "debug_pol_mask.inl"
#include "debug_frame_copies.inl"
#include "debug_skin_validate.inl"
#include "debug_skin_ab.inl"
#include "debug_zone_validate.inl"
#include "debug_zone_diagnosis.inl"
#include "debug_shadow_compare.inl"
#include "debug_fx_census.inl"
#include "debug_fx_range.inl"
#include "debug_fx_ab.inl"
#include "debug_fx_depth_tolerance.inl"
#include "debug_fx_dump.inl"
#include "debug_fx_rect_check.inl"
#include "debug_release_checks.inl"
#include "debug_command.inl"
#include "debug_lua.inl"
