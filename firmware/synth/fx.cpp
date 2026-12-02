#include "fx.h"

#include <math.h>
#include <string.h>

namespace synth {

namespace {

constexpr float kPi = 3.14159265358979f;

// sin(2*pi*p) for p in [0, 1). Parabola with one correction step; max error about 0.001,
// plenty for an LFO and much cheaper than sinf on the ESP32-S3.
float fastSin01(float p) {
  float y = (p < 0.5f) ? 16.0f * p * (0.5f - p) : -16.0f * (p - 0.5f) * (1.0f - p);
  return 0.225f * (y * fabsf(y) - y) + y;
}

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

}  // namespace

float Lfo::next() {
  float v = fastSin01(phase_);
  phase_ += inc_;
  if (phase_ >= 1.0f) phase_ -= 1.0f;
  return v;
}

Effects::Effects(float sampleRate) : sr_(sampleRate) {
  for (int fx = 0; fx < fxp::kNumEffects; fx++) {
    for (int p = 0; p < fxp::kEffects[fx].numParams; p++) {
      params_[fx][p] = fxp::kEffects[fx].params[p].def;
    }
  }
  // Slicer gain smoothing: about 2 ms, so gating does not click.
  sliceSmooth_ = 1.0f - expf(-1.0f / (0.002f * sr_));
  updateFilterCoeffs();
  updateRates();
}

void Effects::setEnabled(int fx, bool on) {
  if (fx < 0 || fx >= fxp::kNumEffects) return;
  if (on && !on_[fx]) {
    // Start from a clean state so stale echoes or filter energy do not pop in.
    if (fx == fxp::kFilter) ic1_ = ic2_ = 0.0f;
    if (fx == fxp::kPhaser) {
      memset(apX_, 0, sizeof(apX_));
      memset(apY_, 0, sizeof(apY_));
      phaserLast_ = 0.0f;
    }
    if (fx == fxp::kDelay) memset(delayBuf_, 0, sizeof(delayBuf_));
    if (fx == fxp::kSlicer) {
      slicePhase_ = 0.0f;
      sliceGain_ = 1.0f;
    }
    // LFOs start at phase 0 when switched on, so their timing is predictable.
    if (fx == fxp::kTremolo) tremoloLfo_.reset();
    if (fx == fxp::kVibrato) vibratoLfo_.reset();
    if (fx == fxp::kPhaser) phaserLfo_.reset();
  }
  on_[fx] = on;
}

void Effects::disableAll() {
  for (int fx = 0; fx < fxp::kNumEffects; fx++) on_[fx] = false;
}

void Effects::setParam(int fx, int param, float value) {
  if (fx < 0 || fx >= fxp::kNumEffects) return;
  const fxp::EffectDef &def = fxp::kEffects[fx];
  if (param < 0 || param >= def.numParams) return;
  const fxp::ParamDef &p = def.params[param];
  if (value != value) return;  // NaN: keep the current value
  float v = clampf(value, p.min, p.max);
  if (p.integer) v = roundf(v);
  params_[fx][param] = v;
  if (fx == fxp::kFilter) updateFilterCoeffs();
  updateRates();
}

void Effects::updateFilterCoeffs() {
  // Keep the cutoff below Nyquist: tan() blows up at sr/2.
  float fc = clampf(params_[fxp::kFilter][0], 20.0f, 0.45f * sr_);
  float res = params_[fxp::kFilter][1];
  float g = tanf(kPi * fc / sr_);
  float k = 2.0f - 2.0f * res;  // damping: 2 (no resonance) down to 0.1
  a1_ = 1.0f / (1.0f + g * (g + k));
  a2_ = g * a1_;
  a3_ = g * a2_;
}

void Effects::updateRates() {
  tremoloLfo_.setRate(params_[fxp::kTremolo][0], sr_);
  vibratoLfo_.setRate(params_[fxp::kVibrato][0], sr_);
  phaserLfo_.setRate(params_[fxp::kPhaser][0], sr_);
}

float Effects::vibratoRatio() {
  if (!on_[fxp::kVibrato]) return 1.0f;
  float cents = params_[fxp::kVibrato][1] * vibratoLfo_.next();
  return exp2f(cents / 1200.0f);
}

float Effects::process(float x) {
  float y = x;

  if (on_[fxp::kFilter]) {
    float v3 = y - ic2_;
    float v1 = a1_ * ic1_ + a2_ * v3;
    float v2 = ic2_ + a2_ * ic1_ + a3_ * v3;
    ic1_ = 2.0f * v1 - ic1_;
    ic2_ = 2.0f * v2 - ic2_;
    y = v2;  // low-pass output
  }

  if (on_[fxp::kTremolo]) {
    float depth = params_[fxp::kTremolo][1];
    y *= 1.0f - depth * 0.5f * (1.0f - tremoloLfo_.next());
  }

  if (on_[fxp::kSlicer]) {
    float rate = params_[fxp::kSlicer][0];
    float div = params_[fxp::kSlicer][3];
    if (div > 0.0f && clockHz_ > 0.0f) rate = clockHz_ * div;
    slicePhase_ += rate / sr_;
    if (slicePhase_ >= 1.0f) slicePhase_ -= floorf(slicePhase_);
    float target = slicePhase_ < params_[fxp::kSlicer][1] ? 1.0f : 1.0f - params_[fxp::kSlicer][2];
    sliceGain_ += (target - sliceGain_) * sliceSmooth_;
    y *= sliceGain_;
  }

  if (on_[fxp::kPhaser]) {
    float depth = params_[fxp::kPhaser][1];
    float fb = params_[fxp::kPhaser][2];
    float a = clampf(0.6f + 0.35f * depth * phaserLfo_.next(), -0.95f, 0.95f);
    float in = y + fb * phaserLast_;
    for (int s = 0; s < kPhaserStages; s++) {
      float out = -a * in + apX_[s] + a * apY_[s];  // first-order all-pass
      apX_[s] = in;
      apY_[s] = out;
      in = out;
    }
    phaserLast_ = in;
    y = 0.5f * (y + in);  // dry + phase-shifted = moving notches
  }

  if (on_[fxp::kDelay]) {
    int delay = (int)(params_[fxp::kDelay][0] * sr_ / 1000.0f);
    if (delay < 1) delay = 1;
    if (delay > kDelayMaxSamples - 1) delay = kDelayMaxSamples - 1;
    int readPos = delayPos_ - delay;
    if (readPos < 0) readPos += kDelayMaxSamples;
    float echo = delayBuf_[readPos];
    delayBuf_[delayPos_] = y + params_[fxp::kDelay][1] * echo;
    delayPos_ = (delayPos_ + 1) % kDelayMaxSamples;
    y += params_[fxp::kDelay][2] * echo;
  }

  return y;
}

void Effects::clearState() {
  ic1_ = ic2_ = 0.0f;
  memset(apX_, 0, sizeof(apX_));
  memset(apY_, 0, sizeof(apY_));
  phaserLast_ = 0.0f;
  memset(delayBuf_, 0, sizeof(delayBuf_));
  slicePhase_ = 0.0f;
  sliceGain_ = 1.0f;
}

}  // namespace synth
