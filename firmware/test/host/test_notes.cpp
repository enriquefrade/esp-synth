// Host tests for note routing (firmware/synth/notes.cpp) and the engine's glide and
// envelope behaviour that the note routing relies on. No hardware needed.
// Build and run: firmware/test/host/run.sh

#include <math.h>
#include <stdio.h>

#include <memory>

#include "engine.h"
#include "env_params.h"
#include "logic.h"
#include "notes.h"

static int g_failures = 0;

#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      g_failures++;                                                    \
    }                                                                  \
  } while (0)

// Engine holds a 96 KB delay buffer, so it lives on the heap, not the stack.
static std::unique_ptr<synth::Engine> makeEngine() {
  return std::unique_ptr<synth::Engine>(new synth::Engine(24000.0f));
}

// Renders `frames` samples in small chunks and discards them.
static void run(synth::Engine& e, int frames) {
  int16_t buf[256];
  while (frames > 0) {
    int k = frames < 256 ? frames : 256;
    e.render(buf, k);
    frames -= k;
  }
}

// ---- NoteStack --------------------------------------------------------------

static void testStackPressRelease() {
  notes::NoteStack s;
  CHECK(s.empty());
  CHECK(s.top() == -1);
  CHECK(s.topVelocity() == 0);

  s.press(60, 100);
  CHECK(!s.empty());
  CHECK(s.size() == 1);
  CHECK(s.top() == 60);
  s.press(64, 90);
  CHECK(s.size() == 2);
  CHECK(s.top() == 64);

  // Last-note priority: releasing the top falls back to the previous key.
  CHECK(s.release(64) == true);
  CHECK(s.top() == 60);
  CHECK(s.size() == 1);
  CHECK(s.release(60) == true);
  CHECK(s.empty());
  CHECK(s.top() == -1);
}

static void testStackLastNotePriority() {
  notes::NoteStack s;
  s.press(60, 100);
  s.press(64, 100);
  CHECK(s.top() == 64);
  // Releasing a key that is not on top keeps the top.
  CHECK(s.release(60) == true);
  CHECK(s.top() == 64);
  CHECK(s.size() == 1);
}

static void testStackRepress() {
  notes::NoteStack s;
  s.press(60, 100);
  s.press(64, 100);
  s.press(67, 100);
  s.press(60, 50);  // already held: moves to the top, no duplicate
  CHECK(s.size() == 3);
  CHECK(s.top() == 60);
  CHECK(s.topVelocity() == 50);
  // The order below the top is now 64, 67: releasing 60 exposes 67.
  CHECK(s.release(60) == true);
  CHECK(s.top() == 67);
  CHECK(s.release(67) == true);
  CHECK(s.top() == 64);
}

static void testStackReleaseNotHeld() {
  notes::NoteStack s;
  CHECK(s.release(60) == false);  // empty stack
  s.press(60, 100);
  CHECK(s.release(61) == false);
  CHECK(s.size() == 1);
  CHECK(s.top() == 60);
  CHECK(s.release(60) == true);
  CHECK(s.release(60) == false);  // already released
}

static void testStackOverflow() {
  notes::NoteStack s;
  const int n = notes::NoteStack::kMax + 1;  // 17 distinct keys
  for (int i = 0; i < n; i++) s.press(i, 100);
  CHECK(s.size() == notes::NoteStack::kMax);
  CHECK(s.top() == n - 1);  // newest is kept
  CHECK(s.release(0) == false);  // oldest was dropped
  CHECK(s.release(1) == true);   // the second oldest survived
  CHECK(s.size() == notes::NoteStack::kMax - 1);
}

static void testStackTopVelocity() {
  notes::NoteStack s;
  s.press(60, 90);
  CHECK(s.topVelocity() == 90);
  s.press(64, 33);
  CHECK(s.topVelocity() == 33);
  s.release(64);
  CHECK(s.topVelocity() == 90);  // velocity of the new top
}

// ---- PolyAllocator ----------------------------------------------------------

