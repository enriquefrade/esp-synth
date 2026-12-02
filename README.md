# ESP Synth

A 4-oscillator synthesizer on the Waveshare ESP32-S3-RLCD-4.2 (4.2" reflective LCD, ESP32-S3, ES8311 codec). It plays through the onboard amplifier and speaker and is controlled by buttons, potentiometers, a sync input, a serial command set, and a browser panel.

![Speaker connection (H2)](docs/images/speaker-connection.png)

## Features

- **4 oscillators**, each with its own waveform, level, detune, glide time, and on/off state.
- **Three waveforms**: sawtooth, square, and triangle.
- **Note engine**: a key plays the oscillators in one of two modes. **Unison** (default) plays one key on all enabled oscillators. **Poly** plays up to four keys, one oscillator each. BOOT long-press switches between them. See [docs/notes.md](docs/notes.md).
- **Glide**: each oscillator slides to a new note over its own glide time, 0 to 2 s. Pot 1 sets it for the selected oscillator.
- **ADSR envelope**: one attack, decay, sustain, and release for all oscillators, set over serial.
- **Note input**: serial and the browser panel now. BLE MIDI, DIN MIDI, and CV/Gate are planned, in that order.
- **Sync**: phase reset on a rising edge (5 V input, conditioned to 3.3 V), or tempo sync, which measures the input clock for the slicer and the screen. Tempo sync does not set pitch.
- **Six effects** on the mix: low-pass filter, tremolo, vibrato, delay, phaser, and slicer. Control them over serial or in the browser panel. See [docs/effects.md](docs/effects.md).
- **Hardware controls**: two onboard buttons (KEY and BOOT) and three potentiometers. Pots use soft takeover, so switching voices does not make them jump.
- **Display**: a 400 x 300 screen with four voice tiles showing the waveform, note, glide time, detune, level, and envelope state. The header shows UNISON or POLY.
- **Serial command set** over USB, for testing and automation (`status`, `noteon`, `noteoff`, `mode`, `env`, `glide`, `wave`, `level`, `detune`, `free`, `sync`, `pots`, `audio`, `codec`, and more). Run `help` on the board.
- **Browser control panel** (`firmware/ui/index.html`) using the Web Serial API: on-screen keyboard and computer keys, voice mode, and per-voice and envelope controls.

## Hardware

- Waveshare ESP32-S3-RLCD-4.2 board (ESP32-S3-WROOM-1-N16R8, 16 MB flash, 8 MB PSRAM)
- Three 10k linear potentiometers on the P1 header (GPIO1, GPIO2, GPIO3)
- Optional sync input on GPIO17 with a 1k / 10k / 20k divider and a clamp diode
- A 4-8 ohm, about 1 W speaker on the H2 connector (PH2.0 in the schematic)

Wiring diagrams are in [docs/controls-and-sync.md](docs/controls-and-sync.md) and [docs/audio.md](docs/audio.md). The breadboard layout is in [docs/images/breadboard-layout.png](docs/images/breadboard-layout.png).

## Quick start

1. Install the Arduino ESP32 core 3.3.1 and the U8g2 library:
   ```sh
   arduino-cli core install esp32:esp32@3.3.1
   arduino-cli lib install U8g2
   ```
2. Build and upload (see [firmware/README.md](firmware/README.md) for the board options):
   ```sh
   arduino-cli compile --fqbn "esp32:esp32:esp32s3:CDCOnBoot=cdc,FlashMode=qio,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi" --libraries firmware/libraries firmware/synth
   arduino-cli upload -p /dev/cu.usbmodemXXXX --fqbn "esp32:esp32:esp32s3:CDCOnBoot=cdc,FlashMode=qio,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi" firmware/synth
   ```
3. Play a note. The board is silent until a note arrives:
   ```sh
   python3 firmware/tools/synth_cmd.py /dev/cu.usbmodemXXXX "noteon 69"
   ```
   A4 sounds on all four oscillators until you send `noteoff 69`.
4. Or open the browser panel: `cd firmware/ui && python3 -m http.server 8000`, then open http://localhost:8000 in Chrome or Edge and click **Connect board**.

Host tests (no hardware needed): `firmware/test/host/run.sh`

### Emulator (test before deploying)

The firmware also runs on your computer: same code, emulated board, screen, and audio in the browser.

```sh
make -C emulator test   # run the scripted feature tests
make -C emulator run    # virtual board at http://127.0.0.1:8080/
```

See [emulator/README.md](emulator/README.md).

## Project layout

| Path | Contents |
|---|---|
| `firmware/synth/` | Arduino sketch: engine, notes, input logic, controls, display, audio, serial commands |
| `firmware/libraries/waveshare_rlcd/` | Vendored Waveshare display and codec drivers (Apache-2.0) |
| `firmware/ui/` | Browser control panel |
| `firmware/tools/` | Serial helper script |
| `firmware/test/host/` | Host tests for the engine and logic |
| `emulator/` | Desktop emulator of the board, browser bridge, and scripted feature tests |
| `docs/` | Pinout, audio path, controls and sync wiring, note engine, diagrams, datasheets, schematics |

## Status

- Firmware builds with arduino-cli (ESP32 core 3.3.1). It uses 14% of flash and 37% of RAM (the 1 s delay buffer takes 96 KB).
- Host tests pass. Emulator scenarios pass (20 of 20), including the note engine (unison, poly, glide, envelope, mode switch, and errors).
- Effects are verified in the emulator. They are not yet on the board.
- Verified on the board: boot, codec init, serial commands, amplifier enable (GPIO46).
- Still to verify by ear: a clean sound through the speaker with the latest build.

## Next features

### Notes

- BLE MIDI note input, then DIN MIDI, then CV/Gate. See [docs/notes.md](docs/notes.md).

### Effects

The six effects are implemented: filter, tremolo, vibrato, delay, phaser, and slicer. See [docs/effects.md](docs/effects.md). Control is over serial and the browser panel. The pots control glide (pot 1), level (pot 2), and detune (pot 3) on the selected voice. Pot control of effects is a later step.

### Other ideas

- Band-limited (anti-aliased) saw and square oscillators.
- A line-out jack (needs a buffer stage and a jack; see [docs/audio.md](docs/audio.md)).
- Lock-free voice state between the main loop and the audio task.

## License

The Waveshare drivers in `firmware/libraries/waveshare_rlcd/` are Apache-2.0 (see the LICENSE file there). The rest of the project has no license yet.
