#!/usr/bin/env python3
"""Headless test runner for synth_emu.

Each emulator/tests/*.txt file is a scenario: `@<ms> ...` events (see
emulator/PROTOCOL.md), a `#duration <ms>` line, and `#expect-*` lines that are
checked against the serial output, the rendered WAV audio and the final frame.
See emulator/tests/README.md for the expectation syntax.

Usage:
    python3 emulator/run_tests.py [--bin PATH] [-k SUBSTRING] [-v]
"""

import argparse
import math
import os
import re
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

EMU_DIR = Path(__file__).resolve().parent
REPO_ROOT = EMU_DIR.parent
DEFAULT_BIN = REPO_ROOT / "emulator" / "build" / "synth_emu"
TESTS_DIR = EMU_DIR / "tests"

SAMPLE_RATE = 24000
SAMPLES_PER_MS = SAMPLE_RATE / 1000.0
FRAME_W, FRAME_H = 400, 300
FRAME_BYTES = FRAME_W // 8 * FRAME_H  # 15000

DEFAULT_DURATION_MS = 2000
TIMEOUT_S = 60
DEFAULT_LOUD_RMS = 0.02
DEFAULT_SILENCE_RMS = 0.001
DEFAULT_FREQ_TOL_PCT = 3.0

DIRECTIVE_RE = re.compile(r"#(duration|expect-[a-z-]+)(?:\s+(.*))?$")
POPCOUNT = [bin(i).count("1") for i in range(256)]


class CheckError(Exception):
    """A check cannot be evaluated (no audio, window out of range, ...)."""


class TestResult:
    def __init__(self, name):
        self.name = name
        self.n_checks = 0
        self.failures = []
        self.stdout = ""
        self.stderr = ""

    @property
    def passed(self):
        return not self.failures


# ---- Scenario parsing -------------------------------------------------------

def parse_window(a, b):
    start, end = float(a), float(b)
    if start < 0 or end <= start:
        raise ValueError("window needs 0 <= start_ms < end_ms")
    return start, end


def parse_scenario(path):
    """Returns (duration_ms, checks, errors). Each check is a dict with a 'kind'."""
    duration_ms = DEFAULT_DURATION_MS
    checks = []
    errors = []
    for lineno, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.strip()
        m = DIRECTIVE_RE.match(line)
        if not m:
            continue
        kind, rest = m.group(1), (m.group(2) or "").strip()
        base = {"kind": kind, "line": lineno, "label": line}
        try:
            if kind == "duration":
                value = int(rest)
                if value <= 0:
                    raise ValueError("duration must be positive")
                duration_ms = value
            elif kind in ("expect-serial", "expect-no-serial"):
                if not rest:
                    raise ValueError("missing regex")
                base["regex"] = re.compile(rest)
                checks.append(base)
            elif kind in ("expect-loud", "expect-silence"):
                parts = rest.split()
                if len(parts) not in (2, 3):
                    raise ValueError("usage: start_ms end_ms [rms]")
                base["start"], base["end"] = parse_window(parts[0], parts[1])
                default = DEFAULT_LOUD_RMS if kind == "expect-loud" else DEFAULT_SILENCE_RMS
                base["rms"] = float(parts[2]) if len(parts) == 3 else default
                checks.append(base)
            elif kind == "expect-freq":
                parts = rest.split()
                if len(parts) not in (3, 4):
                    raise ValueError("usage: start_ms end_ms hz [tolerance_pct]")
                base["start"], base["end"] = parse_window(parts[0], parts[1])
                base["hz"] = float(parts[2])
                if base["hz"] <= 0:
                    raise ValueError("hz must be positive")
                base["tol"] = float(parts[3]) if len(parts) == 4 else DEFAULT_FREQ_TOL_PCT
                checks.append(base)
            elif kind == "expect-frame-ink":
                parts = rest.split()
                if len(parts) != 1:
                    raise ValueError("usage: min_pixels")
                base["min"] = int(parts[0])
                checks.append(base)
            else:
                raise ValueError("unknown expectation")
        except (ValueError, re.error) as exc:
            errors.append(f"line {lineno}: {line}: {exc}")
    return duration_ms, checks, errors


# ---- Output analysis --------------------------------------------------------

