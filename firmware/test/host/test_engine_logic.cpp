// Host tests for the synth engine and input logic. No hardware needed.
// Build and run: firmware/test/host/run.sh

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <memory>

#include "cmd.h"
#include "engine.h"
#include "env_params.h"
#include "logic.h"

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

// Sets up voice v as a sounding voice: active, given wave, instant attack, gate on.
static void soundVoice(synth::Engine& e, int v, synth::Wave w, float hz) {
  e.setWave(v, w);
  e.setLevel(v, 1.0f);
  e.setActive(v, true);
  e.setFrequency(v, hz);
  e.setEnvParam(envp::kAttack, 0);
  e.gateOn(v, 1.0f);
}

static void testNoteToHz() {
  CHECK(fabsf(synth::Engine::noteToHz(69) - 440.0f) < 0.01f);
  CHECK(fabsf(synth::Engine::noteToHz(81) - 880.0f) < 0.01f);
  CHECK(fabsf(synth::Engine::noteToHz(60) - 261.63f) < 0.05f);
}

static void testNoteName() {
  char buf[8];
  synth::Engine::noteName(69, buf, sizeof(buf));
  CHECK(strcmp(buf, "A4") == 0);
  synth::Engine::noteName(60, buf, sizeof(buf));
  CHECK(strcmp(buf, "C4") == 0);
  synth::Engine::noteName(61, buf, sizeof(buf));
  CHECK(strcmp(buf, "C#4") == 0);
}

static void testWaveShapes() {
  // Saw: -1 at start, approaching +1 at the end.
  CHECK(fabsf(synth::Engine::waveShape(synth::Wave::Saw, 0.0f) + 1.0f) < 1e-5f);
  CHECK(synth::Engine::waveShape(synth::Wave::Saw, 0.999f) > 0.99f);
  // Square: +1 first half, -1 second half.
  CHECK(synth::Engine::waveShape(synth::Wave::Square, 0.25f) == 1.0f);
  CHECK(synth::Engine::waveShape(synth::Wave::Square, 0.75f) == -1.0f);
  // Triangle: -1 at 0, +1 at 0.5, back toward -1 at 1.
  CHECK(fabsf(synth::Engine::waveShape(synth::Wave::Triangle, 0.0f) + 1.0f) < 1e-5f);
  CHECK(fabsf(synth::Engine::waveShape(synth::Wave::Triangle, 0.5f) - 1.0f) < 1e-5f);
  CHECK(synth::Engine::waveShape(synth::Wave::Triangle, 0.9999f) < -0.99f);
}

static void testSilentWhenInactive() {
  // Gated on with a pitch, but disabled: must stay silent.
  auto e = makeEngine();
  soundVoice(*e, 0, synth::Wave::Saw, 440.0f);
  e->setActive(0, false);
  int16_t buf[256];
  e->render(buf, 256);
  bool allZero = true;
  for (int i = 0; i < 256; i++) {
    if (buf[i] != 0) allZero = false;
  }
  CHECK(allZero);

  // Control: the same voice enabled does make sound.
  e->setActive(0, true);
  e->render(buf, 256);
  bool anyNonZero = false;
  for (int i = 0; i < 256; i++) {
    if (buf[i] != 0) anyNonZero = true;
  }
  CHECK(anyNonZero);
}

static void testSilentUntilGated() {
  // Active voice with a frequency but no gate: envelope is idle, so output is zero.
  auto e = makeEngine();
  e->setWave(0, synth::Wave::Saw);
  e->setLevel(0, 1.0f);
  e->setActive(0, true);
  e->setFrequency(0, 440.0f);
  int16_t buf[1024];
  e->render(buf, 1024);
  for (int i = 0; i < 1024; i++) CHECK(buf[i] == 0);
  CHECK(e->envStage(0) == synth::EnvStage::Idle);
  CHECK(e->envLevel(0) == 0.0f);

  // Gating it on makes it sound.
  e->setEnvParam(envp::kAttack, 0);
  e->gateOn(0, 1.0f);
  e->render(buf, 1024);
  bool anyNonZero = false;
  for (int i = 0; i < 1024; i++) {
    if (buf[i] != 0) anyNonZero = true;
  }
  CHECK(anyNonZero);
}

