#pragma once

// Audio engine: up to 4 band-limited-free (naive) oscillators, mixed to mono int16.
// No Arduino dependencies, so it can be tested on the host.

#include <stddef.h>
#include <stdint.h>

#include "env_params.h"
#include "fx.h"

namespace synth {

constexpr int kVoices = 4;

enum class Wave : uint8_t { Saw = 0, Square, Triangle, Count };

enum class EnvStage : uint8_t { Idle = 0, Attack, Decay, Sustain, Release };

struct Voice {
  Wave wave = Wave::Saw;
  float hz = 0.0f;      // target frequency (where a glide is heading)
  float level = 0.5f;   // 0..1
  bool active = false;  // enabled: disabled oscillators never sound
  uint32_t phase = 0;   // 32-bit phase accumulator, wraps at 2^32
  uint32_t inc = 0;     // current phase increment per sample (follows the glide)

  // Glide (audio task only)
  float curInc = 0.0f;
  float targetInc = 0.0f;
  float glideMul = 1.0f;
  uint32_t glideLeft = 0;

  // Envelope (audio task only)
  EnvStage stage = EnvStage::Idle;
  float env = 0.0f;
  float envRate = 0.0f;  // change per sample in the current stage
  float gain = 1.0f;     // velocity / 127

  // Requests from the main loop, applied by the audio task at the next sample.
  volatile uint8_t gateReq = 0;   // 0 none, 1 on, 2 off, 3 kill
  volatile float gateGain = 1.0f;
  volatile uint8_t glideReq = 0;  // 0 none, 1 new glide, 2 retarget
  volatile float reqHz = 0.0f;
  volatile uint32_t reqSamples = 0;
};

class Engine {
public:
  explicit Engine(float sampleRate);

  void setWave(int v, Wave w);
  void setActive(int v, bool on);
  void setLevel(int v, float level);
  void setFrequency(int v, float hz);   // jump now (no glide); 0 Hz = silent

  // Glide to hz over `samples` (0 = jump). Applied by the audio task at the next sample.
  void glideTo(int v, float hz, uint32_t samples);
  // Change the target but keep the remaining glide time (detune or override changes).
  // Does nothing if the target is unchanged.
  void retarget(int v, float hz);
  float currentHz(int v) const;

  // Envelope gate. gain = velocity / 127. Applied at the next sample.
  void gateOn(int v, float gain);
  void gateOff(int v);
  void kill(int v);  // silence now (panic)
  EnvStage envStage(int v) const { return voices_[v].stage; }
  float envLevel(int v) const { return voices_[v].env; }

  // Envelope parameters (envp::kEnvParams): clamped. Times in ms, sustain 0..1.
  void setEnvParam(int param, float value);
  float envParam(int param) const { return envParams_[param]; }
  static const char* stageName(EnvStage s);

  // Hard sync: restart every oscillator at phase 0.
  // Called from an ISR; each write is a single 32-bit store.
  void resetPhases();

  const Voice& voice(int v) const { return voices_[v]; }

  // Effects on the mix (and the vibrato LFO). Parameters are set from the main loop.
  Effects& effects() { return fx_; }
  const Effects& effects() const { return fx_; }

  // Fills `frames` mono samples. Called from the audio task only.
  void render(int16_t* out, int frames);

  // Waveform value in [-1, 1] for a phase position u in [0, 1).
  static float waveShape(Wave w, float u);
  static float noteToHz(int midi);
  static void noteName(int midi, char* buf, size_t len);
  static const char* waveName(Wave w);

private:
  void applyRequests(Voice& voice);
  void startStage(Voice& voice, EnvStage stage);
  void stepEnvelope(Voice& voice);
  float incFor(float hz) const;

  float sr_;
  Voice voices_[kVoices];
  float envParams_[envp::kNumParams];
  Effects fx_;
};

}  // namespace synth