def read_wav(path):
    """Returns mono samples normalised to -1..1."""
    with wave.open(str(path), "rb") as w:
        fmt = (w.getnchannels(), w.getsampwidth(), w.getframerate())
        if fmt != (1, 2, SAMPLE_RATE):
            raise ValueError(f"unexpected WAV format {fmt}, want (1, 2, {SAMPLE_RATE})")
        n = w.getnframes()
        raw = w.readframes(n)
    values = struct.unpack("<%dh" % n, raw)
    return [v / 32768.0 for v in values]


def read_pbm_ink(path):
    """Counts dark pixels (bit 1) in a 400x300 binary PBM (P4)."""
    data = Path(path).read_bytes()
    fields = []
    pos = 0
    while len(fields) < 3:
        while pos < len(data) and data[pos] in b" \t\r\n":
            pos += 1
        if pos < len(data) and data[pos] == ord("#"):
            while pos < len(data) and data[pos] not in b"\r\n":
                pos += 1
            continue
        start = pos
        while pos < len(data) and data[pos] not in b" \t\r\n":
            pos += 1
        if start == pos:
            raise ValueError("truncated PBM header")
        fields.append(data[start:pos])
    pos += 1  # exactly one whitespace byte separates the header from the raster
    if fields[0] != b"P4":
        raise ValueError(f"not a PBM P4 file (magic {fields[0]!r})")
    w, h = int(fields[1]), int(fields[2])
    if (w, h) != (FRAME_W, FRAME_H):
        raise ValueError(f"frame is {w}x{h}, want {FRAME_W}x{FRAME_H}")
    body = data[pos:pos + FRAME_BYTES]
    if len(body) != FRAME_BYTES:
        raise ValueError(f"frame body is {len(body)} bytes, want {FRAME_BYTES}")
    return sum(POPCOUNT[b] for b in body)


def rms(seg):
    return math.sqrt(sum(x * x for x in seg) / len(seg))


def estimate_freq(seg):
    """Fundamental from rising zero crossings of the mean-subtracted window."""
    if len(seg) < 2:
        return 0.0
    mean = sum(seg) / len(seg)
    count = 0
    prev = seg[0] - mean
    for x in seg[1:]:
        cur = x - mean
        if prev < 0 <= cur:
            count += 1
        prev = cur
    return count * SAMPLE_RATE / len(seg)


class RunContext:
    def __init__(self, lines, samples, audio_error, frame_path):
        self.lines = lines
        self.samples = samples
        self.audio_error = audio_error
        self.frame_path = frame_path
        self._ink = None

    def window(self, start_ms, end_ms):
        if self.samples is None:
            raise CheckError(self.audio_error or "no audio output (WAV not written)")
        i0 = round(start_ms * SAMPLES_PER_MS)
        i1 = round(end_ms * SAMPLES_PER_MS)
        if i1 > len(self.samples):
            rendered = len(self.samples) / SAMPLES_PER_MS
            raise CheckError(f"window ends at {end_ms:g} ms but only {rendered:g} ms was rendered")
        return self.samples[i0:i1]

    def ink(self):
        if self._ink is None:
            if self.frame_path is None or not self.frame_path.exists():
                raise CheckError("no frame output (PBM not written)")
            self._ink = read_pbm_ink(self.frame_path)
        return self._ink


def evaluate(check, ctx):
    """Returns None if the check passes, otherwise a reason string."""
    kind = check["kind"]

    if kind in ("expect-serial", "expect-no-serial"):
        hits = [l for l in ctx.lines if check["regex"].search(l)]
        if kind == "expect-serial":
            if hits:
                return None
            return f"no stdout line matches /{check['regex'].pattern}/ ({len(ctx.lines)} lines of output)"
        if hits:
            return f'stdout line matches /{check["regex"].pattern}/: "{hits[0]}"'
        return None

    if kind == "expect-frame-ink":
        ink = ctx.ink()
        if ink >= check["min"]:
            return None
        return f"{ink} dark pixels, expected at least {check['min']}"

    seg = ctx.window(check["start"], check["end"])

    if kind == "expect-loud":
        value = rms(seg)
        if value >= check["rms"]:
            return None
        return f"RMS {value:.4f}, expected >= {check['rms']:g}"

    if kind == "expect-silence":
        value = rms(seg)
        if value <= check["rms"]:
            return None
        return f"RMS {value:.4f}, expected <= {check['rms']:g}"

    if kind == "expect-freq":
        measured = estimate_freq(seg)
        hz, tol = check["hz"], check["tol"]
        dev = abs(measured - hz) / hz * 100.0
        if dev <= tol:
            return None
        return (f"measured {measured:.2f} Hz, expected {hz:g} Hz +/-{tol:g}% "
                f"(off by {dev:.1f}%)")

    return f"unknown expectation kind {kind}"


