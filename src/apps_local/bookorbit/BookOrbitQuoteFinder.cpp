#include "BookOrbitQuoteFinder.h"

#include <Epub.h>
#include <Epub/VisibleTextUtils.h>
#include <Epub/htmlEntities.h>
#include <HalMemory.h>
#include <Logging.h>
#include <Memory.h>
#include <Print.h>
#include <XmlParserUtils.h>
#include <expat.h>

#include <algorithm>
#include <charconv>
#include <cstring>
#include <string>
#include <vector>

namespace bookorbit {
namespace {

constexpr std::string_view FRAGMENT = "/body/DocFragment";

int takeIndex(std::string_view& text) {
  if (!text.starts_with('[')) return 1;
  int index = 0;
  const auto parsed = std::from_chars(text.data() + 1, text.data() + text.size(), index);
  if (parsed.ec != std::errc{} || parsed.ptr == text.data() + text.size() || *parsed.ptr != ']') return 0;
  text.remove_prefix(parsed.ptr + 1 - text.data());
  return index;
}

void appendStep(std::string& path, std::string_view name, int index) {
  path.append("/").append(name).append("[").append(std::to_string(index)).append("]");
}

struct Place {
  std::string path;
  int textNode = 0;
  size_t offset = 0;
  size_t hint = 0;
  bool counting = false;
  bool afterSpace = false;
};

Place parsePlace(std::string_view text) {
  Place place;
  if (!text.starts_with(FRAGMENT)) return place;
  text.remove_prefix(FRAGMENT.size());
  takeIndex(text);
  bool body = true;
  while (text.starts_with('/')) {
    text.remove_prefix(1);
    const auto name = text.substr(0, text.find_first_of("[/."));
    text.remove_prefix(name.size());
    const int index = takeIndex(text);
    if (name == "text()")
      place.textNode = index;
    else if (!body)
      appendStep(place.path, name, index);
    body = false;
  }
  if (text.starts_with('.')) std::from_chars(text.data() + 1, text.data() + text.size(), place.offset);
  return place;
}

const char* skipSpace(const char* at, const char* end) {
  while (at < end) {
    if (*at == ' ' || *at == '\n' || *at == '\r' || *at == '\t')
      ++at;
    else if (end - at > 1 && at[0] == '\xC2' && (at[1] == '\xA0' || at[1] == '\xAD'))
      at += 2;
    else
      break;
  }
  return at;
}

const char* matchAt(const char* at, const char* end, std::string_view text) {
  const char* wanted = skipSpace(text.data(), text.data() + text.size());
  const char* const wantedEnd = text.data() + text.size();
  while (wanted < wantedEnd) {
    if (at == end || *at != *wanted) return nullptr;
    const char* const next = skipSpace(wanted + 1, wantedEnd);
    if (next == wantedEnd) return at + 1;
    at = skipSpace(at + 1, end);
    wanted = next;
  }
  return nullptr;
}

size_t codepoints(const char* from, const char* to) {
  return std::count_if(from, to, [](char c) { return (c & 0xC0) != 0x80; });
}

class ChapterText final : public Print {
 public:
  ChapterText(char* text, size_t capacity, Place* places, size_t count)
      : text(text), capacity(capacity), places(places), placeCount(count), parser(XML_ParserCreate(nullptr)) {
    if (!parser) return;
    XML_SetUserData(parser, this);
    XML_SetElementHandler(
        parser, [](void* self, const XML_Char* name, const XML_Char**) { static_cast<ChapterText*>(self)->open(name); },
        [](void* self, const XML_Char*) { static_cast<ChapterText*>(self)->close(); });
    XML_SetCharacterDataHandler(parser, [](void* self, const XML_Char* data, int size) {
      static_cast<ChapterText*>(self)->append(data, size);
    });
    XML_SetDefaultHandlerExpand(parser, [](void* self, const XML_Char* data, int size) {
      if (size < 3 || data[0] != '&' || data[size - 1] != ';') return;
      const char* value = lookupHtmlEntity(data, size);
      static_cast<ChapterText*>(self)->append(value ? value : data, value ? std::strlen(value) : size);
    });
  }
  ~ChapterText() override { destroyXmlParser(parser); }

  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* data, size_t size) override {
    if (ok()) failed = XML_Parse(parser, reinterpret_cast<const char*>(data), size, XML_FALSE) == XML_STATUS_ERROR;
    return size;
  }
  bool finish() { return ok() && XML_Parse(parser, "", 0, XML_TRUE) != XML_STATUS_ERROR && ok(); }
  size_t size() const { return length; }

 private:
  struct Level {
    size_t pathLength = 0;
    std::vector<std::pair<std::string, int>> children{};
    int textNodes = 0;
  };

