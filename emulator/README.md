# Emulator

Runs the real firmware on your computer, so you can try features before flashing the board.

`synth_emu` compiles the unmodified sketch and modules from `firmware/synth/` (`synth.ino`,
engine, controls, display, serial commands) against host stand-ins for the Arduino and
FreeRTOS APIs, the display driver, and the codec. Serial replies, pot handling, buttons, sync,
and the screen layout are the firmware's own code. The screen is drawn by U8g2, as on the board.

![Emulated screen](../docs/images/emulator-screen.png)

## Requirements

- A C++17 compiler (Xcode command line tools on macOS) and `make`.
- The U8g2 Arduino library (`arduino-cli lib install U8g2`). The Makefile looks in
  `~/Documents/Arduino/libraries/U8g2/src`. Pass `U8G2=/path/to/U8g2/src` if it is elsewhere.
- Python 3 (standard library only) for the bridge server and tests.
- Chrome or Edge for the browser views.

## Use it

```sh
make -C emulator          # build emulator/build/synth_emu
make -C emulator test     # run the headless test scenarios
make -C emulator run      # start the bridge server on http://127.0.0.1:8080/
```

With `make run`:

- **http://127.0.0.1:8080/** is the virtual board: the screen, three pots, KEY and BOOT
  buttons (also hold `K` / `B`), a sync pulse and clock, audio playback (click
  **Start audio**), and a serial console.
- **http://127.0.0.1:8080/ui/** is the same control panel used with the real board. Click
  **Connect emulator** instead of **Connect board**.

To play a note, press the panel keys A W S E D F T G Y H U J K (C4 up to C5) on
`/ui/`, or type `noteon 60` in the serial console on the board page. The virtual board is
silent until a note arrives. `noteoff 60` ends it.

## Test a feature before deploying

1. Change the firmware in `firmware/synth/`.
2. `make -C emulator test` to rebuild and run all scenarios. Each scenario is a timed script
   with expectations on serial output, audio level, pitch, and the screen. See
   [tests/README.md](tests/README.md) for the syntax.
3. Add a scenario in `emulator/tests/` for the new feature.
4. Try it by ear and eye with `make -C emulator run`.
5. Flash the board (see `firmware/README.md`).

One-off runs work too:

```sh
emulator/build/synth_emu --script my.txt --duration 2000 --wav out.wav --frame out.pbm
```

## What is and is not emulated

| Part | Emulated how |
|---|---|
| Firmware logic, serial commands, pots, buttons, sync | Real firmware code |
| Screen | Real `display.cpp` and U8g2, drawn into a 400x300 frame |
| Audio engine | Real `engine.cpp`; samples go to the browser or a WAV file |
| ES8311 codec and amplifier | Not emulated. `audio` and `codec` report plausible values, including the register values read from the real board |
| ADC noise, button bounce, timing jitter | Not emulated (pots and buttons are ideal) |
| Two-core scheduling | The audio task is a host thread; headless mode runs everything on one virtual clock |

Something that works here can still fail on the board for hardware reasons, such as the
amplifier enable issue found earlier. Do a final check on the board.

## Files

| Path | Role |
|---|---|
| `PROTOCOL.md` | The contract between the binary, server, pages, and tests |
| `shim/` | Host versions of `Arduino.h`, the Waveshare umbrella header, and the display driver header |
| `src/` | Emulated board (`emu_hw`), display and audio back ends, entry point |
| `server.py` | Bridge between the binary and the browser (HTTP, Server-Sent Events) |
| `web/index.html` | Virtual board page |
| `run_tests.py`, `tests/` | Headless scenario runner and scenarios |
