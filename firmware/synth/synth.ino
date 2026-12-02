// ESP32-S3-RLCD-4.2 4-oscillator synth.
// Notes, voice modes, glide and envelope: docs/notes.md. Controls and sync:
// docs/controls-and-sync.md. Effects: docs/effects.md.
// Serial (USB CDC, 115200): type "help" for test commands.

#include <Arduino.h>
#include <math.h>
#include <stdio.h>

#include "audio.h"
#include "cmd.h"
#include "config.h"
#include "controls.h"
#include "display.h"
#include "engine.h"
#include "env_params.h"
#include "fx_params.h"
#include "logic.h"
#include "notes.h"

namespace {

synth::Engine g_engine(SAMPLE_RATE);

logic::Button g_btnKey;
logic::Button g_btnBoot;
logic::PotFilter g_potFilter[3];

// Pot memory per voice: [voice][0 = glide, 1 = level, 2 = detune], 12-bit raw.
uint16_t g_potMem[synth::kVoices][3];
// A pot only controls the selected voice after it comes near the voice's stored value
// (pickup). Avoids jumps when switching voices.
bool g_armed[3] = {false, false, false};
constexpr uint16_t kTakeoverDelta = 80;
constexpr uint16_t kApplyDelta = 3;

const int kPotPins[3] = {PIN_POT_GLIDE, PIN_POT_LEVEL, PIN_POT_DETUNE};

// Serial overrides. When set, the pot for that parameter is ignored for the voice
// until the pot moves (or `free` is sent). `hz` is a fixed-pitch test override.
struct Override {
  bool hz = false;
  float hzValue = 0.0f;
  bool level = false;
  float levelValue = 0.0f;
  bool detune = false;
  float cents = 0.0f;
  bool glide = false;
  float glideMs = 0.0f;
};
Override g_ovr[synth::kVoices];

// Note routing (docs/notes.md).
bool g_unison = true;
notes::NoteStack g_stack;        // unison: held keys, last-note priority
notes::PolyAllocator g_poly;     // poly: key -> oscillator
int g_voiceNote[synth::kVoices] = {-1, -1, -1, -1};  // note each oscillator plays (last)

int g_selected = 0;
bool g_dirty = true;

// ---- Voice parameters --------------------------------------------------------

float glideMs(int v) {
  return g_ovr[v].glide ? g_ovr[v].glideMs : logic::potToGlideMs(g_potMem[v][0]);
}

uint32_t glideSamples(int v) {
  return (uint32_t)(glideMs(v) * (float)SAMPLE_RATE / 1000.0f);
}

float detuneCents(int v) {
  return g_ovr[v].detune ? g_ovr[v].cents : logic::potToDetune(g_potMem[v][2]);
}

// Frequency the oscillator should be heading to, or 0 if it has no pitch yet.
float targetHz(int v) {
  float base = 0.0f;
  if (g_ovr[v].hz) {
    base = g_ovr[v].hzValue;
  } else if (g_voiceNote[v] >= 0) {
    base = synth::Engine::noteToHz(g_voiceNote[v]);
  }
  if (base <= 0.0f) return 0.0f;
  return base * powf(2.0f, detuneCents(v) / 1200.0f);
}

// Applies level and pitch changes (detune, overrides) without restarting a glide.
void updateVoice(int v) {
  g_engine.setLevel(v, g_ovr[v].level ? g_ovr[v].levelValue : logic::potToLevel(g_potMem[v][1]));
  float hz = targetHz(v);
  if (hz > 0.0f) g_engine.retarget(v, hz);
}

void updateAllVoices() {
  for (int v = 0; v < synth::kVoices; v++) updateVoice(v);
}

// ---- Notes -------------------------------------------------------------------

void noteOn(int note, int velocity) {
  const float gain = (float)velocity / 127.0f;

  if (g_unison) {
    const bool firstKey = g_stack.empty();
    g_stack.press(note, velocity);
    for (int v = 0; v < synth::kVoices; v++) {
      if (!g_engine.voice(v).active) continue;
      g_voiceNote[v] = note;
      g_engine.glideTo(v, targetHz(v), glideSamples(v));
      if (firstKey) g_engine.gateOn(v, gain);  // legato: no retrigger while keys are held
    }
  } else {
    bool enabled[synth::kVoices], idle[synth::kVoices];
    for (int v = 0; v < synth::kVoices; v++) {
      enabled[v] = g_engine.voice(v).active;
      idle[v] = g_engine.envStage(v) == synth::EnvStage::Idle;
    }
    int v = g_poly.noteOn(note, enabled, idle);
    if (v < 0) return;
    g_voiceNote[v] = note;
    g_engine.glideTo(v, targetHz(v), glideSamples(v));
    g_engine.gateOn(v, gain);
  }
  g_dirty = true;
}

void noteOff(int note) {
  if (g_unison) {
    const int before = g_stack.top();
    if (!g_stack.release(note)) return;
    if (g_stack.empty()) {
      for (int v = 0; v < synth::kVoices; v++) g_engine.gateOff(v);
    } else if (g_stack.top() != before) {
      // The sounding key was released: glide back to the most recent held key.
      const int back = g_stack.top();
      for (int v = 0; v < synth::kVoices; v++) {
        if (!g_engine.voice(v).active) continue;
        g_voiceNote[v] = back;
        g_engine.glideTo(v, targetHz(v), glideSamples(v));
      }
    }
  } else {
    int v = g_poly.noteOff(note);
    if (v >= 0) g_engine.gateOff(v);
  }
  g_dirty = true;
}

// Enables or disables an oscillator. In unison, an oscillator switched on while a key is
// held joins that note straight away, as the spec says one key plays all enabled oscillators.
void setVoiceEnabled(int v, bool on) {
  g_engine.setActive(v, on);
  if (on && g_unison && !g_stack.empty()) {
    g_voiceNote[v] = g_stack.top();
    g_engine.glideTo(v, targetHz(v), 0);
    g_engine.gateOn(v, (float)g_stack.topVelocity() / 127.0f);
  }
  g_dirty = true;
}

void panic() {
  g_stack.clear();
  g_poly.clear();
  for (int v = 0; v < synth::kVoices; v++) g_engine.kill(v);
  g_dirty = true;
}

void setUnison(bool unison) {
  if (unison == g_unison) return;
  panic();  // switching modes releases all notes
  g_unison = unison;
}

// ---- Pots and buttons ----------------------------------------------------------

// Reads the three pots and applies changes to the selected voice.
void applyPots() {
  for (int p = 0; p < 3; p++) {
    uint16_t raw = g_potFilter[p].update(controls::readPot(kPotPins[p]));
    uint16_t &stored = g_potMem[g_selected][p];

    // Pickup: the pot takes over once it comes within kTakeoverDelta of the
    // stored value. Until then the voice keeps its current value.
    if (!g_armed[p]) {
      int diff = (int)raw - (int)stored;
      if (diff < 0) diff = -diff;
      if (diff >= kTakeoverDelta) continue;
      g_armed[p] = true;
    }

    int diff = (int)raw - (int)stored;
    if (diff < 0) diff = -diff;
    if (diff >= kApplyDelta) {
      stored = raw;
      // Moving the pot takes control back from a serial override.
      Override &o = g_ovr[g_selected];
      if (p == 0) o.glide = false;
      if (p == 1) o.level = false;
      if (p == 2) o.detune = false;
      g_dirty = true;
    }
  }
}

void disarmPots() {
  for (int p = 0; p < 3; p++) g_armed[p] = false;
}

void selectVoice(int v) {
  g_selected = v;
  disarmPots();
  g_dirty = true;
}

void selectNextVoice() { selectVoice((g_selected + 1) % synth::kVoices); }

void toggleActive() { setVoiceEnabled(g_selected, !g_engine.voice(g_selected).active); }

void cycleWave() {
  int next = ((int)g_engine.voice(g_selected).wave + 1) % (int)synth::Wave::Count;
  g_engine.setWave(g_selected, (synth::Wave)next);
  g_dirty = true;
}

void toggleSyncMode() {
  controls::SyncMode next = controls::syncMode() == controls::SyncMode::Phase
                                ? controls::SyncMode::Tempo
                                : controls::SyncMode::Phase;
  controls::setSyncMode(next);
  g_dirty = true;
}

void handleButtons(uint32_t now) {
  logic::Button::Event bootEv = g_btnBoot.update(controls::readButton(PIN_BTN_BOOT), now);
  logic::Button::Event keyEv = g_btnKey.update(controls::readButton(PIN_BTN_KEY), now);

  if (bootEv == logic::Button::Event::Click) {
    if (g_btnKey.isDown()) {
      // KEY held + BOOT tap = sync mode. Suppress the KEY click on release.
      toggleSyncMode();
      g_btnKey.suppressClick();
    } else {
      cycleWave();
    }
  } else if (bootEv == logic::Button::Event::Long) {
    setUnison(!g_unison);  // BOOT hold = unison / poly
    g_dirty = true;
  }

  // Ignore KEY long-press while BOOT is held, so combos don't toggle the voice.
  if (keyEv == logic::Button::Event::Click) {
    selectNextVoice();
  } else if (keyEv == logic::Button::Event::Long && !g_btnBoot.isDown()) {
    toggleActive();
  }
}

// ---- Serial test interface -------------------------------------------------

void printHelp() {
  Serial.println("commands (voices 1-4):");
  Serial.println("  status                      show all voices and modes");
  Serial.println("  noteon <note> [velocity]    key down (note 0-127, velocity 1-127)");
  Serial.println("  noteoff <note>              key up");
  Serial.println("  panic                       all notes off now");
  Serial.println("  mode unison|poly            one key plays all oscillators / one key each");
  Serial.println("  env                         show the envelope (attack, decay, sustain, release)");
  Serial.println("  env <param> <value>         set an envelope parameter (see docs/notes.md)");
  Serial.println("  glide <v> <ms>              glide time 0-2000 ms, overrides pot 1");
  Serial.println("  on <v> / off <v>            enable or disable an oscillator");
  Serial.println("  wave <v> saw|square|tri     set waveform");
  Serial.println("  level <v> <0-1>             set level, overrides pot 2");
  Serial.println("  detune <v> <cents>          set detune, overrides pot 3");
  Serial.println("  freq <v> <hz>               fixed pitch for a voice (test override)");
  Serial.println("  note <v> <midi 0-127>       fixed note for a voice (test override)");
  Serial.println("  free <v>                    clear overrides, pots control again");
  Serial.println("  sel <v>                     select voice (pots follow it)");
  Serial.println("  sync phase|tempo            sync mode");
  Serial.println("  fx                          show effects (filter, tremolo, vibrato, delay, phaser, slicer)");
  Serial.println("  fx <effect> on|off          enable or bypass an effect; fx off = all off");
  Serial.println("  fx <effect> <param> <value> set an effect parameter (see docs/effects.md)");
  Serial.println("  pots / audio / codec        diagnostics");
  Serial.println("  help");
}

// Note name the voice is playing, or "--" when its envelope is idle.
void voiceNoteName(int v, char *buf, size_t len) {
  if (g_engine.envStage(v) == synth::EnvStage::Idle || g_voiceNote[v] < 0) {
    snprintf(buf, len, "--");
  } else {
    synth::Engine::noteName(g_voiceNote[v], buf, len);
  }
}

void printStatus() {
  Serial.printf("selected=%d sync=%s mode=%s clock=%.2fHz\n", g_selected + 1,
                controls::syncMode() == controls::SyncMode::Tempo ? "tempo" : "phase",
                g_unison ? "unison" : "poly", controls::clockHz());
  for (int v = 0; v < synth::kVoices; v++) {
    const synth::Voice &voice = g_engine.voice(v);
    const Override &o = g_ovr[v];
    char note[8];
    voiceNoteName(v, note, sizeof(note));
    Serial.printf("v%d %s %s hz=%.2f level=%.2f detune=%+.0fc glide=%.0fms note=%s env=%s%s%s%s%s\n",
                  v + 1, voice.active ? "on " : "off", synth::Engine::waveName(voice.wave),
                  g_engine.currentHz(v), voice.level, detuneCents(v), glideMs(v), note,
                  synth::Engine::stageName(g_engine.envStage(v)), o.hz ? " [freq ovr]" : "",
                  o.level ? " [level ovr]" : "", o.detune ? " [detune ovr]" : "",
                  o.glide ? " [glide ovr]" : "");
  }
}

// Formats "<prefix> name=value ..." from a parameter table.
void printParams(const char *prefix, const fxp::ParamDef *defs, int count, float (*get)(int)) {
  char line[160];
  int n = snprintf(line, sizeof(line), "%s", prefix);
  for (int p = 0; p < count && n < (int)sizeof(line); p++) {
    n += snprintf(line + n, sizeof(line) - n, " %s=", defs[p].name);
    if (n < (int)sizeof(line)) n += snprintf(line + n, sizeof(line) - n, defs[p].fmt, get(p));
  }
  Serial.println(line);
}

// One line per effect, e.g. "fx delay on time=300 feedback=0.40 mix=0.30".
int g_fxIndex = 0;
float fxParamOf(int p) { return g_engine.effects().param(g_fxIndex, p); }
float envParamOf(int p) { return g_engine.envParam(p); }

void printFx() {
  for (int e = 0; e < fxp::kNumEffects; e++) {
    const fxp::EffectDef &def = fxp::kEffects[e];
    char prefix[32];
    snprintf(prefix, sizeof(prefix), "fx %s %s", def.name, g_engine.effects().enabled(e) ? "on" : "off");
    g_fxIndex = e;
    printParams(prefix, def.params, def.numParams, fxParamOf);
  }
}

void printEnv() { printParams("env", envp::kEnvParams, envp::kNumParams, envParamOf); }

void runCommand(const char *line) {
  const char *error = nullptr;
  cmd::Command c = cmd::parse(line, &error);

  switch (c.type) {
    case cmd::Type::None:
      return;
    case cmd::Type::Invalid:
      Serial.printf("ERR %s\n", error ? error : "bad command");
      return;
    case cmd::Type::Help:
      printHelp();
      return;
    case cmd::Type::Status:
      printStatus();
      return;
    case cmd::Type::Audio: {
      AudioStats st = audioStats();
      Serial.printf("audio blocks=%lu lastWriteRet=%d peak=%d (of 32767)\n", (unsigned long)st.blocks,
                    st.lastWriteRet, st.peak);
      return;
    }
    case cmd::Type::Codec: {
      // PA_CTRL is GPIO46 on this board (schematic). Reading an output pin returns its level.
      Serial.printf("PA_CTRL GPIO%d level=%d\n", PIN_PA_CTRL, digitalRead(PIN_PA_CTRL));
      static const uint8_t regs[] = {0x00, 0x01, 0x02, 0x0D, 0x0E, 0x12, 0x14, 0x17,
                                     0x31, 0x32, 0x37, 0x45};
      for (uint8_t r : regs) {
        uint8_t val = 0;
        if (audioReadCodecReg(r, &val)) {
          Serial.printf("ES8311 reg 0x%02X = 0x%02X\n", r, val);
        } else {
          Serial.printf("ES8311 reg 0x%02X read failed\n", r);
        }
      }
      return;
    }
    case cmd::Type::Pots:
      Serial.printf("pot1(GPIO%d)=%u pot2(GPIO%d)=%u pot3(GPIO%d)=%u\n", PIN_POT_GLIDE,
                    controls::readPot(PIN_POT_GLIDE), PIN_POT_LEVEL,
                    controls::readPot(PIN_POT_LEVEL), PIN_POT_DETUNE,
                    controls::readPot(PIN_POT_DETUNE));
      return;
    case cmd::Type::On:
      setVoiceEnabled(c.voice, true);
      break;
    case cmd::Type::Off:
      setVoiceEnabled(c.voice, false);
      break;
    case cmd::Type::Wave:
      g_engine.setWave(c.voice, (synth::Wave)c.wave);
      break;
    case cmd::Type::Freq:
      g_ovr[c.voice].hz = true;
      g_ovr[c.voice].hzValue = c.value;
      break;
    case cmd::Type::Note:
      g_ovr[c.voice].hz = true;
      g_ovr[c.voice].hzValue = synth::Engine::noteToHz((int)c.value);
      break;
    case cmd::Type::Level:
      g_ovr[c.voice].level = true;
      g_ovr[c.voice].levelValue = c.value;
      break;
    case cmd::Type::Detune:
      g_ovr[c.voice].detune = true;
      g_ovr[c.voice].cents = c.value;
      break;
    case cmd::Type::Glide:
      g_ovr[c.voice].glide = true;
      g_ovr[c.voice].glideMs = c.value;
      break;
    case cmd::Type::Select:
      selectVoice(c.voice);
      break;
    case cmd::Type::Sync:
      controls::setSyncMode(c.flag ? controls::SyncMode::Tempo : controls::SyncMode::Phase);
      break;
    case cmd::Type::Free:
      g_ovr[c.voice] = Override();
      break;
    case cmd::Type::NoteOn:
      noteOn(c.note, c.velocity);
      break;
    case cmd::Type::NoteOff:
      noteOff(c.note);
      break;
    case cmd::Type::Panic:
      panic();
      break;
    case cmd::Type::Mode:
      setUnison(!c.flag);
      break;
    case cmd::Type::EnvStatus:
      printEnv();
      return;
    case cmd::Type::EnvParam:
      g_engine.setEnvParam(c.envParam, c.value);
      break;
    case cmd::Type::FxStatus:
      printFx();
      return;
    case cmd::Type::FxEnable:
      if (c.fx < 0) {
        g_engine.effects().disableAll();
      } else {
        g_engine.effects().setEnabled(c.fx, c.flag);
      }
      break;
    case cmd::Type::FxParam:
      g_engine.effects().setParam(c.fx, c.fxParam, c.value);
      break;
  }

  updateAllVoices();
  g_dirty = true;
  Serial.println("OK");
}

// Reads whatever has arrived on Serial and runs each complete line.
void serialPoll() {
  static char buf[96];
  static int len = 0;

  while (Serial.available() > 0) {
    int c = Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      buf[len] = '\0';
      runCommand(buf);
      len = 0;
    } else if (len < (int)sizeof(buf) - 1) {
      buf[len++] = (char)c;
    }
  }
}

