// Host tests for the effects DSP (firmware/synth/fx.cpp). No hardware needed.
// Build and run: firmware/test/host/run.sh

#include <stdint.h>
#include <stdio.h>

#include <cmath>
#include <memory>

#include "fx.h"

static int g_failures = 0;

#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      g_failures++;                                                    \
    }                                                                  \
  } while (0)

static const float kSr = 24000.0f;
static const double kPi = 3.14159265358979323846;

// Effects holds a 96 KB delay buffer, so it lives on the heap, not the stack.
static std::unique_ptr<synth::Effects> makeFx() {
  return std::unique_ptr<synth::Effects>(new synth::Effects(kSr));
}

// Deterministic white noise in [-0.5, 0.5) from a fixed-seed LCG (no rand()).
struct Lcg {
  uint32_t s;
  float next() {
    s = s * 1664525u + 1013904223u;
    return (float)(s >> 8) / 16777216.0f - 0.5f;
  }
};

static float sineSample(int n, float hz) {
  return (float)std::sin(2.0 * kPi * hz * n / kSr);
}

// Feeds a unit sine through fx; returns RMS(out) / RMS(in) over 0.5 s after a 0.2 s settle.
static double sineGain(synth::Effects &fx, float hz) {
  const int settle = 4800, measure = 12000;
  for (int n = 0; n < settle; n++) fx.process(sineSample(n, hz));
  double sumIn = 0.0, sumOut = 0.0;
  for (int n = settle; n < settle + measure; n++) {
    float x = sineSample(n, hz);
    float y = fx.process(x);
    sumIn += (double)x * x;
    sumOut += (double)y * y;
  }
  return std::sqrt(sumOut / sumIn);
}

// Counts upward crossings of `thresh` in the output for a constant input.
static int countRisingCrossings(synth::Effects &fx, float input, int samples, float thresh) {
  int count = 0;
  float prev = fx.process(input);  // prime without counting the first sample
  for (int n = 1; n < samples; n++) {
    float y = fx.process(input);
    if (prev <= thresh && y > thresh) count++;
    prev = y;
  }
  return count;
}

// Every effect starts off, and every parameter starts at its table default.
static void testDefaults() {
  auto fx = makeFx();
  for (int f = 0; f < fxp::kNumEffects; f++) {
    CHECK(!fx->enabled(f));
    for (int p = 0; p < fxp::kEffects[f].numParams; p++) {
      CHECK(fx->param(f, p) == fxp::kEffects[f].params[p].def);
    }
  }
}

// With every effect off, process() is an exact pass-through and vibratoRatio() is exactly 1.
static void testBypassExact() {
  auto fx = makeFx();
  for (int n = 0; n < 2400; n++) {
    float x = sineSample(n, 440.0f);
    CHECK(fx->process(x) == x);
  }
  CHECK(fx->vibratoRatio() == 1.0f);
}

// setParam clamps to the table range, rounds integer params, and ignores invalid indices.
static void testSetParamClampRoundIgnore() {
  auto fx = makeFx();
  fx->setParam(fxp::kFilter, 0, 50000.0f);
  CHECK(fx->param(fxp::kFilter, 0) == 10000.0f);
  fx->setParam(fxp::kFilter, 0, -5.0f);
  CHECK(fx->param(fxp::kFilter, 0) == 20.0f);
  fx->setParam(fxp::kTremolo, 1, 2.0f);
  CHECK(fx->param(fxp::kTremolo, 1) == 1.0f);
  fx->setParam(fxp::kSlicer, 3, 2.6f);  // integer param: rounds to 3
  CHECK(fx->param(fxp::kSlicer, 3) == 3.0f);
  fx->setParam(fxp::kSlicer, 3, 40.0f);  // integer param: clamps to 16
  CHECK(fx->param(fxp::kSlicer, 3) == 16.0f);

  // Invalid fx and param indices are no-ops (and must not crash).
  fx->setParam(-1, 0, 1.0f);
  fx->setParam(fxp::kNumEffects, 0, 1.0f);
  fx->setParam(fxp::kFilter, -1, 1.0f);
  fx->setParam(fxp::kFilter, 2, 1.0f);  // filter has 2 params
  fx->setEnabled(-1, true);
  fx->setEnabled(fxp::kNumEffects, true);
  CHECK(fx->param(fxp::kFilter, 0) == 20.0f);
  CHECK(fx->param(fxp::kFilter, 1) == fxp::kEffects[fxp::kFilter].params[1].def);
  for (int f = 0; f < fxp::kNumEffects; f++) CHECK(!fx->enabled(f));
}

