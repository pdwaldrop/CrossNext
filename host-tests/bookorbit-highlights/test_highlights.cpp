#include <ArduinoJson.h>
#include <ClippingStore.h>
#include <Epub.h>
#include <HalStorage.h>
#include <esp_random.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "apps_local/bookorbit/BookOrbitHighlights.h"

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
  bool longAnswer = false;
  std::string override;

  int post(const std::string& body, std::string& response) {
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
    if (longAnswer) {
      while (response.size() < 9000) response += R"({"serverId":1,"text":"Made in the web reader"},)";
      response.resize(8192);
    } else {
      response += R"(],"edit":[],"delete":[]},"more":false,"skippedNoPosition":0}],"unmatched":[]})";
    }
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

UploadResult upload(Server& server, uint64_t account = 1, const std::function<bool()>& cancelled = {}) {
  return bookorbit::uploadHighlights(
      store, HASH, {account, "crossnext-a1b2c3", "2.1.0"}, [] { return book; },
      [&](const std::string& body, std::string& response) { return server.post(body, response); }, cancelled);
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

void longAnswersAreAccepted() {
  reset();
  Server server;
  server.longAnswer = true;
  quoteText("nearly");
  CHECK(upload(server) == UploadResult::Done);
  CHECK(upload(server) == UploadResult::Done && server.bodies.size() == 1);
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
  longAnswersAreAccepted();
  booksAddedLaterGetTheirQuotes();
  refusedOrForeignAnswersKeepQuotes();
  anotherAccountGetsEveryQuote();
  damagedStateOnlyResends();
  stateFollowsTheBook();
  cancellationKeepsQuotes();
  std::puts("bookorbit-highlights: 14 checks passed");
}