static void testOutputBounded() {
  auto e = makeEngine();
  for (int v = 0; v < synth::kVoices; v++) {
    soundVoice(*e, v, (synth::Wave)(v % 3), 100.0f + 37.0f * v);
  }
  int16_t buf[4096];
  e->render(buf, 4096);
  // Must actually produce sound before the bounds mean anything.
  int peak = 0;
  for (int i = 0; i < 4096; i++) {
    if (abs(buf[i]) > peak) peak = abs(buf[i]);
  }
  CHECK(peak > 1000);
  for (int i = 0; i < 4096; i++) {
    CHECK(buf[i] >= -32767 && buf[i] <= 32767);
  }
}

static void testFrequencyPeriod() {
  // A 1000 Hz square at 24 kHz should flip sign about every 12 samples.
  auto e = makeEngine();
  soundVoice(*e, 0, synth::Wave::Square, 1000.0f);
  int16_t buf[480];
  e->render(buf, 480);
  int flips = 0;
  for (int i = 1; i < 480; i++) {
    if ((buf[i] > 0) != (buf[i - 1] > 0)) flips++;
  }
  // 480 samples = 20 ms = 20 cycles = 40 sign flips (allow +-2 for phase start).
  CHECK(flips >= 38 && flips <= 42);
}

static void testResetPhases() {
  auto e = makeEngine();
  soundVoice(*e, 0, synth::Wave::Saw, 300.0f);
  int16_t buf[100];
  e->render(buf, 100);
  CHECK(e->voice(0).phase != 0);
  e->resetPhases();
  CHECK(e->voice(0).phase == 0);
}

static void testSetFrequencyClamps() {
  auto e = makeEngine();
  e->setFrequency(0, 50000.0f);
  CHECK(e->voice(0).hz <= 12000.0f);
  e->setFrequency(0, -5.0f);
  CHECK(e->voice(0).hz == 0.0f);
  CHECK(e->voice(0).inc == 0);
}

static void testButton() {
  logic::Button b;
  // Short tap: click on release.
  CHECK(b.update(true, 0) == logic::Button::Event::None);
  CHECK(b.update(true, 50) == logic::Button::Event::None);
  CHECK(b.update(false, 100) == logic::Button::Event::None);
  CHECK(b.update(false, 130) == logic::Button::Event::Click);

  // Long hold: long event fires once, no click on release.
  logic::Button c;
  CHECK(c.update(true, 0) == logic::Button::Event::None);
  CHECK(c.update(true, 30) == logic::Button::Event::None);
  CHECK(c.update(true, 800) == logic::Button::Event::Long);
  CHECK(c.update(true, 900) == logic::Button::Event::None);
  CHECK(c.update(false, 950) == logic::Button::Event::None);
  CHECK(c.update(false, 1000) == logic::Button::Event::None);

  // Bounce shorter than the debounce time is ignored.
  logic::Button d;
  CHECK(d.update(true, 0) == logic::Button::Event::None);
  CHECK(d.update(false, 5) == logic::Button::Event::None);
  CHECK(d.update(false, 100) == logic::Button::Event::None);
  CHECK(!d.isDown());

  // Suppressed click (used by KEY+BOOT combo) does not fire.
  logic::Button e;
  CHECK(e.update(true, 0) == logic::Button::Event::None);
  CHECK(e.update(true, 50) == logic::Button::Event::None);
  e.suppressClick();
  CHECK(e.update(false, 100) == logic::Button::Event::None);
  CHECK(e.update(false, 130) == logic::Button::Event::None);
}

static void testPotMappings() {
  CHECK(logic::potToNote(0) == 24);
  CHECK(logic::potToNote(4095) == 96);
  CHECK(logic::potToNote(2048) == 60);  // C4 default

  CHECK(fabsf(logic::potToHz(0) - 20.0f) < 0.01f);
  CHECK(fabsf(logic::potToHz(4095) - 2000.0f) < 0.5f);

  CHECK(logic::potToLevel(0) == 0.0f);
  CHECK(fabsf(logic::potToLevel(4095) - 1.0f) < 1e-5f);

  CHECK(logic::potToDetune(2048) == 0.0f);      // centre dead zone
  CHECK(fabsf(logic::potToDetune(4095) - 50.0f) < 1e-3f);
  CHECK(fabsf(logic::potToDetune(0) + 50.0f) < 1e-3f);

  CHECK(logic::potToRatioIndex(0) == 0);
  CHECK(logic::potToRatioIndex(4095) == 4);
}

