#pragma once

// Envelope (ADSR) parameter table, shared by the command parser, the engine, the sketch,
// and docs/notes.md. No Arduino dependencies. Indices are positions in kEnvParams.

#include "fx_params.h"  // fxp::ParamDef

namespace envp {

enum Param : int { kAttack = 0, kDecay, kSustain, kRelease, kNumParams };

inline constexpr fxp::ParamDef kEnvParams[kNumParams] = {
  {"attack", 0.0f, 5000.0f, 5.0f, false, "%.0f"},     // ms, 0 -> full level
  {"decay", 0.0f, 5000.0f, 200.0f, false, "%.0f"},    // ms, full level -> sustain
  {"sustain", 0.0f, 1.0f, 0.7f, false, "%.2f"},       // level held while the key is down
  {"release", 0.0f, 5000.0f, 300.0f, false, "%.0f"},  // ms, current level -> 0 after note off
};

// Glide time range for each oscillator (pot 1, or the `glide` command), in ms.
constexpr float kGlideMaxMs = 2000.0f;

// MIDI note and velocity ranges for noteon / noteoff.
constexpr int kNoteMin = 0;
constexpr int kNoteMax = 127;
constexpr int kVelocityMin = 1;
constexpr int kVelocityMax = 127;
constexpr int kVelocityDefault = 100;

}  // namespace envp
