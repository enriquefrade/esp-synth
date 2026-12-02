# Emulator protocol

Contract between the emulator binary (`synth_emu`), the bridge server (`server.py`), the
web page (`web/index.html`), the control panel (`firmware/ui/index.html`), and the test
runner (`run_tests.py`). All pieces must follow this file exactly.

`synth_emu` compiles the real firmware sources (`firmware/synth/*.ino/*.cpp`) against host
shims, so serial commands and their replies are identical to the board
(see `firmware/README.md`, or send `help`).

## Binary: `emulator/build/synth_emu`

### Realtime mode (default)

Runs on the wall clock, like the board.

| Channel | Direction | Format |
|---|---|---|
| stdin | into firmware | Serial input. Text lines ending in `\n`. |
| stdout | from firmware | Serial output. Text lines ending in `\n`. Flushed after every write. |
| `--audio-fd N` | from emulator | Raw PCM, signed 16-bit little-endian, mono, 24000 Hz. Written continuously in blocks of 256 samples (512 bytes), paced in real time. |
| `--frame-fd N` | from emulator | One message per display refresh: 4 ASCII bytes `FRAM`, then 15000 bytes of pixels. |
| `--hw-fd N` | into emulator | Hardware event lines (see below). |

Frame pixels: 400 x 300, 1 bit per pixel, row-major, 50 bytes per row (top row first),
the most significant bit is the leftmost pixel, bit = 1 means a dark (ink) pixel.
This is the same packing as the body of a binary PBM (P4) file.

The process runs until it is killed or stdin is closed.

### Hardware event lines

Used on `--hw-fd` (realtime) and after `!` in scripts (headless).

| Line | Meaning |
|---|---|
| `pot <1-3> <0-4095>` | Set the raw ADC value of pot 1 (GPIO1), 2 (GPIO2) or 3 (GPIO3). Default 2048. |
| `key down` / `key up` | Press / release the KEY button (GPIO18). |
| `boot down` / `boot up` | Press / release the BOOT button (GPIO0). |
| `sync` | One rising edge on the sync input (GPIO17). |
| `clock <bpm>` | Start a pulse generator on the sync input, one rising edge per beat. `clock 0` stops it. |

Unknown lines are ignored and reported on stderr.

### Headless mode

Runs on a virtual clock as fast as possible. Used by tests.

```
synth_emu --script FILE --duration MS [--wav PATH] [--frame PATH]
```

- `--script FILE`: timed events, one per line:
  - `@<ms> <serial command>`: send this serial line at virtual time `<ms>`.
  - `@<ms> !<hardware event>`: apply a hardware event (table above) at `<ms>`.
  - `@<ms> !frame <path>`: write the current display as a PBM P4 file at `<ms>`.
  - Blank lines and lines starting with `#` are ignored (the test runner reads `#expect...` lines).
  - Events with equal times run in file order.
- `--duration MS`: total virtual time to run.
- `--wav PATH`: write all rendered audio as a WAV file (PCM 16-bit, mono, 24000 Hz). Sample `n` is at virtual time `n / 24` ms.
- `--frame PATH`: write the final display as a PBM P4 file.
- stdout: serial output, as in realtime mode.
- Exit code 0 on success, 2 on bad arguments or an unreadable script.

## Bridge server: `emulator/server.py`

`python3 emulator/server.py [--port 8080] [--bin emulator/build/synth_emu]`

Starts `synth_emu` in realtime mode with pipes for audio, frames and hardware events,
and serves HTTP on `127.0.0.1:<port>`. Python standard library only.

| Method and path | Behaviour |
|---|---|
| `GET /` | `emulator/web/index.html` |
| `GET /ui/` | `firmware/ui/index.html` (the control panel) |
| `POST /serial` | Request body is one or more text lines; each is written to the emulator's stdin (a trailing `\n` is added if missing). Reply `204`. |
| `GET /serial/events` | Server-Sent Events. One event per serial output line: `data: <line>`. |
| `GET /frame/events` | Server-Sent Events. One event per frame: `data: <base64 of the 15000 pixel bytes>`. The latest frame is sent immediately on connect. |
| `GET /audio` | Streaming `application/octet-stream` of raw PCM (format above). Each client gets its own copy starting from "now". A client that falls more than 1 s behind is dropped. |
| `POST /hw` | Request body is one hardware event line, forwarded to the emulator. Reply `204`. |
| `GET /status` | JSON: `{"emulator": true, "running": <bool>, "pid": <int>}` |
