// Host implementation of firmware/synth/audio.h.
// Realtime mode: a thread renders the engine in 256-sample blocks at 24 kHz and writes raw
// PCM to --audio-fd. Virtual mode: the emulator clock pumps the engine, and the samples are
// kept for the WAV file.

#include "audio.h"

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include "Arduino.h"
#include "config.h"
#include "emu_hw.h"
#include "host_audio.h"

namespace {

synth::Engine *g_engine = nullptr;
std::atomic<uint32_t> g_blocks{0};
std::atomic<int> g_peak{0};

std::vector<int16_t> g_recorded;  // virtual mode
uint64_t g_samplesRendered = 0;   // virtual mode

void trackPeak(const int16_t *s, int n) {
  int peak = g_peak.load();
  for (int i = 0; i < n; i++) {
    int m = s[i] < 0 ? -s[i] : s[i];
    if (m > peak) peak = m;
  }
  g_peak = peak;
}

void realtimeTask() {
  using namespace std::chrono;
  int16_t block[BLOCK_FRAMES];
  const auto period = duration_cast<steady_clock::duration>(
      duration<double>((double)BLOCK_FRAMES / SAMPLE_RATE));
  auto next = steady_clock::now();
  int fd = emu::config().audioFd;

  for (;;) {
    g_engine->render(block, BLOCK_FRAMES);
    trackPeak(block, BLOCK_FRAMES);
    if (fd >= 0) {
      const uint8_t *p = reinterpret_cast<const uint8_t *>(block);
      size_t left = sizeof(block);
      while (left > 0) {
        ssize_t w = ::write(fd, p, left);
        if (w <= 0) {
          fprintf(stderr, "emu: audio pipe closed\n");
          fd = -1;
          break;
        }
        p += w;
        left -= (size_t)w;
      }
    }
    g_blocks++;
    next += period;
    std::this_thread::sleep_until(next);
  }
}

void virtualPump(uint64_t toUs) {
  uint64_t target = toUs * SAMPLE_RATE / 1000000ULL;
  int16_t block[BLOCK_FRAMES];
  while (g_samplesRendered < target) {
    int n = (int)std::min<uint64_t>(BLOCK_FRAMES, target - g_samplesRendered);
    g_engine->render(block, n);
    trackPeak(block, n);
    g_recorded.insert(g_recorded.end(), block, block + n);
    g_samplesRendered += (uint64_t)n;
    if (g_samplesRendered % BLOCK_FRAMES == 0) g_blocks++;
  }
}

}  // namespace

bool audioBegin(synth::Engine *engine) {
  g_engine = engine;

  // The board's codec driver does not raise the amplifier enable; the firmware's real
  // audio.cpp does it explicitly. Mirror that so `codec` reports level=1.
  pinMode(PIN_PA_CTRL, OUTPUT);
  digitalWrite(PIN_PA_CTRL, HIGH);

  if (emu::config().mode == emu::Mode::Virtual) {
    emu::setAudioPump(virtualPump);
  } else {
    std::thread(realtimeTask).detach();
  }
  return true;
}

AudioStats audioStats() {
  AudioStats s;
  s.blocks = g_blocks;
  s.lastWriteRet = 0;  // ESP_CODEC_DEV_OK
  s.peak = g_peak;
  return s;
}

bool audioReadCodecReg(uint8_t reg, uint8_t *value) {
  // Values read from the real ES8311 on the board after init (DAC powered, unmuted).
  static const struct { uint8_t reg, value; } kRegs[] = {
    {0x00, 0x80}, {0x01, 0x3F}, {0x02, 0x00}, {0x0D, 0x01}, {0x0E, 0x02}, {0x12, 0x00},
    {0x14, 0x1A}, {0x17, 0xBF}, {0x31, 0x00}, {0x32, 0xBA}, {0x37, 0x08}, {0x45, 0x00},
  };
  for (const auto &r : kRegs) {
    if (r.reg == reg) {
      *value = r.value;
      return true;
    }
  }
  *value = 0;
  return true;
}

const std::vector<int16_t> &hostAudioRecorded() { return g_recorded; }