static void testClockTracker() {
  logic::ClockTracker t;
  CHECK(!t.onEdge(0));                  // first edge only sets the reference
  CHECK(t.onEdge(500000));              // 0.5 s period -> 2 Hz
  CHECK(fabsf(t.hz() - 2.0f) < 1e-3f);
  CHECK(!t.onEdge(500100 + 100));       // 100 us period: too fast, rejected
  CHECK(fabsf(t.hz() - 2.0f) < 1e-3f);
  t.checkTimeout(500000 + 3000000);     // no edges for 3 s
  CHECK(t.hz() == 0.0f);
}

static void testPotFilter() {
  logic::PotFilter f;
  CHECK(f.update(1000) == 1000);
  for (int i = 0; i < 50; i++) f.update(2000);
  CHECK(f.update(2000) >= 1995);
}

static void testCommandParser() {
  using cmd::Type;
  CHECK(cmd::parse("").type == Type::None);
  CHECK(cmd::parse("   ").type == Type::None);
  CHECK(cmd::parse("HELP").type == Type::Help);
  CHECK(cmd::parse("status").type == Type::Status);
  CHECK(cmd::parse("pots").type == Type::Pots);
  CHECK(cmd::parse("audio").type == Type::Audio);
  CHECK(cmd::parse("codec").type == Type::Codec);

  cmd::Command c = cmd::parse("on 2");
  CHECK(c.type == Type::On && c.voice == 1);
  CHECK(cmd::parse("off 4").voice == 3);

  c = cmd::parse("wave 3 square");
  CHECK(c.type == Type::Wave && c.voice == 2 && c.wave == 1);
  CHECK(cmd::parse("wave 1 tri").wave == 2);
  CHECK(cmd::parse("wave 1 saw").wave == 0);

  c = cmd::parse("freq 1 440.5");
  CHECK(c.type == Type::Freq && c.voice == 0 && fabsf(c.value - 440.5f) < 1e-3f);

  c = cmd::parse("note 2 69");
  CHECK(c.type == Type::Note && c.voice == 1 && c.value == 69.0f);

  CHECK(cmd::parse("level 1 0.25").type == Type::Level);
  CHECK(cmd::parse("detune 1 -12").value == -12.0f);
  CHECK(cmd::parse("sel 3").voice == 2);
  CHECK(cmd::parse("free 4").type == Type::Free);

  CHECK(cmd::parse("sync tempo").flag == true);
  CHECK(cmd::parse("sync phase").flag == false);
}

static void testCommandParserRejects() {
  const char *err = nullptr;
  CHECK(cmd::parse("on 5", &err).type == cmd::Type::Invalid && err != nullptr);
  CHECK(cmd::parse("on 0").type == cmd::Type::Invalid);
  CHECK(cmd::parse("on", nullptr).type == cmd::Type::Invalid);
  CHECK(cmd::parse("on 1.5").type == cmd::Type::Invalid);
  CHECK(cmd::parse("wave 1 noise").type == cmd::Type::Invalid);
  CHECK(cmd::parse("freq 1 0").type == cmd::Type::Invalid);
  CHECK(cmd::parse("freq 1 20000").type == cmd::Type::Invalid);
  CHECK(cmd::parse("freq 1 abc").type == cmd::Type::Invalid);
  CHECK(cmd::parse("note 1 128").type == cmd::Type::Invalid);
  CHECK(cmd::parse("level 1 1.5").type == cmd::Type::Invalid);
  CHECK(cmd::parse("detune 1 200").type == cmd::Type::Invalid);
  CHECK(cmd::parse("sync maybe").type == cmd::Type::Invalid);
  CHECK(cmd::parse("dance 1").type == cmd::Type::Invalid);
}

