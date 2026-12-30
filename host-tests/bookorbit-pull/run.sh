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
  echo "SKIP bookorbit-pull: no ArduinoJson. Build an environment or set ARDUINOJSON_DIR."
  exit 0
fi
BUILD_DIR="${TMPDIR:-/tmp}/$(basename "${CXX:-c++}")-bookorbit-pull-tests-$(cd ../.. && pwd | cksum | cut -d' ' -f1)"
mkdir -p "$BUILD_DIR"
"${CXX:-c++}" -std=c++20 -O2 -Wall -Wextra -Werror -I../reading-suite/stubs -I../../lib/Memory -I../../lib/Serialization -I../../src -I../reading-cloud/stubs \
  -isystem "$JSON_DIR" test_pull.cpp ../../src/apps_local/bookorbit/BookOrbitStats.cpp \
  ../../src/apps_local/bookorbit/BookOrbitUpload.cpp ../../src/apps_local/bookorbit/BookOrbitStatsPull.cpp \
  ../../src/apps_local/reading/ReadingStatsElsewhere.cpp ../../src/apps_local/reading/ReadingStatsCore.cpp ../../src/apps_local/reading/ReadingStatsStore.cpp \
  ../../src/util/ReadingTimeMemo.cpp -o "$BUILD_DIR/test_pull"
"$BUILD_DIR/test_pull"
