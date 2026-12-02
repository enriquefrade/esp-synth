# Effects

Six effects process the mix of the four voices. They are controlled from the serial
command set and the browser control panel. The pots keep their voice jobs (frequency,
level, detune).

Parameter names, ranges, and defaults live in one table,
[`firmware/synth/fx_params.h`](../firmware/synth/fx_params.h). This page mirrors it.

## Signal chain

```
voices (vibrato bends each voice's pitch)
  -> mix -> low-pass filter -> tremolo -> slicer -> phaser -> delay -> output
```

## Effects and parameters

All effects start **off**, with the defaults below.

| Effect | Parameter | Range | Default | Meaning |
|---|---|---|---|---|
| `filter` | `cutoff` | 20-10000 | 2000 | Low-pass cutoff in Hz |
| | `res` | 0-0.95 | 0.2 | Resonance (higher = sharper peak at the cutoff) |
| `tremolo` | `rate` | 0.1-20 | 5 | LFO speed in Hz |
| | `depth` | 0-1 | 0.5 | Volume dip at the bottom of each cycle |
| `vibrato` | `rate` | 0.1-20 | 5 | LFO speed in Hz |
| | `depth` | 0-100 | 20 | Pitch swing in cents (each way) |
| `delay` | `time` | 10-1000 | 300 | Echo time in ms |
| | `feedback` | 0-0.95 | 0.4 | Share of each echo fed back (more repeats) |
| | `mix` | 0-1 | 0.3 | Echo level added to the dry signal |
| `phaser` | `rate` | 0.05-5 | 0.5 | Sweep speed in Hz |
| | `depth` | 0-1 | 0.7 | Sweep width |
| | `feedback` | 0-0.9 | 0.5 | Notch intensity |
| `slicer` | `rate` | 0.5-32 | 4 | Slices per second (free running) |
| | `duty` | 0.05-1 | 0.5 | Open part of each slice |
| | `depth` | 0-1 | 1 | How far the closed part is muted (1 = silent) |
| | `div` | 0-16, whole | 0 | 0 = use `rate`. Above 0 = slices per beat of the tempo clock, when a clock is present |

## Serial commands

| Command | Reply | Effect |
|---|---|---|
| `fx` | one status line per effect | Show all effects |
| `fx <effect> on` / `fx <effect> off` | `OK` | Enable or bypass one effect |
| `fx off` | `OK` | Bypass all effects |
| `fx <effect> <param> <value>` | `OK` | Set a parameter (works while the effect is off, too) |

Status line format, in table order, one per effect:

```
fx filter off cutoff=2000 res=0.20
fx tremolo off rate=5.00 depth=0.50
fx vibrato off rate=5.00 depth=20
fx delay off time=300 feedback=0.40 mix=0.30
fx phaser off rate=0.50 depth=0.70 feedback=0.50
fx slicer off rate=4.00 duty=0.50 depth=1.00 div=0
```

Values use the `fmt` column of `fx_params.h`. `on` replaces `off` for enabled effects.

Errors (reply starts with `ERR`):

| Input | Reply |
|---|---|
| unknown effect | `ERR unknown effect (filter, tremolo, vibrato, delay, phaser, slicer)` |
| unknown parameter | `ERR unknown parameter for <effect> (<param list, comma separated>)` |
| out of range | `ERR <effect> <param> must be <min>-<max>` (min and max printed with `%g`) |
| non-number, or a fraction for `div` | `ERR value must be a number` / `ERR <effect> <param> must be a whole number` |
| wrong word count | `ERR usage: fx [<effect> on|off | <effect> <param> <value> | off]` |

## Screen

The header shows enabled effects by their short labels, for example `FX: FLT DLY`, or
`FX: -` when none are on.

## Notes

- High filter resonance boosts the cutoff frequency strongly. Near 0.95 the output can clip.
- The delay buffer (1 s, 96 KB) uses internal RAM. Static RAM use rose from 7% to 37% on the board.
- Effects were verified in the emulator only so far. The board has not been checked by ear.
