#include <ArduinoJson.h>
#include <HalStorage.h>

#include <climits>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "apps_local/bookorbit/BookOrbitStats.h"
#include "apps_local/bookorbit/BookOrbitStatsPull.h"
#include "apps_local/reading/ReadingStatsElsewhere.h"

using bookorbit::UploadResult;
using namespace readingstats;

#define CHECK(condition)                                                   \
  do {                                                                     \
    if (!(condition)) {                                                    \
      std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      std::exit(1);                                                        \
    }                                                                      \
  } while (0)

namespace {

const std::string A(32, 'a'), B(32, 'b'), C(32, 'c');
const int TODAY = dayIndex({2026, 12, 29});
constexpr int WINDOW = 371;

int64_t at(int day, int hour) { return int64_t(day) * 86400 + hour * 3600; }

struct Finished {
  int id;
  std::string title, day;
};

struct Server {
  std::map<int, int> minutes;
  std::map<std::string, int> library;
  std::vector<Finished> finished;
  int longest = 0;
  int status = 200;
  bool datedBooks = true;
  int start = TODAY - WINDOW + 1;
  int requests = 0;

  int fetch(const char* method, const std::string& path, const std::string& body, const char* filter,
            JsonDocument& result) {
    ++requests;
    if (status != 200) return status;
    JsonDocument out, in;
    if (!body.empty()) CHECK(!deserializeJson(in, body));
    if (path == "/plugin/catalog/dashboard") {
      CHECK(!std::strcmp(method, "GET"));
      char date[16];
      const auto from = dateFromDay(start);
      std::snprintf(date, sizeof(date), "%04d-%02d-%02d", from.year, from.month, from.day);
      out["username"] = "reader";
      out["readingStreak"]["longestStreak"] = longest;
      out["readingYear"]["startDate"] = date;
      for (int n = 0; n < WINDOW; ++n)
        out["readingYear"]["minutes"].add(minutes.count(start + n) ? minutes[start + n] : 0);
    } else if (path == "/plugin/match-check") {
      CHECK(in["hashes"].size() >= 1 && in["hashes"].size() <= 500 && in["deviceId"] == "crossnext-a1b2c3" &&
            in["deviceModel"].is<const char*>() && in["pluginVersion"].is<const char*>());
      out["matches"].to<JsonArray>();
      for (const char* hash : in["hashes"].as<JsonArrayConst>())
        if (library.count(hash)) {
          auto match = out["matches"].add<JsonObject>();
          match["hash"] = std::string(hash);
          match["bookId"] = library[hash];
        }
    } else if (path == "/plugin/catalog/books/device") {
      if (!datedBooks) return 404;
      CHECK(in["ids"].size() >= 1 && in["ids"].size() <= 200);
      for (int id : in["ids"].as<JsonArrayConst>())
        for (const auto& book : finished)
          if (book.id == id) {
            auto item = out["items"].add<JsonObject>();
            item["id"] = id;
            if (book.day.empty())
              item["finishedAt"] = nullptr;
            else
              item["finishedAt"] = book.day + "T00:00:00.000Z";
          }
    } else {
      int size = 0, page = 0;
      CHECK(std::sscanf(path.c_str(), "/plugin/catalog/books?readStatus=finished&sort=title&size=%d&page=%d", &size,
                        &page) == 2);
      out["total"] = finished.size();
      out["items"].to<JsonArray>();
      for (size_t n = size_t(page - 1) * size; n < finished.size() && n < size_t(page) * size; ++n) {
        auto item = out["items"].add<JsonObject>();
        item["id"] = finished[n].id;
        item["title"] = finished[n].title;
        item["authors"][0] = "Author";
      }
    }
    std::string text;
    serializeJson(out, text);
    JsonDocument wanted;
    CHECK(!deserializeJson(wanted, filter));
    CHECK(!deserializeJson(result, text, DeserializationOption::Filter(wanted)));
    return 200;
  }
};

const bookorbit::UploadTarget target{1, "crossnext-a1b2c3", "2.1.0"};

UploadResult pull(Server& server, const std::function<bool()>& cancelled = {}) {
  Repository journal;
  return bookorbit::pullReading(
      journal, target,
      [&](const char* method, const std::string& path, const std::string& body, const char* filter,
          JsonDocument& result) { return server.fetch(method, path, body, filter, result); },
      cancelled);
}

void upload() {
  Repository journal;
  CHECK(bookorbit::uploadSessions(journal, target,
                                  [](const std::string&, std::string& response) {
                                    response = R"({"results":[{"hash":"x"}]})";
                                    return 200;
                                  },
                                  {}) == UploadResult::Done);
}

void read(const std::string& hash, int64_t when, uint32_t seconds, uint16_t to = 500) {
  CHECK(recordSession(hash.c_str(), "Own title", "Own author", when, seconds, 3, to, nullptr, 0));
}

struct View {
  Repository journal;
  Elsewhere elsewhere;
  Summary summary;
  RecordedYears years;
  PeriodStats year;
  Record record;
  bool pulled = false;

