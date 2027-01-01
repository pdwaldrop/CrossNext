#include "BookOrbitHighlights.h"

#include <ChapterXPathResolver.h>
#include <HalStorage.h>
#include <LibraryFormat.h>
#include <Logging.h>
#include <MD5Builder.h>
#include <Utf8.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string_view>
#include <vector>

#include "BookOrbitJson.h"
#include "BookOrbitQuoteFinder.h"
#include "ClippingStore.h"
#include "activities/RenderLock.h"

namespace bookorbit {
namespace {

constexpr size_t MAX_BATCH = 20;
constexpr size_t MAX_BATCH_BYTES = 12 * 1024;
constexpr auto MAX_BATCH_TIME = std::chrono::seconds(4);
constexpr int MAX_ROUNDS = 100;
constexpr char HEX_DIGITS[] = "0123456789abcdef";
constexpr time_t CLOCK_SET_AFTER = 1577836800;
constexpr char ACCEPTED[] = R"({"results":[{"bookId":true}],"unmatched":[true],"positionIncompatible":[true]})";
constexpr char RECEIVED[] =
    R"({"results":[{"bookId":true,"more":true,"toApply":{)"
    R"("add":[{"serverId":true,"version":true,"datetime":true,"text":true,"chapter":true,"pos0":true}],)"
    R"("edit":[{"serverId":true,"version":true,"datetime":true,"text":true,"chapter":true,"pos0":true,"key":true}],)"
    R"("delete":[{"serverId":true,"key":true}]}}],"unmatched":[true],"positionIncompatible":[true]})";

using Key = std::array<uint8_t, 16>;

uint64_t fingerprint(const Clipping& clipping) {
  const uint32_t fields[] = {clipping.spineIndex,   clipping.startOffset, clipping.endOffset,
                             clipping.startPage,    clipping.endPage,     clipping.startWordIndex,
                             clipping.endWordIndex, clipping.timestamp,   clipping.textLength};
  return library::clixPathHash(reinterpret_cast<const char*>(fields), sizeof(fields));
}

struct KnownQuote {
  uint64_t item = 0;
  Key key{};
  char time[20]{};
  uint32_t reserved = 0;
};
static_assert(sizeof(KnownQuote) == 48);

struct State {
  static constexpr uint32_t MAGIC = 0x32484F42;
  struct Header {
    uint32_t magic;
    uint32_t received;
    uint64_t account;
  };

  std::vector<KnownQuote> quotes;
  bool received = false;

  auto find(uint64_t item) {
    return std::find_if(quotes.begin(), quotes.end(), [&](const auto& quote) { return quote.item == item; });
  }
  auto find(const Key& key) {
    return std::find_if(quotes.begin(), quotes.end(), [&](const auto& quote) { return quote.key == key; });
  }

  void load(const std::string& path, uint64_t account) {
    HalFile file;
    Header header{};
    if (!Storage.exists(path.c_str()) || !Storage.openFileForRead("ORBIT", path, file) ||
        file.read(&header, sizeof(header)) != static_cast<int>(sizeof(header)) || header.magic != MAGIC ||
        header.account != account)
      return;
    const size_t size = file.size() - sizeof(header);
    if (size % sizeof(KnownQuote) || size / sizeof(KnownQuote) > 2 * CLIPPING_MAX_PER_BOOK) return;
    quotes.resize(size / sizeof(KnownQuote));
    if (size && file.read(quotes.data(), size) != static_cast<int>(size))
      quotes.clear();
    else
      received = header.received;
  }

