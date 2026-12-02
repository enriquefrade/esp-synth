#pragma once

// Effect and parameter definitions shared by the command parser (cmd.cpp), the effects
// engine (fx.cpp), the sketch, and the docs (docs/effects.md). No Arduino dependencies.
// Order matters: effect and parameter indices are positions in these tables.

namespace fxp {

enum Effect : int { kFilter = 0, kTremolo, kVibrato, kDelay, kPhaser, kSlicer, kNumEffects };

constexpr int kMaxParams = 4;

struct ParamDef {
  const char *name;
  float min;
  float max;
  float def;
  bool integer;     // value must be a whole number
  const char *fmt;  // printf format for the `fx` status line
};

struct EffectDef {
  const char *name;
  const char *shortName;  // 3-letter label for the screen
  int numParams;
  ParamDef params[kMaxParams];
};

inline constexpr EffectDef kEffects[kNumEffects] = {
  {"filter", "FLT", 2, {
    {"cutoff", 20.0f, 10000.0f, 2000.0f, false, "%.0f"},   // Hz
    {"res", 0.0f, 0.95f, 0.2f, false, "%.2f"},             // resonance
  }},
  {"tremolo", "TRM", 2, {
    {"rate", 0.1f, 20.0f, 5.0f, false, "%.2f"},            // Hz
    {"depth", 0.0f, 1.0f, 0.5f, false, "%.2f"},
  }},
  {"vibrato", "VIB", 2, {
    {"rate", 0.1f, 20.0f, 5.0f, false, "%.2f"},            // Hz
    {"depth", 0.0f, 100.0f, 20.0f, false, "%.0f"},         // cents
  }},
  {"delay", "DLY", 3, {
    {"time", 10.0f, 1000.0f, 300.0f, false, "%.0f"},       // ms
    {"feedback", 0.0f, 0.95f, 0.4f, false, "%.2f"},
    {"mix", 0.0f, 1.0f, 0.3f, false, "%.2f"},
  }},
  {"phaser", "PHS", 3, {
    {"rate", 0.05f, 5.0f, 0.5f, false, "%.2f"},            // Hz
    {"depth", 0.0f, 1.0f, 0.7f, false, "%.2f"},
    {"feedback", 0.0f, 0.9f, 0.5f, false, "%.2f"},
  }},
  {"slicer", "SLC", 4, {
    {"rate", 0.5f, 32.0f, 4.0f, false, "%.2f"},            // slices per second (free running)
    {"duty", 0.05f, 1.0f, 0.5f, false, "%.2f"},            // open fraction of each slice
    {"depth", 0.0f, 1.0f, 1.0f, false, "%.2f"},            // 1 = full mute when closed
    {"div", 0.0f, 16.0f, 0.0f, true, "%.0f"},              // >0: slices per tempo-clock beat
  }},
};

}  // namespace fxp
