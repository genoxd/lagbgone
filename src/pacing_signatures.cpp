// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// Part of the frame step (step.h); src/lagbgone.cpp compiles it in the one translation unit.
#include "step.h"
namespace {
// ---- truestep: an honest frame step --------------------------------------------
//
// The client's pacing code averages the last four frames' elapsed time in 1/60 s ticks, TRUNCATES it to a whole
// number, raises it to the configured minimum (+0x30, 2 by default: the 30 fps cap) and caps it at 20. Everything
// that moves reads that step through one function, the step hand-out, which floors it at 1.0. Above 60 fps the step
// cannot drop below one tick, so the game runs faster than real time.
//
// Two patches:
//   1. the truncation (`call _ftol` and the integer round trip, 16 bytes) is replaced by a stub that stores the
//      un-truncated mean; the minimum and the cap of the original code still apply, and the minimum is held at 0;
//   2. the hand-out is replaced by step_handout, which answers per call site (src/site_table.h): at or below 60 fps
//      everyone gets the client's own truncated whole step; above 60 a site that uses the step as a float gets the
//      fraction, a site that truncates it into a loop count gets one tick every frame, and a site that truncates it
//      into a counter gets the 60 Hz tick stream. The rule is the client's own one, consistency per frame, extended
//      to frame rates it never ran at.
constexpr float kStepCapTicks = 20.0f;  // the client caps the step at 20 ticks
constexpr long long kMillisecondsPerSecond = 1000;
// The game object's fields the pacing code and the hand-out use (the instructions of kPacingSignature and
// kHandoutSignature below)
constexpr int kGameStepOffset = 0x28;  // float: the step, as the hand-out reads it
constexpr int kGameMeanStepOffset = 0x2c;  // float: the mean of the frames' ticks, before the truncation
constexpr int kGameMinimumTicksOffset = 0x30;  // int: the configured minimum
constexpr int kGameFrameCounterOffset = 0x34;  // the per-frame counter its getter returns
constexpr int kGameWholeTicksOffset = 0x38;  // int: on_pacing writes the frame's whole ticks here
constexpr int kGameAccumulatorOffset = 0x3c;  // float: on_pacing writes its accumulator here
// Patterns are written with 0xcc as the wildcard byte; masks are derived once.
const std::uint8_t kPacingSignature[] = {
    0xd9, 0x46, 0x2c, 0xd8, 0x0d, 0xcc, 0xcc, 0xcc, 0xcc, 0xd9, 0x56, 0x2c, 0xe8, 0xcc, 0xcc, 0xcc, 0xcc, 0x89, 0x44,
    0x24, 0x18, 0xdb, 0x44, 0x24, 0x18, 0xd9, 0x56, 0x28, 0xdb, 0x46, 0x30
};
const std::uint8_t kHandoutSignature[] = {
    0x8b, 0x0d, 0xcc, 0xcc, 0xcc, 0xcc, 0xd9, 0x41, 0x28, 0xd8, 0x1d, 0xcc, 0xcc, 0xcc, 0xcc, 0xdf, 0xe0, 0xf6, 0xc4,
    0x05, 0x7a, 0x07, 0xd9, 0x05, 0xcc, 0xcc, 0xcc, 0xcc, 0xc3, 0xd9, 0x41, 0x28, 0xc3
};
}  // namespace