# ---- Running ----------------------------------------------------------------

def load_samples(wav_path):
    """Returns (samples, error). Samples is None if the WAV is missing or bad."""
    if not wav_path.exists():
        return None, None
    try:
        return read_wav(wav_path), None
    except Exception as exc:  # wave.Error, struct.error, ValueError, ...
        return None, f"could not read WAV output: {exc}"


def run_test(path, bin_path):
    result = TestResult(path.stem)
    duration_ms, checks, errors = parse_scenario(path)
    result.n_checks = len(checks)
    if errors:
        result.failures = [f"malformed scenario: {e}" for e in errors]
        return result

    with tempfile.TemporaryDirectory(prefix="synth-test-") as tmp:
        wav_path = Path(tmp) / "out.wav"
        frame_path = Path(tmp) / "frame.pbm"
        cmd = [str(bin_path), "--script", str(path), "--duration", str(duration_ms),
               "--wav", str(wav_path), "--frame", str(frame_path)]
        try:
            proc = subprocess.run(cmd, capture_output=True, text=True,
                                  encoding="utf-8", errors="replace", timeout=TIMEOUT_S)
        except subprocess.TimeoutExpired:
            result.failures.append(f"emulator did not finish within {TIMEOUT_S} s")
            return result
        except OSError as exc:
            result.failures.append(f"could not start emulator: {exc}")
            return result

        result.stdout = proc.stdout or ""
        result.stderr = proc.stderr or ""
        if proc.returncode != 0:
            tail = [l for l in result.stderr.splitlines() if l.strip()][-5:]
            msg = f"emulator exited with code {proc.returncode}"
            if tail:
                msg += ": " + " | ".join(tail)
            result.failures.append(msg)
            return result

        samples, audio_error = load_samples(wav_path)
        frame = frame_path if frame_path.exists() else None
        ctx = RunContext(result.stdout.splitlines(), samples, audio_error, frame)

        for check in checks:
            try:
                reason = evaluate(check, ctx)
            except CheckError as exc:
                reason = str(exc)
            except Exception as exc:
                reason = f"error: {exc}"
            if reason:
                result.failures.append(f"line {check['line']}: {check['label']}: {reason}")
    return result


def main(argv=None):
    ap = argparse.ArgumentParser(description="Run headless synth_emu test scenarios.")
    ap.add_argument("--bin", default=str(DEFAULT_BIN),
                    help=f"path to synth_emu (default: {DEFAULT_BIN})")
    ap.add_argument("-k", dest="filter", metavar="SUBSTRING",
                    help="only run tests whose name contains SUBSTRING")
    ap.add_argument("-v", "--verbose", action="store_true",
                    help="print the emulator's stdout (and stderr) for failing tests")
    args = ap.parse_args(argv)

    bin_path = Path(args.bin).expanduser()
    if not bin_path.is_file() or not os.access(bin_path, os.X_OK):
        print(f"error: emulator binary not found or not executable: {bin_path}", file=sys.stderr)
        print("build synth_emu first, or point to it with --bin PATH", file=sys.stderr)
        return 2
    bin_path = bin_path.resolve()

    if not TESTS_DIR.is_dir():
        print(f"error: test directory not found: {TESTS_DIR}", file=sys.stderr)
        return 2

    tests = sorted(TESTS_DIR.glob("*.txt"))
    if args.filter:
        tests = [t for t in tests if args.filter in t.stem]
    if not tests:
        print("error: no tests selected", file=sys.stderr)
        return 1

    passed = failed = 0
    for path in tests:
        result = run_test(path, bin_path)
        if result.passed:
            passed += 1
            print(f"PASS  {result.name}  ({result.n_checks} checks)")
        else:
            failed += 1
            print(f"FAIL  {result.name}  ({result.n_checks} checks)")
            for failure in result.failures:
                print(f"      - {failure}")
            if args.verbose:
                print("      --- emulator stdout ---")
                for line in result.stdout.splitlines():
                    print(f"      | {line}")
                if result.stderr.strip():
                    print("      --- emulator stderr ---")
                    for line in result.stderr.splitlines():
                        print(f"      | {line}")

    print(f"\n{passed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
