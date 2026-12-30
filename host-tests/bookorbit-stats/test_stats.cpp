#include <ArduinoJson.h>
#include <HalStorage.h>

#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "apps_local/bookorbit/BookOrbitStats.h"
#include "apps_local/reading/ReadingStatsStore.h"

using bookorbit::UploadResult;

#define CHECK(condition)                                                   \
  do {                                                                     \
    if (!(condition)) {                                                    \
      std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      std::exit(1);                                                        \
    }                                                                      \
  } while (0)

namespace {

constexpr int64_t T0 = 1798000000;
constexpr char CHECKPOINT[] = "/.crosspoint/bookorbit-stats.bin";
const std::string A(32, 'a'), B(32, 'b');

struct Server {
  std::set<std::tuple<std::string, int, int64_t>> events;
  std::set<std::string> missing;
  std::vector<std::string> bodies;
  int64_t seconds = 0;
  int status = 200;
  int failAfter = -1;
  bool dropResponse = false;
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
    JsonDocument in, out;
    CHECK(!deserializeJson(in, body));
    const auto books = in["books"].as<JsonArrayConst>();
    CHECK(books.size() >= 1 && books.size() <= 50);
    const auto results = out["results"].to<JsonArray>();
    const auto unmatched = out["unmatched"].to<JsonArray>();
    int count = 0;
    for (JsonObjectConst book : books) {
      const std::string hash = book["hash"];
      CHECK(book["events"].size() >= 1);
      if (missing.count(hash)) {
        unmatched.add(hash);
        continue;
      }
      results.add<JsonObject>()["hash"] = hash;
      for (JsonObjectConst event : book["events"].as<JsonArrayConst>()) {
        ++count;
        const int page = event["page"], duration = event["durationSeconds"];
        CHECK(page >= 0 && page <= 10000 && event["totalPages"] == 10000);
        CHECK(duration >= 0 && duration <= 86400);
        if (events.emplace(hash, page, event["startTime"].as<int64_t>()).second) seconds += duration;
      }
    }
    CHECK(count <= 500);
    serializeJson(out, response);
    return dropResponse ? -1 : 200;
  }
};

UploadResult upload(Server& server, uint64_t account = 1, const std::function<bool()>& cancelled = {}) {
  readingstats::Repository journal;
  return bookorbit::uploadSessions(
      journal, {account, "crossnext-a1b2c3", "2.1.0"},
      [&](const std::string& body, std::string& response) { return server.post(body, response); }, cancelled);
}

void read(const std::string& hash, int64_t at, uint32_t seconds, uint16_t from, uint16_t to) {
  CHECK(readingstats::recordSession(hash.c_str(), "Title", "Author", at, seconds, 3, to, nullptr, from));
}

void reset() { testStorage = {}; }

void sendsNewSessionsOnce() {
  reset();
  Server server;
  CHECK(upload(server) == UploadResult::Done && server.bodies.empty());
  read(A, T0, 600, 0, 500);
  read(B, T0 + 4000, 120, 2000, 2100);
  CHECK(upload(server) == UploadResult::Done);
  CHECK(server.bodies.size() == 1 && server.seconds == 720 && server.events.size() == 4);
  CHECK(server.events.count({A, 0, T0}) && server.events.count({A, 500, T0 + 600}));
  CHECK(upload(server) == UploadResult::Done && server.bodies.size() == 1);
  read(A, T0 + 9000, 60, 500, 600);
  CHECK(upload(server) == UploadResult::Done && server.bodies.size() == 2 && server.seconds == 780);
}

void sessionsWithoutAStartStayHere() {
  reset();
  Server server;
  const auto passed = [] {
    readingstats::Repository journal;
    readingstats::Record scratch;
    return bookorbit::uploadedThrough(journal, scratch, 1);
  };
  const auto start = passed();
  CHECK(readingstats::recordSession(A.c_str(), "Title", "Author", T0, 300, 4, 700));
  CHECK(upload(server) == UploadResult::Done && server.bodies.empty());
  CHECK(passed() == start + readingstats::kRecordBytes);
  read(A, T0 + 4000, 60, 700, 800);
  CHECK(upload(server) == UploadResult::Done);
  CHECK(server.events.size() == 2 && server.seconds == 60 && server.events.count({A, 700, T0 + 4000}));
}

void completionsAreNotReading() {
  reset();
  Server server;
  CHECK(readingstats::recordCompletion(A.c_str(), "Title", "Author", T0));
  CHECK(upload(server) == UploadResult::Done && server.bodies.empty());
}