  bool save(const std::string& path, uint64_t account) const {
    const Header header{MAGIC, received, account};
    const size_t size = quotes.size() * sizeof(KnownQuote);
    HalFile file;
    if (Storage.openFileForWrite("ORBIT", path, file) &&
        file.write(reinterpret_cast<const uint8_t*>(&header), sizeof(header)) == sizeof(header) &&
        file.write(reinterpret_cast<const uint8_t*>(quotes.data()), size) == size && file.close())
      return true;
    LOG_ERR("ORBIT", "Could not save highlight state");
    return false;
  }
};

Key keyOf(const char* time, std::string_view place) {
  MD5Builder md5;
  md5.begin();
  md5.add(reinterpret_cast<const uint8_t*>(time), strlen(time));
  md5.add(reinterpret_cast<const uint8_t*>("|"), 1);
  md5.add(reinterpret_cast<const uint8_t*>(place.data()), place.size());
  md5.calculate();
  Key key;
  md5.getBytes(key.data());
  return key;
}

void appendHex(std::string& body, const Key& key) {
  for (const uint8_t byte : key) {
    body += HEX_DIGITS[byte >> 4];
    body += HEX_DIGITS[byte & 15];
  }
}

void appendString(std::string& body, const char* key, const char* value) {
  body.append(",\"").append(key).append("\":\"");
  for (; *value; ++value) {
    const char c = *value;
    if (static_cast<unsigned char>(c) < 0x20) {
      body += "\\u00";
      body += HEX_DIGITS[c >> 4];
      body += HEX_DIGITS[c & 15];
    } else {
      if (c == '"' || c == '\\') body += '\\';
      body += c;
    }
  }
  body += '"';
}

void formatTime(char (&text)[20], time_t time) {
  tm local{};
  localtime_r(&time, &local);
  snprintf(text, sizeof(text), "%04u-%02u-%02u %02u:%02u:%02u", (local.tm_year + 1900U) % 10000U,
           (local.tm_mon + 1U) % 100U, local.tm_mday % 100U, local.tm_hour % 100U, local.tm_min % 100U,
           local.tm_sec % 100U);
}

// BookOrbit treats an equal time with another start as a moved highlight, so undated quotes get distinct times.
time_t timeOf(const Clipping& clipping, uint64_t item) {
  constexpr time_t UNDATED_START = 946684800;
  constexpr uint32_t UNDATED_SPAN = 15 * 365 * 86400;
  return clipping.timestamp ? static_cast<time_t>(clipping.timestamp)
                            : UNDATED_START + static_cast<time_t>(item % UNDATED_SPAN);
}

uint32_t readTime(const char* text) {
  tm local{};
  if (sscanf(text, "%d-%d-%d %d:%d:%d", &local.tm_year, &local.tm_mon, &local.tm_mday, &local.tm_hour, &local.tm_min,
             &local.tm_sec) != 6)
    return 0;
  local.tm_year -= 1900;
  local.tm_mon -= 1;
  local.tm_isdst = -1;
  return static_cast<uint32_t>(std::max<time_t>(mktime(&local), 0));
}

std::string findRange(const std::shared_ptr<Epub>& book, const Clipping& clipping, std::string& end) {
  std::string start;
  end.clear();
  if (clipping.startOffset < clipping.endOffset && clipping.endOffset != UINT32_MAX)
    start = ChapterXPathResolver::findXPathRangeForVisibleText(book, clipping.spineIndex, clipping.startOffset,
                                                               clipping.endOffset, end);
  else if (clipping.paragraphIndex != UINT16_MAX)
    start = ChapterXPathResolver::findXPathForParagraph(book, clipping.spineIndex, clipping.paragraphIndex);
  if (start.empty()) start = "/body/DocFragment[" + std::to_string(clipping.spineIndex + 1) + "]/body";
  return start;
}

void copyText(char* out, size_t size, const char* text) {
  snprintf(out, size, "%s", text);
  out[utf8SafeTruncateBuffer(out, strlen(out))] = '\0';
}

struct Arrival {
  Quote quote;
  char time[20];
  const char* chapter;
  uint32_t serverId;
  uint32_t version;
  int spine;
  uint64_t replaces;
  bool applied;
};

class Exchange {
 public:
  Exchange(ClippingStore& clippings, const std::string& documentHash, const UploadTarget& target,
           const HighlightOptions& options, const BookOpener& openBook, const Fetch& fetch,
           const std::function<bool()>& cancelled)
      : clippings(clippings),
        documentHash(documentHash),
        target(target),
        options(options),
        openBook(openBook),
        fetch(fetch),
        cancelled(cancelled),
        path(clippings.bookOrbitStatePath()) {}

