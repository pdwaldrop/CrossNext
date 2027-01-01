#include <ArduinoJson.h>
#include <ClippingStore.h>
#include <Epub.h>
#include <HalStorage.h>
#include <MD5Builder.h>
#include <esp_random.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "apps_local/bookorbit/BookOrbitHighlights.h"
#include "apps_local/bookorbit/BookOrbitQuoteFinder.h"

using bookorbit::UploadResult;

#define CHECK(condition)                                                   \
  do {                                                                     \
    if (!(condition)) {                                                    \
      std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      std::exit(1);                                                        \
    }                                                                      \
  } while (0)

namespace {

constexpr char BOOK[] = "/Books/book.epub";
const std::string HASH(32, 'a');

constexpr char CHAPTER[] =
    "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>Hidden</title></head><body>\n"
    "<h1>One</h1>\n"
    "<div class=\"text\"><p>The caf\xC3\xA9 was <em>nearly</em> empty.</p>\n"
    "<p>She waited. Nobody came, so she left.</p></div>\n"
    "<p>She waited. Again.</p>\n"
    "</body></html>";

uint32_t offsetOf(const std::string& xhtml, const std::string& text, int occurrence = 0, bool end = false) {
  std::string visible;
  bool tag = false;
  for (size_t i = xhtml.find("<body>") + 6; i < xhtml.find("</body>"); ++i) {
    if (xhtml[i] == '<') tag = true;
    if (!tag) visible += xhtml[i];
    if (xhtml[i] == '>') tag = false;
  }
  size_t at = visible.find(text);
  while (occurrence-- > 0) at = visible.find(text, at + 1);
  CHECK(at != std::string::npos);
  if (end) at += text.size();
  uint32_t count = 0;
  for (size_t i = 0; i < at; ++i) count += (visible[i] & 0xC0) != 0x80;
  return count;
}

struct Server {
  std::map<std::pair<std::string, std::string>, std::string> highlights;
  std::vector<std::string> bodies;
  int status = 200;
  int failAfter = -1;
  bool missing = false;
  bool incompatible = false;
  bool dropResponse = false;
  std::string override;

