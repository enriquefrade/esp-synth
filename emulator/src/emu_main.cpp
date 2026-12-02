// Emulator entry point. Compiles the real firmware sketch and drives setup()/loop().
// CLI: see emulator/PROTOCOL.md.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "emu_hw.h"
#include "host_audio.h"

// The unmodified firmware sketch (setup, loop, app logic, serial commands).
#include "../../firmware/synth/synth.ino"

namespace {

void usage() {
  fprintf(stderr,
          "usage:\n"
          "  synth_emu [--audio-fd N] [--frame-fd N] [--hw-fd N]          realtime\n"
          "  synth_emu --script FILE --duration MS [--wav PATH] [--frame PATH]   headless\n"
          "see emulator/PROTOCOL.md\n");
}

bool writeWav(const std::string &path, const std::vector<int16_t> &s) {
  FILE *f = fopen(path.c_str(), "wb");
  if (!f) return false;
  auto u32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
  auto u16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
  uint32_t dataBytes = (uint32_t)(s.size() * 2);
  fwrite("RIFF", 1, 4, f); u32(36 + dataBytes); fwrite("WAVE", 1, 4, f);
  fwrite("fmt ", 1, 4, f); u32(16); u16(1); u16(1); u32(SAMPLE_RATE); u32(SAMPLE_RATE * 2);
  u16(2); u16(16);
  fwrite("data", 1, 4, f); u32(dataBytes);
  fwrite(s.data(), 2, s.size(), f);
  fclose(f);
  return true;
}

}  // namespace

int main(int argc, char **argv) {
  emu::Config cfg;
  std::string script, wav, frame;
  long durationMs = -1;

  for (int i = 1; i < argc; i++) {
    auto next = [&](const char *flag) -> const char * {
      if (i + 1 >= argc) {
        fprintf(stderr, "synth_emu: %s needs a value\n", flag);
        usage();
        exit(2);
      }
      return argv[++i];
    };
    if (!strcmp(argv[i], "--audio-fd")) cfg.audioFd = atoi(next("--audio-fd"));
    else if (!strcmp(argv[i], "--frame-fd")) cfg.frameFd = atoi(next("--frame-fd"));
    else if (!strcmp(argv[i], "--hw-fd")) cfg.hwFd = atoi(next("--hw-fd"));
    else if (!strcmp(argv[i], "--script")) script = next("--script");
    else if (!strcmp(argv[i], "--duration")) durationMs = atol(next("--duration"));
    else if (!strcmp(argv[i], "--wav")) wav = next("--wav");
    else if (!strcmp(argv[i], "--frame")) frame = next("--frame");
    else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) { usage(); return 0; }
    else {
      fprintf(stderr, "synth_emu: unknown argument %s\n", argv[i]);
      usage();
      return 2;
    }
  }

  const bool headless = !script.empty();
  if (headless && durationMs < 0) {
    fprintf(stderr, "synth_emu: --script needs --duration\n");
    return 2;
  }
  if (!headless && (!wav.empty() || !frame.empty() || durationMs >= 0)) {
    fprintf(stderr, "synth_emu: --wav, --frame and --duration need --script (headless mode)\n");
    return 2;
  }

  cfg.mode = headless ? emu::Mode::Virtual : emu::Mode::Realtime;
  emu::init(cfg);

  if (headless) {
    if (!emu::loadScript(script)) {
      fprintf(stderr, "synth_emu: cannot read script %s\n", script.c_str());
      return 2;
    }
    setup();
    const uint64_t endUs = (uint64_t)durationMs * 1000;
    while (emu::nowUs() < endUs) loop();

    int rc = 0;
    if (!wav.empty() && !writeWav(wav, hostAudioRecorded())) {
      fprintf(stderr, "synth_emu: cannot write %s\n", wav.c_str());
      rc = 1;
    }
    if (!frame.empty() && !emu::writePbm(frame)) {
      fprintf(stderr, "synth_emu: cannot write %s\n", frame.c_str());
      rc = 1;
    }
    fflush(stdout);
    return rc;
  }

  emu::startRealtimeThreads();
  setup();
  for (;;) loop();
}