static std::unique_ptr<synth::Effects> makeLowPass(float cutoff, float res) {
  auto fx = makeFx();
  fx->setParam(fxp::kFilter, 0, cutoff);
  fx->setParam(fxp::kFilter, 1, res);
  fx->setEnabled(fxp::kFilter, true);
  return fx;
}

// A 200 Hz low-pass passes a 100 Hz sine (gain > 0.8) and strongly attenuates 4 kHz (gain < 0.05).
static void testFilterLowPass() {
  auto low = makeLowPass(200.0f, 0.0f);
  CHECK(sineGain(*low, 100.0f) > 0.8);
  auto high = makeLowPass(200.0f, 0.0f);
  CHECK(sineGain(*high, 4000.0f) < 0.05);
}

// Max cutoff with max resonance stays finite and bounded on white noise (no blow-up).
static void testFilterMaxResonanceBounded() {
  auto fx = makeLowPass(10000.0f, 0.95f);
  Lcg rng{12345u};
  bool finite = true;
  float peak = 0.0f;
  for (int n = 0; n < 24000; n++) {
    float y = fx->process(rng.next());
    if (!std::isfinite(y)) finite = false;
    peak = std::fmax(peak, std::fabs(y));
  }
  CHECK(finite);
  CHECK(peak < 20.0f);
}

// Full-depth tremolo on a constant 0.5 dips to about 0 and peaks at about 0.5.
static void testTremoloFullDepth() {
  auto fx = makeFx();
  fx->setParam(fxp::kTremolo, 0, 4.0f);
  fx->setParam(fxp::kTremolo, 1, 1.0f);
  fx->setEnabled(fxp::kTremolo, true);
  float mn = 1e9f, mx = -1e9f;
  for (int n = 0; n < 24000; n++) {
    float y = fx->process(0.5f);
    mn = std::fmin(mn, y);
    mx = std::fmax(mx, y);
  }
  CHECK(mn < 0.02f);
  CHECK(mx > 0.48f);
}

// Zero-depth tremolo leaves a constant input at its level for the whole run.
static void testTremoloZeroDepthConstant() {
  auto fx = makeFx();
  fx->setParam(fxp::kTremolo, 0, 4.0f);
  fx->setParam(fxp::kTremolo, 1, 0.0f);
  fx->setEnabled(fxp::kTremolo, true);
  bool constant = true;
  for (int n = 0; n < 24000; n++) {
    if (std::fabs(fx->process(0.5f) - 0.5f) > 1e-6f) constant = false;
  }
  CHECK(constant);
}

// Vibrato's pitch ratio swings between 2^(-depth/1200) and 2^(+depth/1200) at 100 cents.
static void testVibratoSwingMatchesDepth() {
  auto fx = makeFx();
  fx->setParam(fxp::kVibrato, 0, 2.0f);
  fx->setParam(fxp::kVibrato, 1, 100.0f);
  fx->setEnabled(fxp::kVibrato, true);
  float mn = 1e9f, mx = -1e9f;
  for (int n = 0; n < 24000; n++) {
    float r = fx->vibratoRatio();
    mn = std::fmin(mn, r);
    mx = std::fmax(mx, r);
  }
  double lo = std::pow(2.0, -100.0 / 1200.0);
  double hi = std::pow(2.0, 100.0 / 1200.0);
  CHECK(std::fabs((double)mn - lo) < 0.01 * lo);
  CHECK(std::fabs((double)mx - hi) < 0.01 * hi);
}

