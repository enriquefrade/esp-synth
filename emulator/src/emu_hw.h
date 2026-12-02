#pragma once

// Emulated board: clock, pins, ADC, interrupts, serial, display frames, and the
// hardware event protocol (see emulator/PROTOCOL.md).

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>

namespace emu {

enum class Mode { Realtime, Virtual };

struct Config {
  Mode mode = Mode::Realtime;
  int audioFd = -1;   // realtime: raw PCM out
  int frameFd = -1;   // realtime: FRAM + 15000 bytes per refresh
  int hwFd = -1;      // realtime: hardware event lines in
};

constexpr int kFrameWidth = 400;
constexpr int kFrameHeight = 300;
constexpr size_t kFrameBytes = kFrameWidth / 8 * kFrameHeight;  // 15000

void init(const Config &cfg);
const Config &config();

// ---- Time ----
uint64_t nowUs();
// Virtual mode: move time forward, running script events, the clock generator and the
// audio pump. Realtime mode: sleeps.
void sleepUs(uint64_t us);

// ---- Pins ----
void setPinMode(int pin, int mode);
void writePin(int pin, int level);
int readPin(int pin);
int readAnalog(int pin);
void attachIsr(int pin, void (*isr)(), int mode);

// ---- Hardware events (PROTOCOL.md) ----
// Returns false for an unknown line.
bool applyHwLine(const std::string &line);

// ---- Serial ----
void serialPushLine(const std::string &line);  // queues line + '\n' as serial input
int serialAvailable();
int serialRead();
void serialWrite(const char *data, size_t n);

// ---- Display ----
void publishFrame(const uint8_t *bits);  // kFrameBytes, PROTOCOL.md packing
bool latestFrame(uint8_t *out);          // false if nothing was drawn yet
bool writePbm(const std::string &path);

// ---- Audio (virtual mode) ----
// host_audio registers a pump that renders samples up to the given time.
void setAudioPump(std::function<void(uint64_t toUs)> pump);

// ---- Headless script ----
bool loadScript(const std::string &path);

// ---- Realtime I/O threads (stdin serial, hw fd, clock generator) ----
void startRealtimeThreads();

}  // namespace emu
