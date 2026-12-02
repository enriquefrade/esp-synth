#pragma once

// Serial command parser. No Arduino dependencies, so it can be tested on the host.
// Commands are one per line. Voices are numbered 1-4 in the protocol.

namespace cmd {

enum class Type {
  None,
  Help,
  Status,
  On,       // on <v>
  Off,      // off <v>
  Wave,     // wave <v> saw|square|tri
  Freq,     // freq <v> <hz>        (override pot)
  Note,     // note <v> <midi>      (override pot)
  Level,    // level <v> <0..1>     (override pot)
  Detune,   // detune <v> <cents>   (override pot)
  Select,   // sel <v>
  Sync,     // sync phase|tempo
  Free,     // free <v>             (clear overrides, pots control again)
  Pots,     // pots                 raw 12-bit pot readings
  Audio,    // audio                codec write stats
  Codec,    // codec                ES8311 register dump + PA pin
  FxStatus,  // fx                   status line per effect
  FxEnable,  // fx <effect> on|off, or fx off (all effects)
  FxParam,   // fx <effect> <param> <value>
  NoteOn,    // noteon <note> [velocity]   (note 0-127, velocity 1-127, default 100)
  NoteOff,   // noteoff <note>
  Panic,     // panic                all notes off immediately, held keys cleared
  Mode,      // mode unison|poly     (flag = true for poly)
  EnvStatus, // env                  show the envelope
  EnvParam,  // env <param> <value>  (envParam, value)
  Glide,     // glide <v> <ms>       glide time of oscillator 1-4 (voice, value)
  Invalid,
};

struct Command {
  Type type = Type::None;
  int voice = -1;        // 0-based, -1 if not used
  int wave = -1;         // 0 saw, 1 square, 2 triangle
  float value = 0.0f;    // level/freq/etc.; fx: parameter value (FxParam); env/glide value
  bool flag = false;     // sync: tempo; mode: poly; fx: true = on, false = off
  int fx = -1;           // fx: effect index into fxp::kEffects; -1 = all effects (fx off)
  int fxParam = -1;      // fx: parameter index within that effect
  int note = -1;         // NoteOn/NoteOff: MIDI note 0-127
  int velocity = 100;    // NoteOn: velocity 1-127 (100 = default, same as envp::kVelocityDefault)
  int envParam = -1;     // EnvParam: index into envp::kEnvParams
};

// Parses one line. Returns Type::None for an empty line.
// On a bad command, returns Type::Invalid and writes a reason to `error` (if non-null).
Command parse(const char* line, const char** error = nullptr);

}  // namespace cmd