static const bool kAllEnabled[notes::kVoices] = {true, true, true, true};
static const bool kAllIdle[notes::kVoices] = {true, true, true, true};
static const bool kNoneIdle[notes::kVoices] = {false, false, false, false};

static void testPolyFourDistinctVoices() {
  notes::PolyAllocator p;
  bool used[notes::kVoices] = {};
  for (int i = 0; i < 4; i++) {
    int v = p.noteOn(60 + i, kAllEnabled, kAllIdle);
    CHECK(v >= 0 && v < notes::kVoices);
    if (v < 0 || v >= notes::kVoices) continue;
    CHECK(!used[v]);
    used[v] = true;
    CHECK(p.noteOf(v) == 60 + i);
  }
  for (int v = 0; v < notes::kVoices; v++) CHECK(used[v]);
}

static void testPolyRepressSameVoice() {
  notes::PolyAllocator p;
  int v = p.noteOn(60, kAllEnabled, kAllIdle);
  CHECK(v >= 0);
  p.noteOn(64, kAllEnabled, kAllIdle);
  CHECK(p.noteOn(60, kAllEnabled, kAllIdle) == v);
  CHECK(p.noteOf(v) == 60);
}

static void testPolyStealOldest() {
  notes::PolyAllocator p;
  int first = p.noteOn(60, kAllEnabled, kAllIdle);
  p.noteOn(61, kAllEnabled, kAllIdle);
  p.noteOn(62, kAllEnabled, kAllIdle);
  p.noteOn(63, kAllEnabled, kAllIdle);
  // All four held: the fifth note steals the voice of the oldest held note (60).
  int v = p.noteOn(64, kAllEnabled, kNoneIdle);
  CHECK(v == first);
  CHECK(p.noteOf(v) == 64);
  // 60 is no longer held anywhere.
  CHECK(p.noteOff(60) == -1);
}

static void testPolyDisabledNeverChosen() {
  const bool enabled[notes::kVoices] = {false, true, false, true};
  notes::PolyAllocator p;
  for (int i = 0; i < 8; i++) {
    int v = p.noteOn(60 + i, enabled, kAllIdle);
    CHECK(v == 1 || v == 3);
  }
  // Only two voices exist here, so the held notes are stolen between them.
  CHECK(p.noteOf(0) == -1);
  CHECK(p.noteOf(2) == -1);
}

static void testPolyNoneEnabled() {
  const bool none[notes::kVoices] = {false, false, false, false};
  notes::PolyAllocator p;
  CHECK(p.noteOn(60, none, kAllIdle) == -1);
  CHECK(p.noteOf(0) == -1);
}

static void testPolyNoteOff() {
  notes::PolyAllocator p;
  int v = p.noteOn(60, kAllEnabled, kAllIdle);
  CHECK(p.noteOf(v) == 60);
  CHECK(p.noteOff(60) == v);
  CHECK(p.noteOf(v) == -1);
  CHECK(p.noteOff(60) == -1);  // already released
  CHECK(p.noteOff(72) == -1);  // never held
}

static void testPolyIdleBeatsReleasing() {
  notes::PolyAllocator p;
  // Voice 0 gets 60, voice 1 gets 61; then 60 is released so voice 0 is releasing.
  CHECK(p.noteOn(60, kAllEnabled, kAllIdle) == 0);
  CHECK(p.noteOn(61, kAllEnabled, kAllIdle) == 1);
  CHECK(p.noteOff(60) == 0);

  // Voice 0 is still sounding its release (not idle); voices 2 and 3 are silent.
  const bool idle[notes::kVoices] = {false, false, true, true};
  int v = p.noteOn(62, kAllEnabled, idle);
  CHECK(v == 2 || v == 3);
  CHECK(v != 0);
}