  UploadResult run() {
    // An unreadable file looks like a book without quotes, and BookOrbit would delete its own.
    if (!clippings.isLoaded()) return UploadResult::Failed;
    state.load(path, target.account);
    // Quotes sent before receiving was turned on may be gone here, so BookOrbit offers them again instead of deleting.
    fresh = !state.received || !clippings.isStored();
    if (state.received && !options.receive) {
      state.received = false;
      if (!state.save(path, target.account)) return UploadResult::Failed;
    }
    bool changed = forgetRemoved();

    size_t next = 0;
    for (int round = 0; round < MAX_ROUNDS; ++round) {
      if (stopped()) return UploadResult::Cancelled;
      const size_t before = state.quotes.size();
      std::string body;
      const auto built = appendChanges(body, next);
      if (built != UploadResult::Done) return built;
      const bool last = next == clippings.clippingCount();
      if (!options.receive && body.empty()) return UploadResult::Done;

      PsramJsonAllocator allocator;
      JsonDocument data(&allocator);
      const auto sent = send(body, last, data);
      if (sent != UploadResult::Done) return sent;
      const auto result = data["results"][0].as<JsonObjectConst>();
      if (result.isNull()) {
        const bool known = data["unmatched"][0].is<const char*>() || data["positionIncompatible"][0].is<const char*>();
        return known ? UploadResult::Done : UploadResult::Failed;
      }
      changed |= state.quotes.size() != before;
      if (options.receive) {
        fresh = false;
        changed |= !state.received;
        state.received = true;
      }
      if (changed && !state.save(path, target.account)) return UploadResult::Failed;
      changed = false;
      if (!last) continue;
      if (!options.receive) return UploadResult::Done;
      const auto applied = apply(result["toApply"]);
      if (applied != UploadResult::Done || !progressed || !(result["more"] | false)) return applied;
    }
    return UploadResult::Done;
  }

 private:
  ClippingStore& clippings;
  const std::string& documentHash;
  const UploadTarget& target;
  const HighlightOptions& options;
  const BookOpener& openBook;
  const Fetch& fetch;
  const std::function<bool()>& cancelled;
  const std::string path;
  State state;
  std::shared_ptr<Epub> book;
  bool fresh = false;
  bool progressed = false;

  bool stopped() const { return cancelled && cancelled(); }

  size_t findClipping(uint64_t item) const {
    size_t index = 0;
    while (index < clippings.clippingCount() && fingerprint(*clippings.clippingAt(index)) != item) ++index;
    return index;
  }

  bool forgetRemoved() {
    std::vector<uint64_t> saved(clippings.clippingCount());
    for (size_t n = 0; n < saved.size(); ++n) saved[n] = fingerprint(*clippings.clippingAt(n));
    return std::erase_if(state.quotes, [&](const auto& quote) {
      return std::find(saved.begin(), saved.end(), quote.item) == saved.end();
    });
  }

  std::string idPrefix() const {
    char prefix[32];
    snprintf(prefix, sizeof(prefix), "bookorbit-%016" PRIx64 "-", target.account);
    return prefix;
  }

  UploadResult appendChanges(std::string& body, size_t& index) {
    const std::string received = idPrefix();
    const auto started = std::chrono::steady_clock::now();
    std::string text, end;
    size_t added = 0;
    for (; index < clippings.clippingCount() && added < MAX_BATCH && body.size() < MAX_BATCH_BYTES; ++index) {
      const Clipping& clipping = *clippings.clippingAt(index);
      const uint64_t item = fingerprint(clipping);
      if (!options.send || !clipping.textLength || std::string_view(clipping.id).starts_with(received) ||
          state.find(item) != state.quotes.end())
        continue;
      if (added && std::chrono::steady_clock::now() - started >= MAX_BATCH_TIME) break;
      if (stopped()) return UploadResult::Cancelled;
      if (!book && !(book = openBook())) return UploadResult::Failed;
      if (!clippings.readClippingText(clipping, text)) return UploadResult::Failed;
      KnownQuote quote{.item = item};
      formatTime(quote.time, timeOf(clipping, item));
      const std::string start = findRange(book, clipping, end);
      quote.key = keyOf(quote.time, start);
      if (added++) body += ',';
      body.append(R"({"datetime":")").append(quote.time).append(R"(","drawer":"lighten","posFormat":"xpointer")");
      appendString(body, "pos0", start.c_str());
      if (!end.empty()) appendString(body, "pos1", end.c_str());
      appendString(body, "text", text.c_str());
      if (clipping.chapterTitle[0]) appendString(body, "chapter", clipping.chapterTitle);
      body += '}';
      state.quotes.push_back(quote);
    }
    return UploadResult::Done;
  }