// A 100 ms delay with no feedback repeats an impulse once, at sample 2400 (+-1), and nowhere else.
static void testDelayEchoTiming() {
  auto fx = makeFx();
  fx->setParam(fxp::kDelay, 0, 100.0f);
  fx->setParam(fxp::kDelay, 1, 0.0f);
  fx->setParam(fxp::kDelay, 2, 1.0f);
  fx->setEnabled(fxp::kDelay, true);
  const int N = 5000;
  static float out[N];
  for (int n = 0; n < N; n++) out[n] = fx->process(n == 0 ? 1.0f : 0.0f);

  CHECK(std::fabs(out[0] - 1.0f) < 1e-6f);
  int first = -1;
  for (int n = 1; n < N; n++) {
    if (std::fabs(out[n]) > 1e-6f) {
      first = n;
      break;
    }
  }
  CHECK(first >= 2399 && first <= 2401);
  if (first >= 0) {
    CHECK(std::fabs(out[first] - 1.0f) < 1e-6f);
    for (int n = 1; n < N; n++) {
      if (n < first - 1 || n > first + 1) CHECK(std::fabs(out[n]) < 1e-6f);
    }
  }
}

// With feedback 0.5 the second echo at sample 4800 is half the first (0.5 +-0.01).
static void testDelayFeedbackEcho() {
  auto fx = makeFx();
  fx->setParam(fxp::kDelay, 0, 100.0f);
  fx->setParam(fxp::kDelay, 1, 0.5f);
  fx->setParam(fxp::kDelay, 2, 1.0f);
  fx->setEnabled(fxp::kDelay, true);
  const int N = 5000;
  static float out[N];
  for (int n = 0; n < N; n++) out[n] = fx->process(n == 0 ? 1.0f : 0.0f);
  CHECK(std::fabs(out[2400] - 1.0f) < 0.01f);
  CHECK(std::fabs(out[4800] - 0.5f) < 0.01f);
}

// Turning the delay off and on again clears the buffer, so an old impulse does not echo back.
static void testDelayToggleClearsBuffer() {
  auto fx = makeFx();
  fx->setParam(fxp::kDelay, 0, 100.0f);
  fx->setParam(fxp::kDelay, 1, 0.0f);
  fx->setParam(fxp::kDelay, 2, 1.0f);
  fx->setEnabled(fxp::kDelay, true);
  fx->process(1.0f);  // impulse goes into the buffer
  for (int n = 0; n < 1000; n++) fx->process(0.0f);  // echo not due yet
  fx->setEnabled(fxp::kDelay, false);
  fx->setEnabled(fxp::kDelay, true);
  float peak = 0.0f;
  for (int n = 0; n < 5000; n++) peak = std::fmax(peak, std::fabs(fx->process(0.0f)));
  CHECK(peak < 1e-6f);
}

// At 4 slices/s with duty 0.5 and depth 1, a constant input is open half the time and fully muted when closed.
static void testSlicerGate50() {
  auto fx = makeFx();
  fx->setParam(fxp::kSlicer, 0, 4.0f);
  fx->setParam(fxp::kSlicer, 1, 0.5f);
  fx->setParam(fxp::kSlicer, 2, 1.0f);
  fx->setEnabled(fxp::kSlicer, true);
  int open = 0;
  float mn = 1e9f;
  for (int n = 0; n < 24000; n++) {
    float y = fx->process(1.0f);
    if (y > 0.5f) open++;
    mn = std::fmin(mn, y);
  }
  double frac = open / 24000.0;
  CHECK(frac > 0.4 && frac < 0.6);
  CHECK(mn < 0.01f);
}