  View() {
    CHECK(journal.begin());
    pulled = elsewhere.open(1, journal.recordCount());
    summary.anchorDay = TODAY;
    setPeriod(year, Period::Year, TODAY, false);
    CHECK(journal.begin());
    uint32_t next = 0;
    const auto merge = [&](int through) {
      for (; pulled && next < elsewhere.dayCount() && elsewhere.dayAt(next).localDay <= through; ++next) {
        summary.addElsewhere(elsewhere.dayAt(next));
        year.addElsewhere(elsewhere.dayAt(next));
      }
    };
    while (journal.next(record) == ScanResult::Record) {
      merge(record.localDay);
      if (pulled) elsewhere.add(record, journal.recordOffset());
      summary.add(record);
      year.add(record);
    }
    merge(INT_MAX);
    if (pulled) {
      elsewhere.finishScan(years);
      elsewhere.countFinished(year);
    }
  }
  Book book(int index) {
    Book out;
    CHECK(elsewhere.readFinished(index, journal, record, out));
    return out;
  }
};

void reset() { testStorage = {}; }

void showsBooksFinishedAnywhere() {
  reset();
  Server server;
  server.finished = {{7, "Phone book", "2026-11-02"}, {8, "Old book", "2024-03-05"}, {9, "Undated book", ""}};
  CHECK(pull(server) == UploadResult::Done);
  View view;
  CHECK(view.pulled && view.elsewhere.finished() == 3 && view.year.completed == 1 &&
        view.year.annualCompleted[10] == 1);
  CHECK(std::string(view.book(0).title) == "Phone book" && view.book(0).completed);
  CHECK(view.book(0).finishedDay == dayIndex({2026, 11, 2}) && std::string(view.book(0).author) == "Author");
  CHECK(std::string(view.book(1).title) == "Old book" && std::string(view.book(2).title) == "Undated book");
  CHECK(view.book(2).finishedDay == 0 && view.years.count() == 2);
}

void mergesTheSameBook() {
  reset();
  Server server;
  server.library = {{A, 7}, {B, 8}};
  server.finished = {{7, "Server title", "2026-11-02"}, {8, "Both", "2026-10-01"}};
  read(A, at(TODAY - 80, 10), 1200, 6000);
  read(B, at(TODAY - 70, 10), 600, 10000);
  read(C, at(TODAY - 60, 10), 300, 10000);
  CHECK(pull(server) == UploadResult::Done);
  View view;
  CHECK(view.elsewhere.finished() == 3);
  Book own;
  copyText(own.document, sizeof(own.document), A.c_str());
  CHECK(view.elsewhere.complete(own) && own.finishedDay == dayIndex({2026, 11, 2}));
  CHECK(view.book(0).seconds == 1200 && std::string(view.book(0).title) == "Own title" && view.book(0).completed);
  CHECK(view.book(1).finishedDay == TODAY - 60 && view.book(2).finishedDay == TODAY - 70);
}

void reopeningHereWins() {
  reset();
  Server server;
  server.library = {{A, 7}, {B, 8}};
  server.finished = {{7, "Reopened", "2026-11-02"}, {8, "Finished again", "2026-12-20"}};
  CHECK(recordCompletion(A.c_str(), "A", "", at(TODAY - 60, 8)));
  CHECK(recordReopening(A.c_str(), "A", "", at(TODAY - 10, 8), 9000));
  CHECK(recordCompletion(B.c_str(), "B", "", at(TODAY - 60, 8)));
  CHECK(recordReopening(B.c_str(), "B", "", at(TODAY - 50, 8), 9000));
  CHECK(pull(server) == UploadResult::Done);
  View view;
  CHECK(view.elsewhere.finished() == 1 && std::string(view.book(0).document) == B);
}

void uploadedReadingCountsOnce() {
  reset();
  Server server;
  server.library = {{A, 7}};
  server.longest = 40;
  read(A, at(TODAY - 2, 10), 1800);
  read(B, at(TODAY - 2, 12), 600);
  upload();
  read(A, at(TODAY - 1, 10), 900);
  server.minutes = {{TODAY - 2, 50}, {TODAY - 3, 15}, {TODAY, 10}};
  CHECK(pull(server) == UploadResult::Done);
  View view;
  CHECK(view.summary.onDay(TODAY - 2) == 50 * 60 + 600);
  CHECK(view.summary.onDay(TODAY - 1) == 900 && view.summary.onDay(TODAY - 3) == 900);
  CHECK(view.summary.seconds == 3000 + 600 + 900 + 900 + 600 && view.summary.sessions == 3);
  CHECK(view.summary.elsewhereSeconds == 1200 + 900 + 600);
  CHECK(view.year.seconds == view.summary.seconds && view.year.sessions == 3 && view.year.pages == 9);
  CHECK(view.summary.currentStreak(TODAY) == 4 && view.summary.daysRead() == 4 && view.elsewhere.longestStreak() == 40);
  read(A, at(TODAY, 20), 300);
  View later;
  CHECK(later.summary.seconds == view.summary.seconds + 300);
}

void roundingAndTimeZonesAddNothing() {
  reset();
  Server server;
  server.library = {{A, 7}};
  read(A, at(TODAY - 5, 22), 5400);
  read(A, at(TODAY - 9, 10), 95);
  upload();
  server.minutes = {{TODAY - 4, 90}, {TODAY - 9, 2}};
  CHECK(pull(server) == UploadResult::Done);
  View view;
  CHECK(view.elsewhere.dayCount() == 0 && view.summary.seconds == 5495);
}

void sessionsOverMidnightAreSplit() {
  reset();
  Server server;
  server.library = {{A, 7}};
  read(A, at(TODAY - 5, 23), 7200);
  upload();
  server.minutes = {{TODAY - 5, 60}, {TODAY - 4, 80}};
  CHECK(pull(server) == UploadResult::Done);
  View view;
  CHECK(view.elsewhere.dayCount() == 1 && view.summary.onDay(TODAY - 4) == 80 * 60);
}

void keepsDaysOlderThanTheWindow() {
  reset();
  Server server;
  server.start = TODAY - WINDOW - 9;
  server.minutes = {{TODAY - WINDOW - 5, 30}, {TODAY - 20, 5}};
  CHECK(pull(server) == UploadResult::Done);
  server.start = TODAY - WINDOW + 1;
  server.minutes = {{TODAY - 20, 7}};
  CHECK(pull(server) == UploadResult::Done && pull(server) == UploadResult::Done);
  View view;
  CHECK(view.elsewhere.dayCount() == 2 && view.summary.seconds == 37 * 60);
}

void pagesThroughLongShelves() {
  reset();
  Server server;
  for (int n = 1; n <= 123; ++n) server.finished.push_back({n, "Book " + std::to_string(n), "2025-01-02"});
  CHECK(pull(server) == UploadResult::Done && server.requests == 7);
  View view;
  CHECK(view.elsewhere.finished() == 123);
  server.datedBooks = false;
  server.requests = 0;
  CHECK(pull(server) == UploadResult::Done && server.requests == 5);
  CHECK(View().elsewhere.finished() == 123 && View().book(0).finishedDay == 0);
}

void failuresKeepTheLastPull() {
  reset();
  Server server;
  server.finished = {{7, "Kept", "2026-11-02"}};
  CHECK(pull(server) == UploadResult::Done);
  server.finished.clear();
  server.status = 500;
  CHECK(pull(server) == UploadResult::Failed && View().elsewhere.finished() == 1);
  server.status = 404;
  CHECK(pull(server) == UploadResult::Unsupported && View().elsewhere.finished() == 1);
  server.status = 200;
  CHECK(pull(server, [] { return true; }) == UploadResult::Cancelled && View().elsewhere.finished() == 1);
  Elsewhere other;
  CHECK(!other.open(2));
  testStorage.files["/.crosspoint/reading-history/elsewhere.bin"].pop_back();
  CHECK(!other.open(1));
}

void refreshesTwiceADay() {
  reset();
  const int64_t now = at(TODAY, 8);
  CHECK(bookorbit::pullDue(1, now) && !bookorbit::pullDue(1, 0));
  bookorbit::pullAgainAfter(1, now, bookorbit::PULL_RETRY);
  CHECK(!bookorbit::pullDue(1, now + 3599) && bookorbit::pullDue(1, now + 3600) && bookorbit::pullDue(2, now));
  bookorbit::pullAgainAfter(1, now, bookorbit::PULL_INTERVAL);
  CHECK(!bookorbit::pullDue(1, now + 12 * 3600 - 1) && bookorbit::pullDue(1, now + 12 * 3600));
  CHECK(bookorbit::pullDue(1, now - 86400));
}

}  // namespace

int main() {
  setenv("TZ", "UTC0", 1);
  showsBooksFinishedAnywhere();
  mergesTheSameBook();
  reopeningHereWins();
  uploadedReadingCountsOnce();
  roundingAndTimeZonesAddNothing();
  sessionsOverMidnightAreSplit();
  keepsDaysOlderThanTheWindow();
  pagesThroughLongShelves();
  failuresKeepTheLastPull();
  refreshesTwiceADay();
  std::puts("bookorbit-pull: 10 checks passed");
}