static void testPolyReleasingLongestAgoWins() {
  notes::PolyAllocator p;
  CHECK(p.noteOn(60, kAllEnabled, kAllIdle) == 0);
  CHECK(p.noteOn(61, kAllEnabled, kAllIdle) == 1);
  CHECK(p.noteOn(62, kAllEnabled, kAllIdle) == 2);
  CHECK(p.noteOn(63, kAllEnabled, kAllIdle) == 3);
  // Release order: 62 (voice 2) first, then 60 (voice 0), then 63 (voice 3).
  CHECK(p.noteOff(62) == 2);
  CHECK(p.noteOff(60) == 0);
  CHECK(p.noteOff(63) == 3);
  // Voice 1 is still held. Nothing is idle, so the longest-released voice (2) wins.
  CHECK(p.noteOn(64, kAllEnabled, kNoneIdle) == 2);
  CHECK(p.noteOn(65, kAllEnabled, kNoneIdle) == 0);
  CHECK(p.noteOn(66, kAllEnabled, kNoneIdle) == 3);
}

// ---- Engine glide -----------------------------------------------------------

static void testEngineGlide() {
  auto e = makeEngine();
  e->setWave(0, synth::Wave::Saw);
  e->setActive(0, true);
  e->setEnvParam(envp::kAttack, 0);
  e->gateOn(0, 1.0f);

  // Jump (0 samples) to 440 Hz.
  e->glideTo(0, 440.0f, 0);
  run(*e, 10);
  CHECK(fabsf(e->currentHz(0) - 440.0f) < 0.5f);

  // Glide to 880 Hz over 2400 samples (100 ms at 24 kHz). Exponential: geometric midpoint.
  e->glideTo(0, 880.0f, 2400);
  run(*e, 1200);
  CHECK(fabsf(e->currentHz(0) - 622.25f) < 0.01f * 622.25f);
  run(*e, 1200);
  CHECK(fabsf(e->currentHz(0) - 880.0f) < 0.5f);
  run(*e, 500);  // stays on target afterwards
  CHECK(fabsf(e->currentHz(0) - 880.0f) < 0.5f);
}

static void testEngineRetarget() {
  auto e = makeEngine();
  e->setWave(0, synth::Wave::Saw);
  e->setActive(0, true);
  e->setEnvParam(envp::kAttack, 0);
  e->gateOn(0, 1.0f);
  e->glideTo(0, 440.0f, 0);
  run(*e, 10);

  // Start a 2400-sample glide to 880 Hz, then change the target to 440 Hz halfway.
  e->glideTo(0, 880.0f, 2400);
  run(*e, 1200);
  e->retarget(0, 440.0f);
  // The remaining time is kept: the glide still ends at the original end sample.
  // Geometric midpoint of 622.25 -> 440 after 600 samples is 523.25.
  run(*e, 600);
  CHECK(fabsf(e->currentHz(0) - 523.25f) < 0.01f * 523.25f);
  run(*e, 600);
  CHECK(fabsf(e->currentHz(0) - 440.0f) < 0.01f * 440.0f);
}

// ---- Engine envelope and velocity ------------------------------------------

static void testEngineEnvelope() {
  auto e = makeEngine();
  e->setWave(0, synth::Wave::Saw);
  e->setLevel(0, 1.0f);
  e->setActive(0, true);
  e->setFrequency(0, 220.0f);
  e->setEnvParam(envp::kAttack, 100.0f);
  e->setEnvParam(envp::kDecay, 100.0f);
  e->setEnvParam(envp::kSustain, 0.5f);
  e->setEnvParam(envp::kRelease, 100.0f);

  e->gateOn(0, 1.0f);
  run(*e, 1200);  // 50 ms
  CHECK(fabsf(e->envLevel(0) - 0.5f) < 0.02f);
  CHECK(e->envStage(0) == synth::EnvStage::Attack);
  run(*e, 1200);  // 100 ms
  CHECK(fabsf(e->envLevel(0) - 1.0f) < 0.02f);
  run(*e, 1200);  // 150 ms
  CHECK(fabsf(e->envLevel(0) - 0.75f) < 0.02f);
  CHECK(e->envStage(0) == synth::EnvStage::Decay);
  run(*e, 2400);  // 250 ms
  CHECK(fabsf(e->envLevel(0) - 0.5f) < 0.02f);
  CHECK(e->envStage(0) == synth::EnvStage::Sustain);

  e->gateOff(0);
  run(*e, 1200);  // +50 ms
  CHECK(fabsf(e->envLevel(0) - 0.25f) < 0.02f);
  CHECK(e->envStage(0) == synth::EnvStage::Release);
  run(*e, 1320);  // +110 ms
  CHECK(e->envStage(0) == synth::EnvStage::Idle);
  CHECK(e->envLevel(0) == 0.0f);
}