static void testFxParser() {
  using cmd::Type;
  cmd::Command c;
  const char *err = nullptr;

  // Status and bypass-all.
  CHECK(cmd::parse("fx").type == Type::FxStatus);
  c = cmd::parse("fx off");
  CHECK(c.type == Type::FxEnable && c.fx == -1 && c.flag == false);

  // Enable and bypass one effect.
  c = cmd::parse("fx filter on");
  CHECK(c.type == Type::FxEnable && c.fx == 0 && c.flag == true);
  c = cmd::parse("fx delay off");
  CHECK(c.type == Type::FxEnable && c.fx == 3 && c.flag == false);

  // Parameter set.
  c = cmd::parse("fx delay time 250");
  CHECK(c.type == Type::FxParam && c.fx == 3 && c.fxParam == 0 && c.value == 250.0f);
  c = cmd::parse("fx slicer div 4");
  CHECK(c.type == Type::FxParam && c.fx == 5 && c.fxParam == 3 && c.value == 4.0f);

  // Case-insensitive.
  c = cmd::parse("FX Filter Cutoff 1200");
  CHECK(c.type == Type::FxParam && c.fx == 0 && c.fxParam == 0 && c.value == 1200.0f);

  // Errors.
  err = nullptr;
  CHECK(cmd::parse("fx on", &err).type == Type::Invalid);
  CHECK(err != nullptr && strcmp(err, "usage: fx [<effect> on|off | <effect> <param> <value> | off]") == 0);

  err = nullptr;
  CHECK(cmd::parse("fx wobble on", &err).type == Type::Invalid);
  CHECK(err != nullptr && strstr(err, "unknown effect") != nullptr);
  CHECK(err != nullptr && strstr(err, "filter, tremolo, vibrato, delay, phaser, slicer") != nullptr);

  err = nullptr;
  CHECK(cmd::parse("fx filter q 2", &err).type == Type::Invalid);
  CHECK(err != nullptr && strstr(err, "cutoff, res") != nullptr);

  err = nullptr;
  CHECK(cmd::parse("fx delay time 5", &err).type == Type::Invalid);
  CHECK(err != nullptr && strcmp(err, "delay time must be 10-1000") == 0);

  err = nullptr;
  CHECK(cmd::parse("fx slicer div 2.5", &err).type == Type::Invalid);
  CHECK(err != nullptr && strcmp(err, "slicer div must be a whole number") == 0);

  err = nullptr;
  CHECK(cmd::parse("fx filter cutoff abc", &err).type == Type::Invalid);
  CHECK(err != nullptr && strcmp(err, "value must be a number") == 0);

  err = nullptr;
  CHECK(cmd::parse("fx filter cutoff 100 extra", &err).type == Type::Invalid);
  CHECK(err != nullptr && strcmp(err, "usage: fx [<effect> on|off | <effect> <param> <value> | off]") == 0);

  // Other malformed forms.
  CHECK(cmd::parse("fx filter").type == Type::Invalid);
  CHECK(cmd::parse("fx filter cutoff").type == Type::Invalid);
  CHECK(cmd::parse("fx filter cutoff nan").type == Type::Invalid);
  CHECK(cmd::parse("fx filter cutoff 5").type == Type::Invalid);
}

static void expectErr(const char* line, const char* text) {
  const char* err = nullptr;
  cmd::Command c = cmd::parse(line, &err);
  if (c.type != cmd::Type::Invalid || err == nullptr || strcmp(err, text) != 0) {
    fprintf(stderr, "FAIL %s:%d: \"%s\" -> \"%s\", want \"%s\"\n", __FILE__, __LINE__, line,
            err ? err : "(null)", text);
    g_failures++;
  }
}

