#include "engine.h"

#include <math.h>
#include <stdio.h>

namespace synth {

namespace {
constexpr double kTwoPow32 = 4294967296.0;
constexpr float kMixScale = 0.5f;  // 4 voices at full level clip, which the clamp handles
}  // namespace

Engine::Engine(float sampleRate) : sr_(sampleRate), fx_(sampleRate) {
  for (int p = 0; p < envp::kNumParams; p++) envParams_[p] = envp::kEnvParams[p].def;
}

float Engine::incFor(float hz) const {
  if (hz < 0.0f) hz = 0.0f;
  if (hz > sr_ * 0.5f) hz = sr_ * 0.5f;
  return (float)((double)hz * kTwoPow32 / (double)sr_);
}

void Engine::setWave(int v, Wave w) {
  voices_[v].wave = w;
}

void Engine::setActive(int v, bool on) {
  voices_[v].active = on;
}

void Engine::setLevel(int v, float level) {
  if (level < 0.0f) level = 0.0f;
  if (level > 1.0f) level = 1.0f;
  voices_[v].level = level;
}

void Engine::setFrequency(int v, float hz) {
  Voice& voice = voices_[v];
  if (hz < 0.0f) hz = 0.0f;
  if (hz > sr_ * 0.5f) hz = sr_ * 0.5f;
  voice.hz = hz;
  voice.inc = (uint32_t)((double)hz * kTwoPow32 / (double)sr_);
  voice.curInc = voice.targetInc = (float)voice.inc;
  voice.glideLeft = 0;
  voice.reqHz = hz;
  voice.glideReq = 0;
}

void Engine::glideTo(int v, float hz, uint32_t samples) {
  Voice& voice = voices_[v];
  voice.hz = hz;
  voice.reqHz = hz;
  voice.reqSamples = samples;
  voice.glideReq = 1;
}

void Engine::retarget(int v, float hz) {
  Voice& voice = voices_[v];
  if (hz == voice.reqHz) return;
  voice.hz = hz;
  voice.reqHz = hz;
  if (voice.glideReq != 1) voice.glideReq = 2;  // never downgrade a pending new glide
}

float Engine::currentHz(int v) const {
  return (float)((double)voices_[v].curInc * (double)sr_ / kTwoPow32);
}

void Engine::gateOn(int v, float gain) {
  voices_[v].gateGain = gain;
  voices_[v].gateReq = 1;
}

void Engine::gateOff(int v) { voices_[v].gateReq = 2; }

void Engine::kill(int v) { voices_[v].gateReq = 3; }

void Engine::setEnvParam(int param, float value) {
  if (param < 0 || param >= envp::kNumParams) return;
  if (value != value) return;  // NaN
  const fxp::ParamDef& p = envp::kEnvParams[param];
  envParams_[param] = value < p.min ? p.min : (value > p.max ? p.max : value);
}

const char* Engine::stageName(EnvStage s) {
  switch (s) {
    case EnvStage::Idle:    return "idle";
    case EnvStage::Attack:  return "attack";
    case EnvStage::Decay:   return "decay";
    case EnvStage::Sustain: return "sustain";
    case EnvStage::Release: return "release";
  }
  return "?";
}

// Called by the audio task at the start of each sample.
void Engine::applyRequests(Voice& voice) {
  uint8_t g = voice.glideReq;
  if (g) {
    voice.glideReq = 0;
    float target = incFor(voice.reqHz);
    voice.targetInc = target;
    uint32_t samples = (g == 1) ? voice.reqSamples : voice.glideLeft;
    if (samples == 0 || voice.curInc <= 0.0f || target <= 0.0f) {
      voice.curInc = target;
      voice.glideLeft = 0;
    } else {
      // Exponential (pitch-linear) glide that lands on the target after `samples`.
      voice.glideMul = powf(target / voice.curInc, 1.0f / (float)samples);
      voice.glideLeft = samples;
    }
  }

  uint8_t gate = voice.gateReq;
  if (gate) {
    voice.gateReq = 0;
    if (gate == 1) {
      voice.gain = voice.gateGain;
      startStage(voice, EnvStage::Attack);
    } else if (gate == 2) {
      if (voice.stage != EnvStage::Idle) startStage(voice, EnvStage::Release);
    } else {
      voice.env = 0.0f;
      voice.stage = EnvStage::Idle;
    }
  }
}

// Linear segments. Each stage's rate is fixed when it starts.
void Engine::startStage(Voice& voice, EnvStage stage) {
  const float samplesPerMs = sr_ / 1000.0f;
  voice.stage = stage;
  switch (stage) {
    case EnvStage::Attack: {
      float n = envParams_[envp::kAttack] * samplesPerMs;
      if (n < 1.0f || voice.env >= 1.0f) {
        voice.env = 1.0f;
        startStage(voice, EnvStage::Decay);
      } else {
        voice.envRate = (1.0f - voice.env) / n;
      }
      break;
    }
    case EnvStage::Decay: {
      float sustain = envParams_[envp::kSustain];
      float n = envParams_[envp::kDecay] * samplesPerMs;
      if (n < 1.0f || voice.env <= sustain) {
        voice.env = voice.env < sustain ? voice.env : sustain;
        voice.stage = EnvStage::Sustain;
        voice.envRate = 0.0f;
      } else {
        voice.envRate = (voice.env - sustain) / n;
      }
      break;
    }
    case EnvStage::Release: {
      float n = envParams_[envp::kRelease] * samplesPerMs;
      if (n < 1.0f || voice.env <= 0.0f) {
        voice.env = 0.0f;
        voice.stage = EnvStage::Idle;
      } else {
        voice.envRate = voice.env / n;
      }
      break;
    }
    case EnvStage::Sustain:
    case EnvStage::Idle:
      voice.envRate = 0.0f;
      break;
  }
}

void Engine::stepEnvelope(Voice& voice) {
  switch (voice.stage) {
    case EnvStage::Attack:
      voice.env += voice.envRate;
      if (voice.env >= 1.0f) {
        voice.env = 1.0f;
        startStage(voice, EnvStage::Decay);
      }
      break;
    case EnvStage::Decay: {
      float sustain = envParams_[envp::kSustain];
      voice.env -= voice.envRate;
      if (voice.env <= sustain) {
        voice.env = sustain;
        voice.stage = EnvStage::Sustain;
      }
      break;
    }
    case EnvStage::Sustain:
      // Follow sustain changes made while the key is held.
      voice.env = envParams_[envp::kSustain];
      break;
    case EnvStage::Release:
      voice.env -= voice.envRate;
      if (voice.env <= 0.0f) {
        voice.env = 0.0f;
        voice.stage = EnvStage::Idle;
      }
      break;
    case EnvStage::Idle:
      break;
  }
}

void Engine::resetPhases() {
  for (int i = 0; i < kVoices; i++) {
    voices_[i].phase = 0;
  }
}

float Engine::waveShape(Wave w, float u) {
  switch (w) {
    case Wave::Saw:
      return 2.0f * u - 1.0f;
    case Wave::Square:
      return u < 0.5f ? 1.0f : -1.0f;
    case Wave::Triangle:
      return u < 0.5f ? (4.0f * u - 1.0f) : (3.0f - 4.0f * u);
    default:
      return 0.0f;
  }
}

void Engine::render(int16_t* out, int frames) {
  for (int n = 0; n < frames; n++) {
    // Vibrato bends every voice by the same ratio (1.0 when vibrato is off).
    const float ratio = fx_.vibratoRatio();
    float sum = 0.0f;
    for (int v = 0; v < kVoices; v++) {
      Voice& voice = voices_[v];
      applyRequests(voice);

      if (voice.glideLeft > 0) {
        voice.curInc *= voice.glideMul;
        if (--voice.glideLeft == 0) voice.curInc = voice.targetInc;
      }
      voice.inc = (uint32_t)voice.curInc;
      stepEnvelope(voice);

      const uint32_t inc = (ratio == 1.0f) ? voice.inc : (uint32_t)(voice.curInc * ratio);
      if (!voice.active || inc == 0 || voice.stage == EnvStage::Idle) {
        voice.phase += inc;
        continue;
      }
      // Top 24 bits of the phase give u in [0, 1).
      float u = (float)(voice.phase >> 8) * (1.0f / 16777216.0f);
      sum += waveShape(voice.wave, u) * voice.level * voice.env * voice.gain;
      voice.phase += inc;
    }
    float y = fx_.process(sum * kMixScale);
    if (y > 1.0f) y = 1.0f;
    if (y < -1.0f) y = -1.0f;
    out[n] = (int16_t)(y * 32767.0f);
  }
}

float Engine::noteToHz(int midi) {
  return 440.0f * powf(2.0f, (float)(midi - 69) / 12.0f);
}

void Engine::noteName(int midi, char* buf, size_t len) {
  static const char* kNames[12] = {"C", "C#", "D", "D#", "E", "F",
                                   "F#", "G", "G#", "A", "A#", "B"};
  int octave = midi / 12 - 1;
  snprintf(buf, len, "%s%d", kNames[midi % 12], octave);
}

const char* Engine::waveName(Wave w) {
  switch (w) {
    case Wave::Saw:      return "SAW";
    case Wave::Square:   return "SQR";
    case Wave::Triangle: return "TRI";
    default:             return "?";
  }
}

}  // namespace synth
