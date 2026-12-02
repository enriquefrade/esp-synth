# Firmware

4-oscillator synth for the ESP32-S3-RLCD-4.2. Arduino framework (ESP32 core 3.3.x).

## Layout

| Path | What it is |
|---|---|
| `synth/synth.ino` | Main sketch: button handling, pot takeover, note routing, UI state, loop |
| `synth/engine.{h,cpp}` | Oscillators (saw, square, triangle), glide, envelope, and mixing. No Arduino deps. |
| `synth/notes.{h,cpp}` | Unison note stack and poly voice allocator. No Arduino deps. See [docs/notes.md](../docs/notes.md). |
| `synth/env_params.h` | Envelope, glide, and note-range tables shared by the parser and the engine |
| `synth/cmd.{h,cpp}` | Serial command parser. No Arduino deps. |
| `synth/logic.h` | Button gestures, pot filter, pot mappings, clock tracker. No Arduino deps. |
| `synth/controls.{h,cpp}` | Pins, ADC reads, sync interrupt |
| `synth/display.{h,cpp}` | 400 x 300 screen layout (U8g2 on the ST7305 driver) |
| `synth/audio.{h,cpp}` | ES8311 codec setup and the audio task |
| `synth/config.h` | Pin map and audio constants (see `docs/pinout.md`) |
| `libraries/waveshare_rlcd/` | Vendored Waveshare display and codec drivers (Apache-2.0, see its `LICENSE`) |
| `test/host/` | Host tests for the engine and logic. Run `test/host/run.sh`. |

## Controls

| Input | Action |
|---|---|
| KEY tap | Select next oscillator |
| KEY hold | Toggle selected oscillator on/off |
| BOOT tap | Cycle waveform (saw, square, triangle) |
| BOOT hold | Toggle voice mode: unison or poly. Switching releases held notes. |
| KEY held + BOOT tap | Toggle sync mode: phase reset or tempo |
| Pot 1 (GPIO1) | Glide time of the selected oscillator, 0 to 2 s. Pot 1 does not set pitch. |
| Pot 2 (GPIO2) | Level |
| Pot 3 (GPIO3) | Detune, -50 to +50 cents |

Pots use soft takeover. After you select an oscillator, a pot only controls it once it moves away from the stored value.

The board is silent until a note arrives. Notes come from serial (`noteon`) and the browser panel. BLE MIDI, DIN MIDI, and CV/Gate are planned.

Sync input (GPIO17): rising edges reset oscillator phases (phase mode) or set the clock for tempo mode. Tempo mode measures the clock for the slicer and the screen. It does not set pitch.

### Notes (serial)

Full reply and error formats: [docs/notes.md](../docs/notes.md).

| Command | Effect |
|---|---|
| `noteon <note> [velocity]` | Key down. Note 0-127, velocity 1-127 (default 100). |
| `noteoff <note>` | Key up. |
| `panic` | All notes off now, held keys cleared. |
| `mode unison` / `mode poly` | Voice mode. Switching releases all notes. |
| `env` / `env <param> <value>` | Show or set the envelope: `attack` and `decay` (ms), `sustain` (0-1), `release` (ms). |
| `glide <v> <ms>` | Glide time of oscillator 1-4, 0-2000 ms. Overrides pot 1. |

Example: `noteon 60`, then `noteoff 60`.

### Effects (serial)

Six effects run on the mix: `filter`, `tremolo`, `vibrato`, `delay`, `phaser`, `slicer`. All start off. Full parameter table and reply formats: [docs/effects.md](../docs/effects.md).

| Command | Effect |
|---|---|
| `fx` | Show all effects and their parameters |
| `fx <effect> on` / `fx <effect> off` | Enable or bypass one effect |
| `fx off` | Bypass all effects |
| `fx <effect> <param> <value>` | Set a parameter (works while the effect is off) |

Example: `fx filter cutoff 800`, then `fx filter on`.

## Build

Requires `arduino-cli` and the ESP32 core:

```sh
arduino-cli core install esp32:esp32@3.3.1
arduino-cli lib install U8g2
```

Compile (board options match the Waveshare Arduino setup: 16 MB flash, OPI PSRAM, USB CDC on boot):

```sh
arduino-cli compile --fqbn "esp32:esp32:esp32s3:CDCOnBoot=cdc,FlashMode=qio,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi" \
  --libraries firmware/libraries firmware/synth
```

Upload (replace the port):

```sh
arduino-cli upload -p /dev/cu.usbmodemXXXX --fqbn "esp32:esp32:esp32s3:CDCOnBoot=cdc,FlashMode=qio,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi" firmware/synth
```

Host tests (no hardware):

```sh
firmware/test/host/run.sh
```

## Known limits (v1)

- Saw and square are naive (not band-limited). They alias above a few kHz at 24 kHz sample rate.
- Pot and voice state are shared between the main loop and the audio task without a lock. Single 32-bit and float writes are used, so a glitch is at worst one block of audio.
- Build verified with arduino-cli 1.6.0, ESP32 core 3.3.1 (compiles cleanly, 14% of flash, 7% of RAM).
- Hardware not yet tested: display, codec, sync, and buttons have not been run on the board.

## Browser UI

`ui/index.html` is a single-file control panel that talks to the board over USB serial (Web Serial API).

1. Serve the folder (Web Serial needs localhost or https):
   ```sh
   cd firmware/ui && python3 -m http.server 8000
   ```
2. Open http://localhost:8000 in Chrome or Edge (Safari and Firefox do not support Web Serial).
3. Click **Connect board** and pick the board's USB port.

What it does:
- On-screen keyboard and computer keys (A W S E D F T G Y H U J K, starting at C4), sent as `noteon` and `noteoff`. Up to 4 notes at once. In poly mode, notes go to free voices, and the oldest note is stolen when all four are busy. In unison mode, one key plays all enabled oscillators.
- Global: voice mode (unison or poly), sync mode, the envelope, read status, clear all overrides, all voices off.
- Per voice: on/off, waveform, level, detune, glide, and "Free" to give control back to the pots.

The Effects section sets and switches the six effects. See [docs/effects.md](../docs/effects.md).