  int post(const std::string& path, const std::string& body, std::string& response) {
    CHECK(path == "/plugin/annotations/exchange");
    if (failAfter == 0) return -1;
    if (failAfter > 0) --failAfter;
    bodies.push_back(body);
    if (status != 200) return status;
    if (!override.empty()) {
      response = override;
      return 200;
    }
    JsonDocument in;
    CHECK(!deserializeJson(in, body));
    CHECK(in["books"].size() == 1);
    const auto book = in["books"][0];
    CHECK(book["hash"] == HASH && book["keysComplete"] == false && book["keys"].is<JsonArrayConst>());
    CHECK(book["changes"].size() >= 1 && book["changes"].size() <= 50);
    if (missing || incompatible) {
      response = std::string(R"({"results":[],"unmatched":[)") + (missing ? '"' + HASH + '"' : "") +
                 R"(],"positionIncompatible":[)" + (incompatible ? '"' + HASH + '"' : "") + "]}";
      return 200;
    }
    int created = 0;
    for (JsonObjectConst change : book["changes"].as<JsonArrayConst>()) {
      CHECK(change["drawer"] == "lighten" && change["posFormat"] == "xpointer");
      CHECK(std::string(change["datetime"] | "").size() == 19 && change["pos0"].is<const char*>());
      created += highlights.emplace(std::pair{change["datetime"], change["pos0"]}, change["text"]).second;
    }
    response = R"({"results":[{"hash":")" + HASH + R"(","bookId":7,"applied":{"created":)" + std::to_string(created) +
               R"(,"updated":0,"moved":0,"unchanged":0,"skippedDeleted":0,"deviceDeleted":0},"toApply":{"add":[)";
    response += R"(],"edit":[],"delete":[]},"more":false,"skippedNoPosition":0}],"unmatched":[]})";
    return dropResponse ? -1 : 200;
  }
};

ClippingStore store;
const auto book = std::make_shared<Epub>(std::vector<std::string>{"<html><body><p>Cover</p></body></html>", CHAPTER});

void reset() {
  store.unload();
  fake::reset();
  CHECK(store.loadForBook(BOOK, "Title", "Author", "epub"));
}

void quote(const std::string& text, uint32_t start = UINT32_MAX, uint32_t end = UINT32_MAX,
           uint16_t paragraph = UINT16_MAX) {
  CHECK(store.addClipping(1, 0, 0, 1, 0, 0, 1, "One", paragraph, text, 1, start, end) ==
        ClippingStore::AddResult::Added);
}

void quoteText(const std::string& text, int occurrence = 0) {
  quote(text, offsetOf(CHAPTER, text, occurrence), offsetOf(CHAPTER, text, occurrence, true));
}

template <typename S>
UploadResult exchange(S& server, bookorbit::HighlightOptions options, uint64_t account = 1,
                      const std::function<bool()>& cancelled = {}) {
  return bookorbit::exchangeHighlights(
      store, HASH, {account, "crossnext-a1b2c3", "2.1.0"}, options, [] { return book; },
      [&](const char* method, const std::string& path, const std::string& body, const char* filter,
          JsonDocument& result) {
        CHECK(std::string(method) == "POST");
        std::string response;
        const int status = server.post(path, body, response);
        if (status != 200) return status;
        JsonDocument wanted;
        CHECK(!deserializeJson(wanted, filter));
        return deserializeJson(result, response, DeserializationOption::Filter(wanted)) ? -1 : status;
      },
      cancelled);
}

UploadResult upload(Server& server, uint64_t account = 1, const std::function<bool()>& cancelled = {}) {
  return exchange(server, {.send = true}, account, cancelled);
}

void locatesExactRanges() {
  reset();
  Server server;
  quoteText("caf\xC3\xA9 was nearly empty.");
  quoteText("She waited.", 1);
  CHECK(upload(server) == UploadResult::Done);
  JsonDocument in;
  CHECK(!deserializeJson(in, server.bodies.front()));
  const auto changes = in["books"][0]["changes"];
  CHECK(changes[0]["pos0"] == "/body/DocFragment[2]/body/div[1]/p[1]/text()[1].4");
  CHECK(changes[0]["pos1"] == "/body/DocFragment[2]/body/div[1]/p[1]/text()[2].7");
  CHECK(changes[1]["pos0"] == "/body/DocFragment[2]/body/p[1]/text()[1].0");
  CHECK(changes[1]["pos1"] == "/body/DocFragment[2]/body/p[1]/text()[1].11");
}

void olderQuotesUseTheirParagraphOrChapter() {
  reset();
  Server server;
  quote("Nobody came", UINT32_MAX, UINT32_MAX, 2);
  quote("Nobody came, so");
  CHECK(upload(server) == UploadResult::Done);
  JsonDocument in;
  CHECK(!deserializeJson(in, server.bodies.front()));
  const auto changes = in["books"][0]["changes"];
  CHECK(changes[0]["pos0"] == "/body/DocFragment[2]/body/div[1]/p[2]" && changes[0]["pos1"].isNull());
  CHECK(changes[1]["pos0"] == "/body/DocFragment[2]/body" && changes[1]["pos1"].isNull());
}

void escapesText() {
  reset();
  Server server;
  const std::string text = "\"Yes\" \\ no\n\tcaf\xC3\xA9";
  quote(text);
  CHECK(upload(server) == UploadResult::Done && server.highlights.begin()->second == text);
}

void sendsNewQuotesOnce() {
  reset();
  Server server;
  CHECK(upload(server) == UploadResult::Done && server.bodies.empty());
  quoteText("nearly empty.");
  quoteText("She waited.");
  CHECK(upload(server) == UploadResult::Done && server.bodies.size() == 1 && server.highlights.size() == 2);
  CHECK(upload(server) == UploadResult::Done && server.bodies.size() == 1);
  quoteText("Again.");
  store.unload();
  CHECK(store.loadForBook(BOOK, "Title", "Author", "epub"));
  CHECK(upload(server) == UploadResult::Done && server.bodies.size() == 2 && server.highlights.size() == 3);
  CHECK(server.bodies[1].find("nearly") == std::string::npos);
  CHECK(store.removeClippingAt(0));
  CHECK(upload(server) == UploadResult::Done && server.bodies.size() == 2);
}

void splitsManyQuotes() {
  reset();
  Server server;
  for (int i = 0; i < 90; ++i) quote("Quote " + std::to_string(i), i, i + 5);
  for (int i = 0; i < 6; ++i) quote(std::string(CLIPPING_TEXT_MAX, char('a' + i)), 20 + i, 60 + i);
  const auto offered = [&server] {
    size_t count = 0;
    for (const auto& body : server.bodies) {
      CHECK(body.size() < 24 * 1024);
      for (size_t at = 0; (at = body.find("\"drawer\"", at)) != std::string::npos; ++at) ++count;
    }
    return count;
  };
  server.failAfter = 2;
  CHECK(upload(server) == UploadResult::Failed && offered() == 40);
  server.failAfter = -1;
  CHECK(upload(server) == UploadResult::Done && offered() == 96);
}

void undatedQuotesStayDistinct() {
  reset();
  quoteText("nearly");
  quoteText("Nobody");
  Server server;
  fake::files.clear();
  store.unload();
  CHECK(store.loadForBook(BOOK, "Title", "Author", "epub"));
  for (int i = 0; i < 40; ++i) {
    Clipping clipping;
    std::snprintf(clipping.id, sizeof(clipping.id), "id%d", i);
    clipping.spineIndex = 1;
    clipping.startOffset = i;
    clipping.endOffset = i + 4;
    clipping.textLength = 4;
    CHECK(store.applyRemote(clipping, "text", false));
  }
  store.unload();
  CHECK(store.loadForBook(BOOK, "Title", "Author", "epub"));
  CHECK(upload(server) == UploadResult::Done);
  std::set<std::string> times;
  for (const auto& [key, text] : server.highlights) times.insert(key.first);
  CHECK(times.size() == 40);
}

void lostAnswersDoNotDuplicate() {
  reset();
  Server server;
  quoteText("nearly");
  server.dropResponse = true;
  CHECK(upload(server) == UploadResult::Failed && server.highlights.size() == 1);
  server.dropResponse = false;
  CHECK(upload(server) == UploadResult::Done && server.bodies.size() == 2 && server.highlights.size() == 1);
}

void booksAddedLaterGetTheirQuotes() {
  reset();
  Server server;
  quoteText("nearly");
  server.missing = true;
  CHECK(upload(server) == UploadResult::Done && server.highlights.empty());
  server.missing = false;
  server.incompatible = true;
  CHECK(upload(server) == UploadResult::Done && server.highlights.empty());
  server.incompatible = false;
  CHECK(upload(server) == UploadResult::Done && server.highlights.size() == 1);
}

void refusedOrForeignAnswersKeepQuotes() {
  reset();
  Server server;
  quoteText("nearly");
  server.status = 404;
  CHECK(upload(server) == UploadResult::Unsupported);
  server.status = 401;
  CHECK(upload(server) == UploadResult::Failed);
  server.status = 200;
  for (const char* answer : {"<html>Sign in to Wi-Fi</html>", "{}", "[]", R"({"results":[],"unmatched":[]})"}) {
    server.override = answer;
    CHECK(upload(server) == UploadResult::Failed);
  }
  server.override.clear();
  CHECK(upload(server) == UploadResult::Done && server.highlights.size() == 1);
}

void anotherAccountGetsEveryQuote() {
  reset();
  Server first, second;
  quoteText("nearly");
  CHECK(upload(first, 1) == UploadResult::Done && upload(second, 2) == UploadResult::Done);
  CHECK(second.highlights.size() == 1);
}

void damagedStateOnlyResends() {
  reset();
  Server server;
  quoteText("nearly");
  CHECK(upload(server) == UploadResult::Done);
  fake::files.at(store.bookOrbitStatePath())->bytes[10] ^= 0x40;
  CHECK(upload(server) == UploadResult::Done && server.bodies.size() == 2 && server.highlights.size() == 1);
}

void stateFollowsTheBook() {
  reset();
  Server server;
  quoteText("nearly");
  CHECK(upload(server) == UploadResult::Done);
  store.unload();
  fake::add(BOOK);
  CHECK(ClippingStore::moveBook(BOOK, "/Read.epub"));
  CHECK(store.loadForBook("/Read.epub", "Title", "Author", "epub"));
  CHECK(upload(server) == UploadResult::Done && server.bodies.size() == 1);
  const auto path = store.bookOrbitStatePath();
  CHECK(fake::files.count(path));
  store.unload();
  CHECK(ClippingStore::deleteForFilePath("/Read.epub", "epub") && !fake::files.count(path));
}

void cancellationKeepsQuotes() {
  reset();
  Server server;
  quoteText("nearly");
  CHECK(upload(server, 1, [] { return true; }) == UploadResult::Cancelled && server.bodies.empty());
  CHECK(upload(server) == UploadResult::Done && server.highlights.size() == 1);
}

struct Remote {
  std::string time, place, text, end;
  int version = 1;
  bool deleted = false;
};

struct TwoWayServer {
  struct Held {
    std::string key;
    int version = 0;
    bool gone = false;
  };
  std::map<int, Remote> quotes;
  std::map<int, Held> held;
  int nextId = 1, exchanges = 0, acks = 0, dropAcks = 0;
  size_t page = 100;
  std::vector<std::string> bodies;