// ---- Setup, display, and main loop -----------------------------------------

void initVoices() {
  // Defaults (docs/notes.md): all four enabled, glide 0, level 50%, detune centred.
  for (int v = 0; v < synth::kVoices; v++) {
    g_potMem[v][0] = 0;
    g_potMem[v][1] = 2048;
    g_potMem[v][2] = 2048;
    g_engine.setActive(v, true);
  }
  g_engine.setWave(0, synth::Wave::Saw);
  g_engine.setWave(1, synth::Wave::Square);
  g_engine.setWave(2, synth::Wave::Triangle);
  g_engine.setWave(3, synth::Wave::Saw);
  updateAllVoices();
}

// Bit v set while voice v's envelope is not idle. Used to redraw when sound stops.
uint8_t soundingMask() {
  uint8_t m = 0;
  for (int v = 0; v < synth::kVoices; v++) {
    if (g_engine.envStage(v) != synth::EnvStage::Idle) m |= (uint8_t)(1 << v);
  }
  return m;
}

ui::State buildUiState() {
  ui::State s;
  s.selected = g_selected;
  s.poly = !g_unison;
  s.tempoSync = controls::syncMode() == controls::SyncMode::Tempo;
  s.clockHz = controls::clockHz();

  // Enabled effects as short labels, e.g. "FX: FLT DLY".
  int n = snprintf(s.fxLabel, sizeof(s.fxLabel), "FX:");
  bool any = false;
  for (int e = 0; e < fxp::kNumEffects && n < (int)sizeof(s.fxLabel); e++) {
    if (!g_engine.effects().enabled(e)) continue;
    n += snprintf(s.fxLabel + n, sizeof(s.fxLabel) - n, " %s", fxp::kEffects[e].shortName);
    any = true;
  }
  if (!any) snprintf(s.fxLabel, sizeof(s.fxLabel), "FX: -");

  for (int v = 0; v < synth::kVoices; v++) {
    const synth::Voice &voice = g_engine.voice(v);
    ui::VoiceView &w = s.voices[v];
    w.active = voice.active;
    w.wave = voice.wave;
    w.level = voice.level;
    w.hz = g_engine.currentHz(v);
    w.detuneCents = detuneCents(v);
    w.glideMs = glideMs(v);
    w.sounding = g_engine.envStage(v) != synth::EnvStage::Idle;

    if (g_ovr[v].hz) {
      snprintf(w.label, sizeof(w.label), "%.0f Hz", g_ovr[v].hzValue);
    } else {
      voiceNoteName(v, w.label, sizeof(w.label));
    }
  }
  return s;
}

}  // namespace

