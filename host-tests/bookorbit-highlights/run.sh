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
  echo "SKIP bookorbit-highlights: no ArduinoJson. Build an environment or set ARDUINOJSON_DIR."
  exit 0
fi
BUILD_DIR="${TMPDIR:-/tmp}/$(basename "${CXX:-c++}")-bookorbit-highlights-tests-$(cd ../.. && pwd | cksum | cut -d' ' -f1)"
mkdir -p "$BUILD_DIR"
for unit in xmlparse xmlrole xmltok; do
  "${CC:-cc}" -O2 -w -DXML_CONTEXT_BYTES=0 -DXML_GE=0 -I../../lib/expat -c "../../lib/expat/$unit.c" -o "$BUILD_DIR/$unit.o"
done
"${CXX:-c++}" -std=c++20 -O2 -Wall -Wextra -Werror -DCONFIG_IDF_TARGET_ESP32S3=1 -DXML_CONTEXT_BYTES=0 -DXML_GE=0 \
  -Istubs -I../../test/clipping_store/stubs -I../../test/library_builder/stubs -I../../test/koreader_xpath_resolver/stubs \
  -I../../src -I../../lib/Serialization -I../../lib/Utf8 -I../../lib/KOReaderSync -I../../lib/Epub -I../../lib/LibraryIndex \
  -I../../lib/XmlParserUtils -I../../lib/expat -isystem "$JSON_DIR" test_highlights.cpp \
  ../../src/apps_local/bookorbit/BookOrbitHighlights.cpp ../../src/apps_local/bookorbit/BookOrbitQuoteFinder.cpp ../../src/apps_local/bookorbit/BookOrbitUpload.cpp ../../lib/Epub/Epub/htmlEntities.cpp ../../src/ClippingStore.cpp ../../lib/Utf8/Utf8.cpp \
  ../../lib/KOReaderSync/ChapterXPathResolver.cpp "$BUILD_DIR"/xml*.o -o "$BUILD_DIR/test_highlights"
"$BUILD_DIR/test_highlights" "$@"