  UploadResult send(const std::string& changes, bool last, JsonDocument& data) {
    const bool complete = last && options.send && options.receive;
    std::string body = beginUploadBody(target) + R"({"hash":")" + documentHash + R"(","keys":[)";
    if (complete) {
      for (const auto& quote : state.quotes) {
        body += body.ends_with('[') ? R"({"k":")" : R"(,{"k":")";
        appendHex(body, quote.key);
        body.append(R"(","dt":")").append(quote.time).append("\"}");
      }
    }
    body.append(R"(],"keysComplete":)").append(complete ? "true" : "false");
    if (options.receive && (fresh || complete)) body.append(R"(,"sidecarState":")").append(fresh ? "new\"" : "known\"");
    body.append(R"(,"changes":[)").append(changes).append("]}]");
    if (const time_t now = time(nullptr); now > CLOCK_SET_AFTER) {
      char text[20];
      formatTime(text, now);
      appendString(body, "deviceTime", text);
    }
    body += '}';

    return request("/plugin/annotations/exchange", body, options.receive && last ? RECEIVED : ACCEPTED, data);
  }

  UploadResult request(const char* endpoint, const std::string& body, const char* filter, JsonDocument& data) {
    const int status = fetch("POST", endpoint, body, filter, data);
    if (status >= 200 && status < 300) return UploadResult::Done;
    if (status == 404 || status == 405) return UploadResult::Unsupported;
    return stopped() ? UploadResult::Cancelled : UploadResult::Failed;
  }

  auto findKey(const char* text) {
    return std::find_if(state.quotes.begin(), state.quotes.end(), [&](const auto& quote) {
      std::string key;
      appendHex(key, quote.key);
      return key == text;
    });
  }

  bool remove(uint64_t item) {
    const size_t index = findClipping(item);
    if (index != clippings.clippingCount()) {
      RenderLock lock;
      if (!clippings.removeClippingAt(index)) return false;
    }
    std::erase_if(state.quotes, [&](const auto& quote) { return quote.item == item; });
    return true;
  }

  bool sameText(uint64_t item, const char* text) const {
    std::string saved;
    const size_t index = findClipping(item);
    return index != clippings.clippingCount() && clippings.readClippingText(index, saved) && saved == text;
  }

  void collect(JsonArrayConst entries, bool edits, std::vector<Arrival>& arrivals) {
    for (JsonObjectConst entry : entries) {
      const char* const place = entry["pos0"] | "";
      const char* const text = entry["text"] | "";
      auto& arrival = arrivals.emplace_back();
      arrival.serverId = entry["serverId"] | uint32_t{0};
      arrival.version = entry["version"] | uint32_t{0};
      arrival.chapter = entry["chapter"] | "";
      copyText(arrival.time, sizeof(arrival.time), entry["datetime"] | "");
      arrival.spine = quoteSpine(place);
      const Key key = keyOf(arrival.time, place);
      const auto known = edits ? findKey(entry["key"] | "") : state.find(key);
      if (known != state.quotes.end()) {
        arrival.applied = !edits || !*place || (known->key == key && sameText(known->item, text));
        arrival.replaces = known->item;
      }
      if (arrival.applied || arrival.spine < 0 || !readTime(arrival.time)) {
        arrival.spine = -1;
        continue;
      }
      arrival.quote.place = place;
      arrival.quote.text = text;
      if (arrival.quote.text.size() > CLIPPING_TEXT_MAX)
        arrival.quote.text = arrival.quote.text.substr(0, utf8SafeTruncateBuffer(text, CLIPPING_TEXT_MAX));
      if (arrival.quote.text.empty()) arrival.spine = -1;
    }
  }