void setup() {
  Serial.begin(115200);

  ui::begin();
  controls::begin(&g_engine);
  initVoices();

  if (!audioBegin(&g_engine)) {
    Serial.println("audio init failed");
  }

  ui::draw(buildUiState());
  g_dirty = false;
  Serial.println("synth ready (type help)");
}

void loop() {
  static uint32_t lastControl = 0;
  static uint32_t lastDraw = 0;
  static uint8_t lastSounding = 0;

  uint32_t now = millis();

  serialPoll();

  if (now - lastControl >= 10) {
    lastControl = now;
    handleButtons(now);
    applyPots();
    controls::tick(micros());
    g_engine.effects().setClockHz(controls::clockHz());
    updateAllVoices();

    uint8_t sounding = soundingMask();
    if (sounding != lastSounding) {  // e.g. a release finished
      lastSounding = sounding;
      g_dirty = true;
    }
  }

  // The reflective LCD is slow, so redraw at most every 150 ms, and in tempo
  // mode also every 500 ms so the clock readout stays current.
  bool periodic = controls::syncMode() == controls::SyncMode::Tempo && now - lastDraw >= 500;
  if ((g_dirty && now - lastDraw >= 150) || periodic) {
    lastDraw = now;
    g_dirty = false;
    ui::draw(buildUiState());
  }

  vTaskDelay(pdMS_TO_TICKS(2));
}