static void testNoteParser() {
  using cmd::Type;
  cmd::Command c;

  // noteon / noteoff.
  c = cmd::parse("noteon 60");
  CHECK(c.type == Type::NoteOn && c.note == 60 && c.velocity == 100);
  c = cmd::parse("noteon 60 127");
  CHECK(c.type == Type::NoteOn && c.note == 60 && c.velocity == 127);
  c = cmd::parse("noteoff 60");
  CHECK(c.type == Type::NoteOff && c.note == 60);
  CHECK(cmd::parse("noteon 0 1").note == 0);
  CHECK(cmd::parse("noteon 127").note == 127);

  // Case-insensitive.
  c = cmd::parse("NOTEON 60");
  CHECK(c.type == Type::NoteOn && c.note == 60 && c.velocity == 100);

  // panic, mode, env, glide.
  CHECK(cmd::parse("panic").type == Type::Panic);
  c = cmd::parse("mode poly");
  CHECK(c.type == Type::Mode && c.flag == true);
  c = cmd::parse("mode unison");
  CHECK(c.type == Type::Mode && c.flag == false);
  CHECK(cmd::parse("env").type == Type::EnvStatus);
  c = cmd::parse("env attack 10");
  CHECK(c.type == Type::EnvParam && c.envParam == 0 && c.value == 10.0f);
  c = cmd::parse("env sustain 0.5");
  CHECK(c.type == Type::EnvParam && c.envParam == 2 && c.value == 0.5f);
  c = cmd::parse("glide 2 250");
  CHECK(c.type == Type::Glide && c.voice == 1 && c.value == 250.0f);
  c = cmd::parse("glide 1 12.5");
  CHECK(c.type == Type::Glide && c.voice == 0 && fabsf(c.value - 12.5f) < 1e-4f);

  // Error table from docs/notes.md, exact texts.
  expectErr("noteon", "usage: noteon <note 0-127> [velocity 1-127]");
  expectErr("noteon 60 100 1", "usage: noteon <note 0-127> [velocity 1-127]");
  expectErr("noteoff", "usage: noteoff <note 0-127>");
  expectErr("noteoff 60 1", "usage: noteoff <note 0-127>");
  expectErr("noteon 128", "note must be 0-127");
  expectErr("noteon -1", "note must be 0-127");
  expectErr("noteon 60.5", "note must be 0-127");
  expectErr("noteoff 200", "note must be 0-127");
  expectErr("noteon 60 0", "velocity must be 1-127");
  expectErr("noteon 60 128", "velocity must be 1-127");
  expectErr("noteon 60 1.5", "velocity must be 1-127");
  expectErr("mode fast", "mode must be unison or poly");
  expectErr("env wobble 1", "unknown envelope parameter (attack, decay, sustain, release)");
  expectErr("env attack 6000", "env attack must be 0-5000");
  expectErr("env sustain 1.5", "env sustain must be 0-1");
  expectErr("env release -1", "env release must be 0-5000");
  expectErr("env attack abc", "value must be a number");
  expectErr("env attack 1 2", "usage: env [<param> <value>]");
  expectErr("env attack 1 2 3", "usage: env [<param> <value>]");
  expectErr("env attack nan", "env attack must be 0-5000");
  expectErr("glide 2 2001", "glide must be 0-2000 ms");
  expectErr("glide 2 -5", "glide must be 0-2000 ms");
  expectErr("glide 2 abc", "value must be a number");

  // Other rejects: wrong mode word count, glide voice, NaN.
  CHECK(cmd::parse("mode").type == Type::Invalid);
  CHECK(cmd::parse("mode poly unison").type == Type::Invalid);
  CHECK(cmd::parse("glide 5 100").type == Type::Invalid);
  CHECK(cmd::parse("noteon nan").type == Type::Invalid);
  CHECK(cmd::parse("env attack nan").type == Type::Invalid);

  // pitch is gone: generic unknown-command error.
  expectErr("pitch hz", "unknown command (try: help)");
  expectErr("pitch notes", "unknown command (try: help)");
}

int main() {
  testNoteToHz();
  testNoteName();
  testWaveShapes();
  testSilentWhenInactive();
  testSilentUntilGated();
  testOutputBounded();
  testFrequencyPeriod();
  testResetPhases();
  testSetFrequencyClamps();
  testButton();
  testPotMappings();
  testClockTracker();
  testPotFilter();
  testCommandParser();
  testCommandParserRejects();
  testFxParser();
  testNoteParser();

  if (g_failures) {
    fprintf(stderr, "%d check(s) failed\n", g_failures);
    return 1;
  }
  printf("all host tests passed\n");
  return 0;
}
