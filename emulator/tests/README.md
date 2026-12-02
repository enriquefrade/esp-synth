# Emulator tests

Headless scenarios for `synth_emu`. Each `*.txt` file here is one test. The runner
(`emulator/run_tests.py`) runs the binary in headless mode, then checks the expectations in
the file against the serial output, the rendered audio and the final display.

## Run

```sh
python3 emulator/run_tests.py                  # all tests
python3 emulator/run_tests.py -k boot          # only tests whose name contains "boot"
python3 emulator/run_tests.py -v               # print emulator stdout for failing tests
python3 emulator/run_tests.py --bin PATH       # use another binary
```

The default binary is `emulator/build/synth_emu`. Exit code is 0 when all tests pass,
1 when any test fails (or no test was selected), and 2 when the binary is missing.

## Scenario format

```
# Purpose: one line saying what this checks.
#duration 2000
@0 status
@500 !key down
@1300 !key up
#expect-serial ^v1 on\s
#expect-loud 200 1000
```

- `@<ms> <serial command>` and `@<ms> !<hardware event>` are the timed events, as in
  `emulator/PROTOCOL.md`. The runner passes the file to the binary unchanged.
- `#duration <ms>` sets the virtual run length (default 2000).
- Lines starting with `#` that are not listed below are plain comments.

## Expectations

Times are in milliseconds. The window `[start, end)` maps to samples `start*24 .. end*24`
at 24000 Hz.

| Expectation | Passes when |
|---|---|
| `#expect-serial <regex>` | some stdout line matches the regex (`re.search`) |
| `#expect-no-serial <regex>` | no stdout line matches the regex |
| `#expect-loud <start> <end> [min_rms]` | RMS of the window >= `min_rms` (default 0.02) |
| `#expect-silence <start> <end> [max_rms]` | RMS of the window <= `max_rms` (default 0.001) |
| `#expect-freq <start> <end> <hz> [tol_pct]` | frequency from rising zero crossings is within `tol_pct` of `hz` (default 3) |
| `#expect-frame-ink <min_pixels>` | the final frame has at least `min_pixels` dark pixels |

RMS is over samples normalised to -1..1. The frequency is the count of rising zero
crossings (after subtracting the window mean) divided by the window length.

Failures show the measured value next to the expected one, with the line number of the
expectation.

## Add a test

1. Create `emulator/tests/<name>.txt` with a `# Purpose:` line and a `#duration` line.
2. Add the events, then one or more `#expect-*` lines.
3. Run `python3 emulator/run_tests.py -k <name> -v` and check that it passes for the
   right reason.

Keep each file focused on one behaviour. Leave a gap of about 50 ms after a command
before the window that checks its effect, so the change has time to land.