  static std::string key(const Remote& quote) {
    MD5Builder md5;
    const std::string text = quote.time + "|" + quote.place;
    md5.begin();
    md5.add(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    md5.calculate();
    uint8_t bytes[16];
    md5.getBytes(bytes);
    char hex[33];
    for (int i = 0; i < 16; ++i) std::snprintf(hex + 2 * i, 3, "%02x", bytes[i]);
    return hex;
  }

  int add(const std::string& text, const std::string& place, int minute = 0) {
    char time[20];
    std::snprintf(time, sizeof(time), "2026-05-01 10:%02d:00", minute);
    quotes[nextId] = {time, place, text, ""};
    return nextId++;
  }

  size_t live() const {
    size_t count = 0;
    for (const auto& [id, quote] : quotes) count += !quote.deleted;
    return count;
  }

  int post(const std::string& path, const std::string& body, std::string& response) {
    bodies.push_back(body);
    JsonDocument in, out;
    CHECK(!deserializeJson(in, body));
    const auto sent = in["books"][0];
    if (path == "/plugin/annotations/exchange-ack") {
      ++acks;
      if (dropAcks > 0) return --dropAcks, -1;
      for (JsonObjectConst entry : sent["applied"].as<JsonArrayConst>()) {
        auto& quote = quotes.at(entry["serverId"]);
        if (entry["status"] == "applied" && entry["version"] == quote.version)
          held[entry["serverId"]] = {key(quote), quote.version};
      }
      for (JsonObjectConst entry : sent["deleted"].as<JsonArrayConst>())
        if (entry["status"] == "applied") held.at(entry["serverId"]).gone = true;
      response = "{}";
      return 200;
    }
    CHECK(path == "/plugin/annotations/exchange");
    ++exchanges;
    std::set<std::string> present;
    for (JsonObjectConst entry : sent["keys"].as<JsonArrayConst>()) {
      CHECK(std::string(entry["dt"] | "").size() == 19);
      present.insert(entry["k"] | "");
    }
    const bool lost = sent["sidecarState"] == "new";
    if (lost)
      for (auto& [id, state] : held) state.version = 0;
    for (JsonObjectConst change : sent["changes"].as<JsonArrayConst>()) {
      const Remote quote{change["datetime"] | "", change["pos0"] | "", change["text"] | "", change["pos1"] | ""};
      int id = 0;
      for (const auto& [known, other] : quotes)
        if (key(other) == key(quote)) id = known;
      if (!id) quotes[id = nextId++] = quote;
      held[id] = {key(quote), quotes[id].version};
    }
    if (sent["keysComplete"] == true && !lost)
      for (auto& [id, state] : held)
        if (state.version && !state.gone && !present.contains(state.key)) quotes[id].deleted = state.gone = true;

    const auto result = out["results"].add<JsonObject>();
    result["bookId"] = 7;
    const auto changes = result["toApply"].to<JsonObject>();
    size_t offered = 0;
    for (auto& [id, quote] : quotes) {
      const auto state = held.find(id);
      const bool has = state != held.end() && state->second.version;
      if (quote.deleted ? !has || state->second.gone : has && state->second.version == quote.version) continue;
      if (offered++ == page) break;
      const auto entry = changes[quote.deleted ? "delete" : has ? "edit" : "add"].add<JsonObject>();
      entry["serverId"] = id;
      if (has) entry["key"] = state->second.key;
      if (quote.deleted) continue;
      entry["version"] = quote.version;
      entry["datetime"] = quote.time;
      entry["text"] = quote.text;
      entry["chapter"] = "One";
      entry["pos0"] = quote.place;
    }
    result["more"] = offered > page;
    serializeJson(out, response);
    return 200;
  }
};

UploadResult both(TwoWayServer& server) { return exchange(server, {.send = true, .receive = true}); }

std::string textAt(size_t index) {
  std::string text;
  CHECK(store.readClippingText(index, text));
  return text;
}

bool covers(const Clipping& clipping, const std::string& text, int occurrence = 0) {
  return clipping.spineIndex == 1 && clipping.startOffset == offsetOf(CHAPTER, text, occurrence) &&
         clipping.endOffset == offsetOf(CHAPTER, text, occurrence, true);
}

void receivesQuotesInPlace() {
  reset();
  TwoWayServer server;
  server.add("She waited.", "/body/DocFragment[2]/body/p/text().0");
  server.add("She waited.", "/body/DocFragment[2]/body/div/p[2]/text().0", 1);
  server.add("caf\xC3\xA9 was  nearly\nempty.", "/body/DocFragment[2]/body/div/p[1]/text()[1].4", 2);
  server.add("Not in this book", "/body/DocFragment[2]/body/p/text().0", 3);
  CHECK(both(server) == UploadResult::Done && store.clippingCount() == 4 && server.exchanges == 1);
  CHECK(covers(*store.clippingAt(0), "She waited.", 1) && covers(*store.clippingAt(1), "She waited."));
  CHECK(covers(*store.clippingAt(2), "nearly empty.") == false);
  CHECK(store.clippingAt(2)->startOffset == offsetOf(CHAPTER, "caf\xC3\xA9"));
  CHECK(store.clippingAt(2)->endOffset == offsetOf(CHAPTER, " empty.", 0, true));
  CHECK(store.clippingAt(3)->startOffset == UINT32_MAX && textAt(3) == "Not in this book");
  CHECK(store.clippingAt(0)->timestamp == 1777629600 && std::string(store.clippingAt(0)->chapterTitle) == "One");
  auto& state = fake::files.at(store.bookOrbitStatePath());
  const auto saved = state;
  CHECK(both(server) == UploadResult::Done && store.clippingCount() == 4 && server.live() == 4 && server.acks == 1);
  CHECK(state == saved);
}

void readsEntitiesLikeTheReader() {
  reset();
  const auto chapter = std::string(
      "<!DOCTYPE html PUBLIC \"a\" \"b\"><html><head/><body>\n<p>One&nbsp;&mdash; two &amp; three.</p></body></html>");
  const auto entities = std::make_shared<Epub>(std::vector<std::string>{chapter});
  bookorbit::Quote quote{"/body/DocFragment/body/p/text().6", "two & three."};
  bookorbit::Quote* const quotes[] = {&quote};
  CHECK(bookorbit::locateQuotes(entities, bookorbit::quoteSpine(quote.place), quotes, 1));
  CHECK(quote.start == 7 && quote.end == 19);
}

void deletionsTravelBothWays() {
  reset();
  TwoWayServer server;
  quoteText("nearly");
  quoteText("Nobody came");
  const int remote = server.add("Again.", "/body/DocFragment[2]/body/p/text().12");
  CHECK(both(server) == UploadResult::Done && store.clippingCount() == 3 && server.live() == 3);
  CHECK(store.removeClippingAt(0));
  CHECK(both(server) == UploadResult::Done && server.live() == 2 && store.clippingCount() == 2);
  server.quotes[remote].deleted = true;
  CHECK(both(server) == UploadResult::Done && store.clippingCount() == 1 && textAt(0) == "Nobody came");
  CHECK(store.removeClippingAt(0));
  CHECK(both(server) == UploadResult::Done && server.live() == 0 && store.clippingCount() == 0);
}

void editsReplaceTheQuote() {
  reset();
  TwoWayServer server;
  quoteText("nearly");
  const int remote = server.add("She waited.", "/body/DocFragment[2]/body/p/text().0");
  CHECK(both(server) == UploadResult::Done && store.clippingCount() == 2);
  server.quotes[remote].text = "She waited. Again.";
  ++server.quotes[remote].version;
  auto& own = server.quotes[remote == 1 ? 2 : 1];
  own.place = "/body/DocFragment[2]/body/div/p[2]/text().12";
  own.text = "Nobody";
  ++own.version;
  CHECK(both(server) == UploadResult::Done && store.clippingCount() == 2 && server.live() == 2);
  std::set<std::string> texts{textAt(0), textAt(1)};
  CHECK(texts == (std::set<std::string>{"She waited. Again.", "Nobody"}));
  CHECK(both(server) == UploadResult::Done && server.live() == 2 && store.clippingCount() == 2);
}

void missingFilesRestoreQuotes() {
  reset();
  TwoWayServer server;
  quoteText("nearly");
  server.add("Again.", "/body/DocFragment[2]/body/p/text().12");
  CHECK(both(server) == UploadResult::Done);
  const auto state = store.bookOrbitStatePath();
  fake::files.erase(state);
  CHECK(both(server) == UploadResult::Done && store.clippingCount() == 2 && server.live() == 2);
  fake::files.erase(state.substr(0, state.rfind(".bookorbit")));
  store.unload();
  CHECK(store.loadForBook(BOOK, "Title", "Author", "epub") && !store.hasClippings());
  CHECK(both(server) == UploadResult::Done && store.clippingCount() == 2 && server.live() == 2);
}

void unreadableQuotesDeleteNothing() {
  reset();
  TwoWayServer server;
  quoteText("nearly");
  server.add("Again.", "/body/DocFragment[2]/body/p/text().12");
  CHECK(both(server) == UploadResult::Done && server.live() == 2);
  const auto state = store.bookOrbitStatePath();
  store.unload();
  fake::files.at(state.substr(0, state.rfind(".bookorbit")))->bytes.resize(60);
  CHECK(!store.loadForBook(BOOK, "Title", "Author", "epub"));
  CHECK(both(server) == UploadResult::Failed && server.live() == 2);
}

void turningReceiveOnDeletesNothing() {
  reset();
  TwoWayServer server;
  quoteText("nearly");
  quoteText("Nobody came");
  CHECK(exchange(server, {.send = true}) == UploadResult::Done && server.live() == 2);
  CHECK(store.removeClippingAt(0));
  CHECK(both(server) == UploadResult::Done && server.live() == 2 && store.clippingCount() == 2);
  CHECK(exchange(server, {.send = true}) == UploadResult::Done);
  CHECK(store.removeClippingAt(0));
  CHECK(both(server) == UploadResult::Done && server.live() == 2 && store.clippingCount() == 2);
}

void receivingAloneSendsNothing() {
  reset();
  TwoWayServer server;
  quoteText("nearly");
  server.add("Again.", "/body/DocFragment[2]/body/p/text().12");
  CHECK(exchange(server, {.receive = true}) == UploadResult::Done);
  CHECK(store.clippingCount() == 2 && server.live() == 1);
  CHECK(store.removeClippingAt(1));
  CHECK(exchange(server, {.receive = true}) == UploadResult::Done && server.live() == 1);
}

void pagesAndLostAcksDoNotDuplicate() {
  reset();
  TwoWayServer server;
  server.page = 7;
  for (int i = 0; i < 40; ++i) {
    Clipping clipping;
    std::snprintf(clipping.id, sizeof(clipping.id), "id%d", i);
    clipping.spineIndex = 1;
    clipping.timestamp = 1700000000 + i;
    clipping.startOffset = i;
    clipping.endOffset = i + 4;
    clipping.textLength = 4;
    CHECK(store.applyRemote(clipping, "text", false));
  }
  for (int i = 0; i < 20; ++i) server.add("Again.", "/body/DocFragment[2]/body/p/text().12", i);
  server.dropAcks = 1;
  CHECK(both(server) == UploadResult::Failed);
  CHECK(both(server) == UploadResult::Done && store.clippingCount() == 60 && server.live() == 60);
  const int exchanges = server.exchanges;
  CHECK(both(server) == UploadResult::Done && server.exchanges == exchanges + 1 && store.clippingCount() == 60);
}

}  // namespace

int main(int argc, char**) {
  setenv("TZ", "UTC0", 1);
  if (argc > 1) {
    reset();
    Server server;
    quoteText("caf\xC3\xA9 was nearly empty.");
    quoteText("She waited.");
    quoteText("She waited.", 1);
    quote("empty. She waited.", offsetOf(CHAPTER, "empty."), offsetOf(CHAPTER, "She waited.", 0, true));
    quote("Nobody came", UINT32_MAX, UINT32_MAX, 2);
    quote("Again.");
    CHECK(upload(server) == UploadResult::Done);
    JsonDocument out;
    out["chapter"] = CHAPTER;
    out["request"] = serialized(server.bodies.front());
    std::string text;
    serializeJson(out, text);
    std::puts(text.c_str());
    return 0;
  }
  locatesExactRanges();
  olderQuotesUseTheirParagraphOrChapter();
  escapesText();
  sendsNewQuotesOnce();
  splitsManyQuotes();
  undatedQuotesStayDistinct();
  lostAnswersDoNotDuplicate();
  booksAddedLaterGetTheirQuotes();
  refusedOrForeignAnswersKeepQuotes();
  anotherAccountGetsEveryQuote();
  damagedStateOnlyResends();
  stateFollowsTheBook();
  cancellationKeepsQuotes();
  receivesQuotesInPlace();
  readsEntitiesLikeTheReader();
  deletionsTravelBothWays();
  editsReplaceTheQuote();
  missingFilesRestoreQuotes();
  unreadableQuotesDeleteNothing();
  turningReceiveOnDeletesNothing();
  receivingAloneSendsNothing();
  pagesAndLostAcksDoNotDuplicate();
  std::puts("bookorbit-highlights: 22 checks passed");
}