  char* const text;
  const size_t capacity;
  Place* const places;
  const size_t placeCount;
  XML_Parser parser;
  std::vector<Level> levels;
  std::string path;
  size_t length = 0;
  size_t visible = 0;
  int hidden = 0;
  bool newNode = true;
  bool failed = false;

  bool ok() const { return parser && !failed; }

  void open(const char* rawName) {
    const char* const colon = std::strrchr(rawName, ':');
    const std::string_view name = colon ? colon + 1 : rawName;
    if (levels.empty()) {
      if (name == "body") levels.emplace_back();
      return;
    }
    auto& siblings = levels.back().children;
    auto seen = std::find_if(siblings.begin(), siblings.end(), [&](const auto& child) { return child.first == name; });
    if (seen == siblings.end()) seen = siblings.insert(siblings.end(), {std::string(name), 0});
    const int index = ++seen->second;
    levels.push_back({.pathLength = path.size()});
    appendStep(path, name, index);
    if (hidden || VisibleTextUtils::isNonVisibleElement(name)) ++hidden;
    newNode = true;
    mark(0);
  }

  void close() {
    if (levels.empty()) return;
    path.resize(levels.back().pathLength);
    levels.pop_back();
    if (hidden) --hidden;
    newNode = true;
  }

  void append(const char* data, size_t size) {
    if (levels.empty() || hidden || !size) return;
    if (size > capacity - length) {
      failed = true;
      return;
    }
    if (newNode) {
      newNode = false;
      for (size_t n = 0; n < placeCount; ++n) places[n].counting = false;
      mark(++levels.back().textNodes);
    }
    for (size_t n = 0; n < placeCount; ++n)
      if (places[n].counting) advance(places[n], data, size);
    std::memcpy(text + length, data, size);
    length += size;
    visible += codepoints(data, data + size);
  }

  void mark(int textNode) {
    for (size_t n = 0; n < placeCount; ++n)
      if (places[n].textNode == textNode && places[n].path == path) {
        places[n].hint = visible;
        places[n].counting = textNode > 0;
      }
  }

  // KOReader offsets count a run of spaces once.
  static void advance(Place& place, const char* data, size_t size) {
    for (size_t n = 0; n < size && place.offset; ++n) {
      if ((data[n] & 0xC0) == 0x80) continue;
      const bool space = data[n] == ' ' || data[n] == '\n' || data[n] == '\r' || data[n] == '\t';
      if (!space || !place.afterSpace) --place.offset;
      place.afterSpace = space;
      ++place.hint;
    }
  }
};

void find(const char* text, size_t size, size_t hint, Quote& quote) {
  const char* const end = text + size;
  const char* const wanted = skipSpace(quote.text.data(), quote.text.data() + quote.text.size());
  if (wanted == quote.text.data() + quote.text.size()) return;
  size_t position = 0;
  size_t best = SIZE_MAX;
  for (const char* at = text; at < end; ++at) {
    if ((*at & 0xC0) == 0x80) continue;
    if (position > hint && position - hint >= best) return;
    if (*at == *wanted) {
      if (const char* const stop = matchAt(at, end, quote.text)) {
        const size_t distance = position > hint ? position - hint : hint - position;
        if (distance < best) {
          best = distance;
          quote.start = position;
          quote.end = position + codepoints(at, stop);
        }
      }
    }
    ++position;
  }
}

}  // namespace

int quoteSpine(std::string_view text) {
  if (!text.starts_with(FRAGMENT)) return -1;
  text.remove_prefix(FRAGMENT.size());
  return takeIndex(text) - 1;
}

bool locateQuotes(const std::shared_ptr<Epub>& book, const int spine, Quote* const* quotes, const size_t count) {
  if (spine < 0 || spine >= book->getSpineItemsCount()) return false;
  const auto href = book->getSpineItem(spine).href;
  size_t size = 0;
  if (href.empty() || !book->getItemSize(href, &size) || !size) return false;
  auto text = HalMemory::allocatePsram(size);
  auto places = makeUniqueNoThrow<Place[]>(count);
  if (!text || !places) {
    LOG_ERR("ORBIT", "OOM: chapter text");
    return false;
  }
  for (size_t n = 0; n < count; ++n) places[n] = parsePlace(quotes[n]->place);
  char* const chapter = reinterpret_cast<char*>(text.get());
  ChapterText reader(chapter, size, places.get(), count);
  if (!book->readItemContentsToStream(href, reader, 1024) || !reader.finish()) return false;
  for (size_t n = 0; n < count; ++n) find(chapter, reader.size(), places[n].hint, *quotes[n]);
  return true;
}

}  // namespace bookorbit
