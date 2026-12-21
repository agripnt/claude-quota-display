#!/usr/bin/env bash
# Build and run the host tests for components/claude_quota/core.cpp.
# Needs ArduinoJson 7 headers: set ARDUINOJSON_DIR, or run `esphome compile`
# once so the copy ESPHome downloads can be found under .esphome/.
set -euo pipefail
cd "$(dirname "$0")/.."
dir="${ARDUINOJSON_DIR:-}"
if [[ -z "$dir" ]]; then
  hdr=$(find .esphome -name ArduinoJson.h -path '*src*' 2>/dev/null | head -1 || true)
  [[ -n "$hdr" ]] || { echo "ArduinoJson.h not found; set ARDUINOJSON_DIR" >&2; exit 2; }
  dir=$(dirname "$hdr")
fi
${CXX:-c++} -std=c++17 -Wall -Wextra -O1 -fsanitize=address,undefined -I"$dir" \
  tests/host_test.cpp components/claude_quota/core.cpp -o tests/host_test
./tests/host_test
