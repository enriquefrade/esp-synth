#pragma once

// Effects on the voice mix: low-pass filter, tremolo, slicer, phaser, delay, plus the
// vibrato LFO that the engine applies to voice pitch. No Arduino dependencies.
// Parameters and ranges: fx_params.h. Behaviour: docs/effects.md.

#include <stdint.h>

#include "fx_params.h"

namespace synth {

// Sine-like LFO on a 0..1 phase. Output in [-1, 1].
class Lfo {
public:
  void setRate(float hz, float sampleRate) { inc_ = hz / sampleRate; }
  float next();
  float phase() const { return phase_; }
  void reset() { phase_ = 0.0f; }

private:
  float phase_ = 0.0f;
  float inc_ = 0.0f;
};

class Effects {
public:
  static constexpr int kDelayMaxSamples = 24000;  // 1 s at 24 kHz

  explicit Effects(float sampleRate);

  void setEnabled(int fx, bool on);
  bool enabled(int fx) const { return on_[fx]; }
  void disableAll();

  // Clamps to the table's range (and rounds integer params). Safe to call while running.
  void setParam(int fx, int param, float value);
  float param(int fx, int param) const { return params_[fx][param]; }

  // Tempo clock for the slicer's `div` mode (0 = no clock).
  void setClockHz(float hz) { clockHz_ = hz; }

  // Per sample: pitch ratio for the voices (1.0 when vibrato is off). Advances the LFO.
  float vibratoRatio();

  // Per sample: processes the mix through filter, tremolo, slicer, phaser and delay.
  float process(float x);

  // Clears filter, phaser and delay state (no parameter changes).
  void clearState();

private:
  void updateFilterCoeffs();
  void updateRates();

  float sr_;
  bool on_[fxp::kNumEffects] = {};
  float params_[fxp::kNumEffects][fxp::kMaxParams] = {};
  float clockHz_ = 0.0f;

  // Filter: TPT state-variable filter (stable up to the cutoff limit).
  float a1_ = 0.0f, a2_ = 0.0f, a3_ = 0.0f;
  float ic1_ = 0.0f, ic2_ = 0.0f;

  Lfo tremoloLfo_, vibratoLfo_, phaserLfo_;

  // Slicer
  float slicePhase_ = 0.0f;
  float sliceGain_ = 1.0f;
  float sliceSmooth_ = 0.0f;

  // Phaser: 4 first-order all-pass stages.
  static constexpr int kPhaserStages = 4;
  float apX_[kPhaserStages] = {};
  float apY_[kPhaserStages] = {};
  float phaserLast_ = 0.0f;

  // Delay
  float delayBuf_[kDelayMaxSamples] = {};
  int delayPos_ = 0;
};

}  // namespace synth