  bool store(Arrival& arrival) {
    Clipping clipping;
    snprintf(clipping.id, sizeof(clipping.id), "%s%" PRIu32, idPrefix().c_str(), arrival.serverId);
    clipping.spineIndex = arrival.spine;
    clipping.pageCount = 0;
    clipping.timestamp = readTime(arrival.time);
    clipping.startOffset = arrival.quote.start;
    clipping.endOffset = arrival.quote.end;
    clipping.textLength = arrival.quote.text.size();
    copyText(clipping.chapterTitle, sizeof(clipping.chapterTitle), arrival.chapter);
    {
      RenderLock lock;
      if (!clippings.applyRemote(clipping, std::string(arrival.quote.text), false)) return false;
    }
    KnownQuote quote{.item = fingerprint(clipping), .key = keyOf(arrival.time, arrival.quote.place)};
    std::copy(std::begin(arrival.time), std::end(arrival.time), quote.time);
    if (arrival.replaces && arrival.replaces != quote.item && !remove(arrival.replaces)) return false;
    std::erase_if(state.quotes, [&](const auto& known) { return known.item == quote.item; });
    state.quotes.push_back(quote);
    return true;
  }

  bool storeChapter(std::vector<Arrival>& arrivals, int spine) {
    std::vector<Quote*> quotes;
    for (auto& arrival : arrivals)
      if (arrival.spine == spine) quotes.push_back(&arrival.quote);
    if (!book && !(book = openBook())) return false;
    if (spine < book->getSpineItemsCount()) locateQuotes(book, spine, quotes.data(), quotes.size());
    for (auto& arrival : arrivals) {
      if (arrival.spine != spine) continue;
      arrival.applied = spine < book->getSpineItemsCount() && store(arrival);
      arrival.spine = -1;
    }
    return true;
  }

  UploadResult apply(JsonObjectConst changes) {
    progressed = false;
    std::vector<Arrival> arrivals;
    collect(changes["edit"], true, arrivals);
    collect(changes["add"], false, arrivals);
    std::string applied, deleted;
    for (JsonObjectConst entry : changes["delete"].as<JsonArrayConst>()) {
      const auto known = findKey(entry["key"] | "");
      const bool done = known == state.quotes.end() || remove(known->item);
      appendAnswer(deleted, entry["serverId"] | uint32_t{0}, done);
    }
    for (const auto& arrival : arrivals) {
      if (arrival.spine < 0) continue;
      if (stopped()) break;
      if (!storeChapter(arrivals, arrival.spine)) return UploadResult::Failed;
    }
    for (const auto& arrival : arrivals)
      if (arrival.spine < 0) appendAnswer(applied, arrival.serverId, arrival.applied, arrival.version);
    if (applied.empty() && deleted.empty()) return stopped() ? UploadResult::Cancelled : UploadResult::Done;
    if (!state.save(path, target.account)) return UploadResult::Failed;

    const std::string body = beginUploadBody(target) + R"({"hash":")" + documentHash + R"(","applied":[)" + applied +
                             R"(],"deleted":[)" + deleted + "]}]}";
    JsonDocument data;
    return request("/plugin/annotations/exchange-ack", body, "false", data);
  }

  void appendAnswer(std::string& body, uint32_t serverId, bool done, uint32_t version = 0) {
    if (!body.empty()) body += ',';
    body += R"({"serverId":)" + std::to_string(serverId);
    if (version) body += R"(,"version":)" + std::to_string(version);
    body += done ? R"(,"status":"applied"})" : R"(,"status":"failed"})";
    progressed |= done;
  }
};

}  // namespace

UploadResult exchangeHighlights(ClippingStore& clippings, const std::string& documentHash, const UploadTarget& target,
                                const HighlightOptions& options, const BookOpener& openBook, const Fetch& fetch,
                                const std::function<bool()>& cancelled) {
  return Exchange(clippings, documentHash, target, options, openBook, fetch, cancelled).run();
}

}  // namespace bookorbit
