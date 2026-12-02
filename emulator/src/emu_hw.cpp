#include "emu_hw.h"

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

#include "Arduino.h"

namespace emu {

namespace {

// Board pin numbers (match firmware/synth/config.h).
constexpr int kPinBoot = 0;
constexpr int kPinPot1 = 1;
constexpr int kPinPot2 = 2;
constexpr int kPinPot3 = 3;
constexpr int kPinSync = 17;
constexpr int kPinKey = 18;
constexpr int kNumPins = 49;

Config g_cfg;
std::chrono::steady_clock::time_point g_start;

// Virtual clock (Mode::Virtual only; touched by the main thread only).
uint64_t g_virtualUs = 0;

std::atomic<int> g_pot[4] = {{0}, {2048}, {2048}, {2048}};
std::atomic<int> g_pinLevel[kNumPins];
std::atomic<int> g_pinMode[kNumPins];
std::atomic<bool> g_keyDown{false};
std::atomic<bool> g_bootDown{false};

std::mutex g_isrMutex;
void (*g_syncIsr)() = nullptr;

// Clock generator on the sync input.
std::atomic<double> g_clockBpm{0.0};
uint64_t g_nextPulseUs = 0;  // virtual mode

std::mutex g_serialMutex;
std::deque<char> g_serialIn;
std::mutex g_outMutex;

std::mutex g_frameMutex;
std::vector<uint8_t> g_frame;

std::function<void(uint64_t)> g_audioPump;

// Headless script.
struct ScriptEvent {
  uint64_t atUs;
  std::string text;  // serial line, or "!..." for hardware / frame
};
std::vector<ScriptEvent> g_script;
size_t g_scriptPos = 0;

bool writeAll(int fd, const void *data, size_t n) {
  const uint8_t *p = static_cast<const uint8_t *>(data);
  while (n > 0) {
    ssize_t w = ::write(fd, p, n);
    if (w <= 0) return false;
    p += w;
    n -= (size_t)w;
  }
  return true;
}

void fireSyncEdge() {
  std::lock_guard<std::mutex> lock(g_isrMutex);
  if (g_syncIsr) g_syncIsr();
}

void runScriptEvent(const std::string &text) {
  if (!text.empty() && text[0] == '!') {
    std::string hw = text.substr(1);
    if (hw.rfind("frame ", 0) == 0) {
      std::string path = hw.substr(6);
      if (!writePbm(path)) fprintf(stderr, "emu: could not write frame %s\n", path.c_str());
      return;
    }
    if (!applyHwLine(hw)) fprintf(stderr, "emu: unknown hardware event: %s\n", hw.c_str());
    return;
  }
  serialPushLine(text);
}

std::string trim(const std::string &s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}

}  // namespace

void init(const Config &cfg) {
  g_cfg = cfg;
  g_start = std::chrono::steady_clock::now();
  for (int i = 0; i < kNumPins; i++) {
    g_pinLevel[i] = LOW;
    g_pinMode[i] = INPUT;
  }
}

const Config &config() { return g_cfg; }

// ---- Time ----

uint64_t nowUs() {
  if (g_cfg.mode == Mode::Virtual) return g_virtualUs;
  return (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now() - g_start)
      .count();
}

void sleepUs(uint64_t us) {
  if (g_cfg.mode == Mode::Realtime) {
    std::this_thread::sleep_for(std::chrono::microseconds(us));
    return;
  }

  // Virtual: advance in steps, stopping at each script event and clock pulse so they
  // happen at their exact time, and render audio up to each stop.
  const uint64_t target = g_virtualUs + us;
  while (true) {
    uint64_t next = target;
    if (g_scriptPos < g_script.size()) next = std::min(next, std::max(g_script[g_scriptPos].atUs, g_virtualUs));
    double bpm = g_clockBpm.load();
    if (bpm > 0.0) next = std::min(next, std::max(g_nextPulseUs, g_virtualUs));

    if (g_audioPump) g_audioPump(next);
    g_virtualUs = next;

    bool ran = false;
    while (g_scriptPos < g_script.size() && g_script[g_scriptPos].atUs <= g_virtualUs) {
      runScriptEvent(g_script[g_scriptPos].text);
      g_scriptPos++;
      ran = true;
    }
    bpm = g_clockBpm.load();
    if (bpm > 0.0 && g_nextPulseUs <= g_virtualUs) {
      fireSyncEdge();
      g_nextPulseUs = g_virtualUs + (uint64_t)(60e6 / bpm);
      ran = true;
    }
    if (g_virtualUs >= target && !ran) break;
    if (g_virtualUs >= target) break;
  }
}

// ---- Pins ----

void setPinMode(int pin, int mode) {
  if (pin >= 0 && pin < kNumPins) g_pinMode[pin] = mode;
}

void writePin(int pin, int level) {
  if (pin >= 0 && pin < kNumPins) g_pinLevel[pin] = level ? HIGH : LOW;
}

int readPin(int pin) {
  // Buttons are active low with pull-ups on the board.
  if (pin == kPinKey) return g_keyDown ? LOW : HIGH;
  if (pin == kPinBoot) return g_bootDown ? LOW : HIGH;
  if (pin >= 0 && pin < kNumPins) return g_pinLevel[pin];
  return LOW;
}

int readAnalog(int pin) {
  if (pin == kPinPot1) return g_pot[1];
  if (pin == kPinPot2) return g_pot[2];
  if (pin == kPinPot3) return g_pot[3];
  return 0;
}

void attachIsr(int pin, void (*isr)(), int mode) {
  if (pin != kPinSync) {
    fprintf(stderr, "emu: interrupt on GPIO%d ignored (only the sync input is emulated)\n", pin);
    return;
  }
  if (mode != RISING) {
    fprintf(stderr, "emu: sync interrupt mode %d treated as RISING\n", mode);
  }
  std::lock_guard<std::mutex> lock(g_isrMutex);
  g_syncIsr = isr;
}

// ---- Hardware events ----

bool applyHwLine(const std::string &raw) {
  std::istringstream in(trim(raw));
  std::string verb;
  in >> verb;
  if (verb == "pot") {
    int n = 0, v = 0;
    if (!(in >> n >> v) || n < 1 || n > 3) return false;
    g_pot[n] = std::clamp(v, 0, 4095);
    return true;
  }
  if (verb == "key" || verb == "boot") {
    std::string state;
    in >> state;
    if (state != "down" && state != "up") return false;
    (verb == "key" ? g_keyDown : g_bootDown) = (state == "down");
    return true;
  }
  if (verb == "sync") {
    fireSyncEdge();
    return true;
  }
  if (verb == "clock") {
    double bpm = 0;
    if (!(in >> bpm) || bpm < 0) return false;
    g_clockBpm = bpm;
    g_nextPulseUs = nowUs();  // first pulse now, then one per beat
    return true;
  }
  return false;
}

// ---- Serial ----

void serialPushLine(const std::string &line) {
  std::lock_guard<std::mutex> lock(g_serialMutex);
  for (char c : line) g_serialIn.push_back(c);
  g_serialIn.push_back('\n');
}

int serialAvailable() {
  std::lock_guard<std::mutex> lock(g_serialMutex);
  return (int)g_serialIn.size();
}

int serialRead() {
  std::lock_guard<std::mutex> lock(g_serialMutex);
  if (g_serialIn.empty()) return -1;
  char c = g_serialIn.front();
  g_serialIn.pop_front();
  return (unsigned char)c;
}

void serialWrite(const char *data, size_t n) {
  std::lock_guard<std::mutex> lock(g_outMutex);
  fwrite(data, 1, n, stdout);
  fflush(stdout);
}

// ---- Display ----

void publishFrame(const uint8_t *bits) {
  {
    std::lock_guard<std::mutex> lock(g_frameMutex);
    g_frame.assign(bits, bits + kFrameBytes);
  }
  if (g_cfg.frameFd >= 0) {
    if (!writeAll(g_cfg.frameFd, "FRAM", 4) || !writeAll(g_cfg.frameFd, bits, kFrameBytes)) {
      fprintf(stderr, "emu: frame pipe closed\n");
      g_cfg.frameFd = -1;
    }
  }
}

bool latestFrame(uint8_t *out) {
  std::lock_guard<std::mutex> lock(g_frameMutex);
  if (g_frame.size() != kFrameBytes) return false;
  memcpy(out, g_frame.data(), kFrameBytes);
  return true;
}

bool writePbm(const std::string &path) {
  std::vector<uint8_t> bits(kFrameBytes, 0);
  latestFrame(bits.data());  // blank frame if nothing was drawn yet
  FILE *f = fopen(path.c_str(), "wb");
  if (!f) return false;
  fprintf(f, "P4\n%d %d\n", kFrameWidth, kFrameHeight);
  fwrite(bits.data(), 1, bits.size(), f);
  fclose(f);
  return true;
}

// ---- Audio ----

void setAudioPump(std::function<void(uint64_t)> pump) { g_audioPump = std::move(pump); }

// ---- Script ----

bool loadScript(const std::string &path) {
  std::ifstream in(path);
  if (!in) return false;
  std::string line;
  int lineNo = 0;
  while (std::getline(in, line)) {
    lineNo++;
    line = trim(line);
    if (line.empty() || line[0] == '#') continue;
    if (line[0] != '@') {
      fprintf(stderr, "emu: %s:%d: expected '@<ms> ...'\n", path.c_str(), lineNo);
      return false;
    }
    size_t sp = line.find_first_of(" \t");
    if (sp == std::string::npos) {
      fprintf(stderr, "emu: %s:%d: missing command after time\n", path.c_str(), lineNo);
      return false;
    }
    char *end = nullptr;
    double ms = strtod(line.c_str() + 1, &end);
    if (end != line.c_str() + sp || ms < 0) {
      fprintf(stderr, "emu: %s:%d: bad time\n", path.c_str(), lineNo);
      return false;
    }
    g_script.push_back({(uint64_t)(ms * 1000.0), trim(line.substr(sp + 1))});
  }
  std::stable_sort(g_script.begin(), g_script.end(),
                   [](const ScriptEvent &a, const ScriptEvent &b) { return a.atUs < b.atUs; });
  return true;
}

// ---- Realtime threads ----

void startRealtimeThreads() {
  // Serial in: stdin lines. EOF ends the emulator, as documented in PROTOCOL.md.
  std::thread([] {
    char buf[512];
    while (fgets(buf, sizeof(buf), stdin)) {
      std::string line(buf);
      while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
      serialPushLine(line);
    }
    fflush(stdout);
    _exit(0);
  }).detach();

  if (g_cfg.hwFd >= 0) {
    std::thread([] {
      FILE *f = fdopen(g_cfg.hwFd, "r");
      if (!f) return;
      char buf[256];
      while (fgets(buf, sizeof(buf), f)) {
        std::string line = trim(buf);
        if (line.empty()) continue;
        if (!applyHwLine(line)) fprintf(stderr, "emu: unknown hardware event: %s\n", line.c_str());
      }
    }).detach();
  }

  // Clock generator on the sync input.
  std::thread([] {
    using namespace std::chrono;
    auto next = steady_clock::now();
    double lastBpm = 0.0;
    while (true) {
      double bpm = g_clockBpm.load();
      if (bpm <= 0.0) {
        lastBpm = 0.0;
        std::this_thread::sleep_for(milliseconds(5));
        continue;
      }
      if (bpm != lastBpm) {  // (re)started: first pulse now
        next = steady_clock::now();
        lastBpm = bpm;
      }
      std::this_thread::sleep_until(next);
      if (g_clockBpm.load() != bpm) continue;
      fireSyncEdge();
      next += microseconds((int64_t)(60e6 / bpm));
    }
  }).detach();
}

}  // namespace emu