void splitsLongHistories() {
  reset();
  Server server;
  int64_t expected = 0;
  for (int i = 0; i < 130; ++i) {
    char hash[33];
    std::snprintf(hash, sizeof(hash), "%032x", i % 37);
    read(hash, T0 + i * 100, 10 + i, 100, 200);
    expected += 10 + i;
  }
  server.failAfter = 2;
  CHECK(upload(server) == UploadResult::Failed && server.bodies.size() == 2);
  const auto sent = server.events.size();
  CHECK(sent > 0 && server.seconds < expected);
  server.failAfter = -1;
  CHECK(upload(server) == UploadResult::Done);
  CHECK(server.seconds == expected && server.events.size() == 260);
  size_t offered = 0;
  for (const auto& body : server.bodies)
    for (size_t at = 0; (at = body.find("startTime", at)) != std::string::npos; ++at) ++offered;
  CHECK(offered == 260);
}

void lostAnswersDoNotCountTwice() {
  reset();
  Server server;
  read(A, T0, 600, 0, 500);
  server.dropResponse = true;
  CHECK(upload(server) == UploadResult::Failed && server.seconds == 600);
  server.dropResponse = false;
  CHECK(upload(server) == UploadResult::Done && server.bodies.size() == 2 && server.seconds == 600);
}

void refusedOrForeignAnswersKeepSessions() {
  reset();
  Server server;
  read(A, T0, 600, 0, 500);
  server.status = 404;
  CHECK(upload(server) == UploadResult::Unsupported);
  server.status = 401;
  CHECK(upload(server) == UploadResult::Failed);
  server.status = 200;
  for (const char* answer : {"<html>Sign in to Wi-Fi</html>", "{}", R"({"results":[],"unmatched":[]})"}) {
    server.override = answer;
    CHECK(upload(server) == UploadResult::Failed);
  }
  server.override.clear();
  CHECK(upload(server) == UploadResult::Done && server.seconds == 600);
}

void anotherAccountGetsTheWholeHistory() {
  reset();
  Server first, second;
  read(A, T0, 600, 0, 500);
  CHECK(upload(first, 1) == UploadResult::Done && upload(second, 2) == UploadResult::Done);
  CHECK(second.seconds == 600);
}

void booksAddedLaterCanBeResent() {
  reset();
  Server server;
  server.missing = {B};
  read(A, T0, 600, 0, 500);
  read(B, T0 + 1000, 100, 0, 500);
  CHECK(upload(server) == UploadResult::Done && server.seconds == 600);
  server.missing.clear();
  CHECK(upload(server) == UploadResult::Done && server.seconds == 600);
  bookorbit::forgetUploadedSessions();
  CHECK(upload(server) == UploadResult::Done && server.seconds == 700);
}

void survivesAJournalReset() {
  reset();
  Server server;
  read(A, T0, 600, 0, 500);
  read(B, T0 + 1000, 100, 0, 500);
  CHECK(upload(server) == UploadResult::Done && server.seconds == 700);
  readingstats::Repository journal;
  CHECK(journal.resetBook(A.c_str()));
  read(B, T0 + 2000, 50, 500, 600);
  read(B, T0 + 3000, 25, 600, 700);
  CHECK(upload(server) == UploadResult::Done && server.seconds == 775);
}

void damagedCheckpointOnlyResends() {
  reset();
  Server server;
  read(A, T0, 600, 0, 500);
  CHECK(upload(server) == UploadResult::Done);
  testStorage.files[CHECKPOINT][9] ^= 0x40;
  CHECK(upload(server) == UploadResult::Done && server.bodies.size() == 2 && server.seconds == 600);
}

void cancellationKeepsSessions() {
  reset();
  Server server;
  read(A, T0, 600, 0, 500);
  CHECK(upload(server, 1, [] { return true; }) == UploadResult::Cancelled && server.bodies.empty());
  CHECK(upload(server) == UploadResult::Done && server.seconds == 600);
}

}  // namespace

int main(int argc, char**) {
  setenv("TZ", "UTC0", 1);
  if (argc > 1) {
    Server server;
    read(A, T0, 600, 0, 500);
    read(A, T0 + 7200, 900, 500, 1250);
    CHECK(upload(server) == UploadResult::Done);
    std::puts(server.bodies.front().c_str());
    return 0;
  }
  sendsNewSessionsOnce();
  sessionsWithoutAStartStayHere();
  completionsAreNotReading();
  splitsLongHistories();
  lostAnswersDoNotCountTwice();
  refusedOrForeignAnswersKeepSessions();
  anotherAccountGetsTheWholeHistory();
  booksAddedLaterCanBeResent();
  survivesAJournalReset();
  damagedCheckpointOnlyResends();
  cancellationKeepsSessions();
  std::puts("bookorbit-stats: 11 checks passed");
}
