#!/usr/bin/env bash
# Builds and runs the host tests for the synth engine, notes and input logic.
# Exits non-zero if any suite fails to build or fails a check.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
FW="$(cd "$HERE/../.." && pwd)"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT

CXXFLAGS=(-std=c++17 -Wall -Wextra -Werror -I "$FW/synth")

# build_and_run <name> <source files...>
build_and_run() {
  local name="$1"
  shift
  c++ "${CXXFLAGS[@]}" "$@" -o "$OUT/$name"
  "$OUT/$name"
}

build_and_run test_engine_logic \
  "$FW/synth/engine.cpp" \
  "$FW/synth/cmd.cpp" \
  "$FW/synth/fx.cpp" \
  "$FW/synth/notes.cpp" \
  "$HERE/test_engine_logic.cpp"

build_and_run test_notes \
  "$FW/synth/engine.cpp" \
  "$FW/synth/fx.cpp" \
  "$FW/synth/notes.cpp" \
  "$HERE/test_notes.cpp"

build_and_run test_fx \
  "$FW/synth/fx.cpp" \
  "$FW/synth/notes.cpp" \
  "$HERE/test_fx.cpp"