// ---- Arduino API, backed by the emulated board ----

HostSerial Serial;

unsigned long millis() { return (unsigned long)(emu::nowUs() / 1000); }
unsigned long micros() { return (unsigned long)emu::nowUs(); }
void delay(unsigned long ms) { emu::sleepUs((uint64_t)ms * 1000); }

void pinMode(uint8_t pin, uint8_t mode) { emu::setPinMode(pin, mode); }
void digitalWrite(uint8_t pin, uint8_t level) { emu::writePin(pin, level); }
int digitalRead(uint8_t pin) { return emu::readPin(pin); }
uint16_t analogRead(uint8_t pin) { return (uint16_t)emu::readAnalog(pin); }
void analogSetPinAttenuation(uint8_t, adc_attenuation_t) {}
void attachInterrupt(uint8_t pin, void (*isr)(), int mode) { emu::attachIsr(pin, isr, mode); }

int HostSerial::available() { return emu::serialAvailable(); }
int HostSerial::read() { return emu::serialRead(); }

size_t HostSerial::print(const char *s) {
  size_t n = strlen(s);
  emu::serialWrite(s, n);
  return n;
}

size_t HostSerial::println(const char *s) {
  std::string line = std::string(s) + "\n";
  emu::serialWrite(line.data(), line.size());
  return line.size();
}

int HostSerial::printf(const char *fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (n < 0) return n;
  emu::serialWrite(buf, std::min((size_t)n, sizeof(buf) - 1));
  return n;
}

void vTaskDelay(TickType_t ticks) { emu::sleepUs((uint64_t)ticks * 1000); }

BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *, uint32_t, void *arg, unsigned,
                                   TaskHandle_t *handle, int) {
  // Realtime only. In virtual mode host_audio renders through the audio pump instead.
  std::thread(fn, arg).detach();
  if (handle) *handle = nullptr;
  return pdPASS;
}