// With div 2 and a 2 Hz clock the gating rate is 4 Hz, so 2 s gives about 8 openings.
static void testSlicerClockDivSetsRate() {
  auto fx = makeFx();
  fx->setParam(fxp::kSlicer, 3, 2.0f);
  fx->setClockHz(2.0f);
  fx->setEnabled(fxp::kSlicer, true);
  int c = countRisingCrossings(*fx, 1.0f, 48000, 0.5f);
  CHECK(c >= 7 && c <= 9);
}

// With div 2 and no clock (0 Hz) the slicer falls back to `rate`: 6 Hz gives about 12 openings in 2 s.
static void testSlicerDivFallsBackToRate() {
  auto fx = makeFx();
  fx->setParam(fxp::kSlicer, 0, 6.0f);
  fx->setParam(fxp::kSlicer, 3, 2.0f);
  fx->setClockHz(0.0f);
  fx->setEnabled(fxp::kSlicer, true);
  int c = countRisingCrossings(*fx, 1.0f, 48000, 0.5f);
  CHECK(c >= 11 && c <= 13);
}

// Phaser on defaults with white noise stays finite and bounded (feedback loop does not run away).
static void testPhaserNoiseBounded() {
  auto fx = makeFx();
  fx->setEnabled(fxp::kPhaser, true);
  Lcg rng{777u};
  bool finite = true;
  float peak = 0.0f;
  for (int n = 0; n < 48000; n++) {
    float y = fx->process(rng.next());
    if (!std::isfinite(y)) finite = false;
    peak = std::fmax(peak, std::fabs(y));
  }
  CHECK(finite);
  CHECK(peak < 5.0f);
}

// Phaser with depth 0 and feedback 0 (all-pass with unit DC gain) settles a constant input to a finite value.
static void testPhaserZeroDepthSettles() {
  auto fx = makeFx();
  fx->setParam(fxp::kPhaser, 1, 0.0f);
  fx->setParam(fxp::kPhaser, 2, 0.0f);
  fx->setEnabled(fxp::kPhaser, true);
  float mn = 1e9f, mx = -1e9f;
  for (int n = 0; n < 24000; n++) {
    float y = fx->process(0.3f);
    CHECK(std::isfinite(y));
    if (n >= 21600) {  // last 0.1 s
      mn = std::fmin(mn, y);
      mx = std::fmax(mx, y);
    }
  }
  CHECK(std::isfinite(mn) && std::isfinite(mx));
  CHECK(mx - mn < 1e-3f);
  CHECK(std::fabs(mx) < 1.0f);
}

// The standalone LFO at 1 Hz over 1 s at 24 kHz reaches +1 and -1 (within 0.01).
static void testLfoRange() {
  synth::Lfo lfo;
  lfo.setRate(1.0f, kSr);
  float mn = 1e9f, mx = -1e9f;
  for (int n = 0; n < 24000; n++) {
    float v = lfo.next();
    mn = std::fmin(mn, v);
    mx = std::fmax(mx, v);
  }
  CHECK(std::fabs(mn + 1.0f) < 0.01f);
  CHECK(std::fabs(mx - 1.0f) < 0.01f);
}

int main() {
  testDefaults();
  testBypassExact();
  testSetParamClampRoundIgnore();
  testFilterLowPass();
  testFilterMaxResonanceBounded();
  testTremoloFullDepth();
  testTremoloZeroDepthConstant();
  testVibratoSwingMatchesDepth();
  testDelayEchoTiming();
  testDelayFeedbackEcho();
  testDelayToggleClearsBuffer();
  testSlicerGate50();
  testSlicerClockDivSetsRate();
  testSlicerDivFallsBackToRate();
  testPhaserNoiseBounded();
  testPhaserZeroDepthSettles();
  testLfoRange();

  if (g_failures) {
    fprintf(stderr, "%d fx check(s) failed\n", g_failures);
    return 1;
  }
  printf("all fx tests passed\n");
  return 0;
}
