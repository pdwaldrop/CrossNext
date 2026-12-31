#!/bin/sh
# Needs ArduinoJson from a built PlatformIO environment or ARDUINOJSON_DIR.
set -eu
cd "$(dirname "$0")"
JSON_DIR="${ARDUINOJSON_DIR:-}"
if [ -z "$JSON_DIR" ]; then
  for candidate in ../../.pio/libdeps/*/ArduinoJson/src; do
    if [ -d "$candidate" ]; then JSON_DIR="$candidate"; break; fi
  done
fi
if [ -z "$JSON_DIR" ]; then
  echo "SKIP online-lookup: no ArduinoJson. Build an environment or set ARDUINOJSON_DIR."
  exit 0
fi
BUILD_DIR="${TMPDIR:-/tmp}/$(basename "${CXX:-c++}")-online-lookup-tests-$(cd ../.. && pwd | cksum | cut -d' ' -f1)"
mkdir -p "$BUILD_DIR"
"${CXX:-c++}" -std=c++20 -O2 -Wall -Wextra -Werror -Wno-array-bounds -I../../src -I../../lib/LibraryIndex -I../../lib/Utf8 -isystem "$JSON_DIR" test.cpp \
  ../../src/apps_local/lookup/OnlineLookup.cpp ../../lib/LibraryIndex/LibraryText.cpp ../../lib/Utf8/*.cpp -o "$BUILD_DIR/test"
"$BUILD_DIR/test"
