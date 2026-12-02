# Notes, voice modes, glide and envelope

Pitch comes from **note input** (serial and the browser keyboard today; BLE MIDI, DIN MIDI
and CV/Gate later). The pots no longer set pitch.

Shared tables: [`firmware/synth/env_params.h`](../firmware/synth/env_params.h) (envelope,
glide and note ranges).

## Voice modes

| Mode | Behaviour |
|---|---|
| `unison` (default) | One key plays **all enabled oscillators** at the same note. Each oscillator glides to the note at its own glide time and keeps its own detune, waveform and level. |
| `poly` | Each key plays **one enabled oscillator**, up to four notes at once. |

Switch modes with:

- the `mode unison` / `mode poly` serial command,
- the browser panel,
- **BOOT long-press** on the board (this used to toggle the notes/Hz pitch mode, which no longer exists).

Switching modes releases all notes.

### Unison: last-note priority, legato

- The board keeps a list of held keys (up to 16). The **most recent** held key sounds.
- The first key (no other key held) starts the envelopes (attack).
- A key pressed while others are held glides to the new note **without** restarting the envelopes (legato). The level keeps the first key's velocity.
- Releasing the sounding key glides back to the most recent key still held, without restarting the envelopes. Releasing the last held key starts the release.

### Poly: voice allocation

- A new key goes to an enabled oscillator chosen in this order: an idle one (silent), then the one that has been releasing the longest, then the oldest held one (stolen).
- Pressing a key that is already sounding reuses its oscillator.
- The oscillator glides from its previous pitch to the new note at its own glide time (0 = jump).
- Releasing a key releases its oscillator.

### Both modes

- Disabled oscillators (`off <v>`, KEY long-press) never sound and are never chosen in poly mode.
- In unison, an oscillator switched on while a key is held joins that note at once.
- Velocity scales the oscillator's output linearly: `velocity / 127`.
- `detune` still offsets each oscillator by up to +-50 cents.
- `freq <v> <hz>` and `note <v> <midi>` still exist as test overrides: the oscillator ignores incoming pitches and plays that pitch, but it still needs a key to sound (the envelope gates it). `free <v>` clears overrides.

## Glide (pot 1)

- Each oscillator has its own glide time, **0 to 2000 ms**, constant time: every slide takes the set time whatever the interval.
- Pot 1 sets the glide time of the selected oscillator. The curve is `ms = 2000 * (raw/4095)^2`, so short times are easy to set; under 5 ms counts as 0 (no glide). Pot pickup works as before.
- `glide <v> <ms>` sets it from serial (an override of pot 1, cleared by `free <v>` or by moving pot 1).
- Glide is in pitch (exponential), so it sounds even across octaves.
- Default glide is 0 ms.

## Envelope (ADSR)

One set of parameters for all oscillators; each oscillator runs its own envelope.

| Parameter | Range | Default | Meaning |
|---|---|---|---|
| `attack` | 0-5000 ms | 5 | Time from the current level to full level after note on |
| `decay` | 0-5000 ms | 200 | Time from full level down to the sustain level |
| `sustain` | 0-1 | 0.7 | Level held while the key is down |
| `release` | 0-5000 ms | 300 | Time from the current level to silence after note off |

All segments are linear. A segment time of 0 jumps straight to its end.
Parameter changes apply from the next segment on.

## Sync

- Phase mode: unchanged (each rising edge on GPIO17 restarts every oscillator's phase).
- Tempo mode: measures the clock for the slicer's `div` and the screen. It **no longer sets pitch**.

## Serial commands

| Command | Reply | Meaning |
|---|---|---|
| `noteon <note> [velocity]` | `OK` | Key down. Note 0-127, velocity 1-127 (default 100). |
| `noteoff <note>` | `OK` | Key up. |
| `panic` | `OK` | All notes off immediately (envelopes jump to silence), held keys cleared. |
| `mode unison` / `mode poly` | `OK` | Voice mode. |
| `env` | one status line | Show the envelope. |
| `env <param> <value>` | `OK` | Set an envelope parameter. |
| `glide <v> <ms>` | `OK` | Glide time of oscillator 1-4, 0-2000 ms. |

The old `pitch notes|hz` command is removed (it now replies `ERR unknown command (try: help)`).

Status lines:

```
env attack=5 decay=200 sustain=0.70 release=300
selected=1 sync=phase mode=unison clock=0.00Hz
v1 on  SAW hz=261.63 level=0.50 detune=+0c glide=0ms note=C4 env=sustain
```

- In the voice line, `hz` is the oscillator's current (gliding) frequency, `note` is the note it is playing or `--`, and `env` is one of `idle`, `attack`, `decay`, `sustain`, `release`. Override tags such as ` [freq ovr]` follow at the end, as before. A glide override adds ` [glide ovr]`.

Errors (reply starts with `ERR`):

| Input | Reply |
|---|---|
| `noteon` / `noteoff` with a missing or extra argument | `ERR usage: noteon <note 0-127> [velocity 1-127]` / `ERR usage: noteoff <note 0-127>` |
| note out of range or not whole | `ERR note must be 0-127` |
| velocity out of range or not whole | `ERR velocity must be 1-127` |
| bad mode | `ERR mode must be unison or poly` |
| unknown envelope parameter | `ERR unknown envelope parameter (attack, decay, sustain, release)` |
| envelope value out of range | `ERR env <param> must be <min>-<max>` (`%g`) |
| `env` with a wrong word count | `ERR usage: env [<param> <value>]` |
| glide out of range | `ERR glide must be 0-2000 ms` |
| non-number values for `env` or `glide` | `ERR value must be a number` |
| non-number note or velocity | the note / velocity range error above |

## Boot state

- Mode `unison`, all four oscillators enabled (SAW, SQR, TRI, SAW), level 0.5, detune 0, glide 0.
- Silent until a note arrives.

## Screen

- Header right side: `UNISON` or `POLY` (replaces `PITCH: NOTE`).
- Each tile: the note it is playing (or `--`), the glide time, and a small filled square next to the enabled dot while its envelope is not idle.
- Footer: `KEY sel/on-off  BOOT wave  hold BOOT mode  KEY+BOOT sync`.