static void testEngineInstantAttack() {
  auto e = makeEngine();
  e->setEnvParam(envp::kAttack, 0);
  e->setFrequency(0, 220.0f);
  e->setActive(0, true);
  e->gateOn(0, 1.0f);
  int16_t buf[1];
  e->render(buf, 1);
  // Full level after one sample; the decay stage has already taken its first (tiny) step.
  CHECK(fabsf(e->envLevel(0) - 1.0f) < 1e-3f);
  CHECK(e->envStage(0) == synth::EnvStage::Decay);
}

static void testEngineKill() {
  auto e = makeEngine();
  e->setFrequency(0, 220.0f);
  e->setActive(0, true);
  e->setEnvParam(envp::kAttack, 0);
  e->gateOn(0, 1.0f);
  run(*e, 1200);
  CHECK(e->envLevel(0) > 0.5f);
  e->kill(0);
  run(*e, 1);
  CHECK(e->envStage(0) == synth::EnvStage::Idle);
  CHECK(e->envLevel(0) == 0.0f);
}

static void testEngineVelocity() {
  // Same voice, same phase, gain 0.5 vs 1.0 with a flat envelope: peak halves.
  auto a = makeEngine();
  auto b = makeEngine();
  for (synth::Engine* e : {a.get(), b.get()}) {
    e->setWave(0, synth::Wave::Saw);
    e->setLevel(0, 1.0f);
    e->setActive(0, true);
    e->setFrequency(0, 440.0f);
    e->setEnvParam(envp::kAttack, 0);
    e->setEnvParam(envp::kSustain, 1.0f);
  }
  a->gateOn(0, 0.5f);
  b->gateOn(0, 1.0f);
  int16_t bufA[2400], bufB[2400];
  a->render(bufA, 2400);
  b->render(bufB, 2400);
  int peakA = 0, peakB = 0;
  for (int i = 0; i < 2400; i++) {
    if (abs(bufA[i]) > peakA) peakA = abs(bufA[i]);
    if (abs(bufB[i]) > peakB) peakB = abs(bufB[i]);
  }
  CHECK(peakB > 10000);  // the full-gain voice is audible at a healthy level
  CHECK(fabsf((float)peakA / (float)peakB - 0.5f) < 0.5f * 0.02f);  // within 2%
}

// ---- Glide mapping ----------------------------------------------------------

static void testGlideMapping() {
  CHECK(logic::potToGlideMs(0) == 0.0f);
  CHECK(fabsf(logic::potToGlideMs(4095) - 2000.0f) < 0.5f);
  CHECK(fabsf(logic::potToGlideMs(2048) - 500.0f) < 5.0f);
  CHECK(logic::potToGlideMs(100) == 0.0f);  // under 5 ms counts as 0
  CHECK(logic::potToGlideMs(200) == 0.0f);
  CHECK(logic::potToGlideMs(300) > 5.0f);
}

int main() {
  testStackPressRelease();
  testStackLastNotePriority();
  testStackRepress();
  testStackReleaseNotHeld();
  testStackOverflow();
  testStackTopVelocity();

  testPolyFourDistinctVoices();
  testPolyRepressSameVoice();
  testPolyStealOldest();
  testPolyDisabledNeverChosen();
  testPolyNoneEnabled();
  testPolyNoteOff();
  testPolyIdleBeatsReleasing();
  testPolyReleasingLongestAgoWins();

  testEngineGlide();
  testEngineRetarget();
  testEngineEnvelope();
  testEngineInstantAttack();
  testEngineKill();
  testEngineVelocity();

  testGlideMapping();

  if (g_failures) {
    fprintf(stderr, "%d check(s) failed\n", g_failures);
    return 1;
  }
  printf("all notes tests passed\n");
  return 0;
}
