#include "BookOrbitStatsPull.h"

#include <HalMemory.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <vector>

#include "BookOrbitStats.h"
#include "apps_local/reading/ReadingStatsElsewhere.h"
#include "apps_local/reading/ReadingStatsJson.h"

namespace bookorbit {
namespace {

using readingstats::Elsewhere;
using readingstats::RecordKind;
using readingstats::ScanResult;

constexpr uint32_t PAGE_SIZE = 50;
constexpr uint32_t MAX_BOOKS = 20000;
constexpr uint32_t MAX_LOCAL_BOOKS = 4096;
constexpr uint32_t MATCH_BATCH = 100;
constexpr int32_t MIN_DAY_SECONDS = 60;
constexpr char SCHEDULE[] = "/.crosspoint/bookorbit-pull.bin";

struct Schedule {
  uint64_t account;
  int64_t next;
};

struct LocalBook {
  char document[33];
  int64_t id;
};

class Pull {
 public:
  Pull(readingstats::Repository& journal, const UploadTarget& target, const Fetch& fetch,
       const std::function<bool()>& cancelled)
      : journal(journal), target(target), fetch(fetch), cancelled(cancelled) {}

  UploadResult run() {
    record = makeUniqueNoThrow<readingstats::Record>();
    if (!record) return fail("record");
    for (const auto step : {&Pull::readDays, &Pull::readLocalBooks, &Pull::matchLocalBooks, &Pull::readFinished,
                            &Pull::subtractUploaded}) {
      const auto result = (this->*step)();
      journal.close();
      if (cancelled && cancelled()) return UploadResult::Cancelled;
      if (result != UploadResult::Done) return result;
    }
    keepOlderDays();
    if (!Elsewhere::save(target.account, longestStreak, days.data(), days.size(), books, bookCount)) {
      LOG_ERR("ORBIT", "Could not save pulled statistics");
      return UploadResult::Failed;
    }
    return UploadResult::Done;
  }

 private:
  readingstats::Repository& journal;
  const UploadTarget& target;
  const Fetch& fetch;
  const std::function<bool()>& cancelled;
  std::unique_ptr<readingstats::Record> record;
  std::vector<int32_t> elsewhere;
  std::vector<Elsewhere::Day> days;
  int firstDay = 0;
  uint32_t longestStreak = 0;
  HalMemory::PsramBuffer localMemory, bookMemory;
  LocalBook* local = nullptr;
  Elsewhere::FinishedBook* books = nullptr;
  uint32_t localCount = 0, bookCount = 0;

  static UploadResult fail([[maybe_unused]] const char* what) {
    LOG_ERR("ORBIT", "OOM: pulled statistics %s", what);
    return UploadResult::Failed;
  }

  static UploadResult check(int status) {
    if (status == 404 || status == 405) return UploadResult::Unsupported;
    return status >= 200 && status < 300 ? UploadResult::Done : UploadResult::Failed;
  }

  UploadResult readDays() {
    JsonDocument filter, data;
    filter["readingYear"] = true;
    filter["readingStreak"]["longestStreak"] = true;
    const auto result = check(fetch("GET", "/plugin/catalog/dashboard", {}, filter, data));
    if (result != UploadResult::Done) return result;
    longestStreak = data["readingStreak"]["longestStreak"] | uint32_t{0};
    firstDay = readingstats::cloud::jsonDay(data["readingYear"]["startDate"] | "");
    const auto minutes = data["readingYear"]["minutes"].as<JsonArrayConst>();
    if (!firstDay || minutes.size() > readingstats::kHistoryDays) return UploadResult::Done;
    elsewhere.reserve(minutes.size());
    for (JsonVariantConst value : minutes) elsewhere.push_back(std::clamp(value | 0, 0, 1440) * 60);
    return UploadResult::Done;
  }

  UploadResult readLocalBooks() {
    if (!journal.begin()) return UploadResult::Failed;
    const auto capacity = static_cast<uint32_t>(std::min<uint64_t>(journal.recordCount(), MAX_LOCAL_BOOKS));
    if (!capacity) return UploadResult::Done;
    localMemory = HalMemory::allocatePsram(capacity * sizeof(LocalBook));
    if (!localMemory) return fail("local books");
    local = reinterpret_cast<LocalBook*>(localMemory.get());
    ScanResult status;
    while ((status = journal.next(*record)) != ScanResult::Finished) {
      if (status == ScanResult::Error) return UploadResult::Failed;
      if (status != ScanResult::Record || findLocal(record->book.document)) continue;
      if (localCount == capacity) break;
      auto& book = local[localCount++];
      std::memcpy(book.document, record->book.document, sizeof(book.document));
      book.id = 0;
    }
    return UploadResult::Done;
  }

  LocalBook* findLocal(const char* document) const {
    for (uint32_t n = localCount; n--;)
      if (!std::strcmp(local[n].document, document)) return local + n;
    return nullptr;
  }

  UploadResult matchLocalBooks() {
    JsonDocument filter;
    filter["matches"][0]["hash"] = true;
    filter["matches"][0]["bookId"] = true;
    for (uint32_t at = 0; at < localCount; at += MATCH_BATCH) {
      const uint32_t end = std::min(localCount, at + MATCH_BATCH);
      std::string body = beginDeviceBody(target) + R"(,"hashes":[)";
      for (uint32_t n = at; n < end; ++n) body.append(n > at ? ",\"" : "\"").append(local[n].document) += '"';
      body += "]}";
      JsonDocument data;
      const auto result = check(fetch("POST", "/plugin/match-check", body, filter, data));
      if (result != UploadResult::Done) return result;
      for (JsonObjectConst match : data["matches"].as<JsonArrayConst>())
        if (auto* book = findLocal(match["hash"] | "")) book->id = match["bookId"] | int64_t{0};
    }
    return UploadResult::Done;
  }

  UploadResult readFinished() {
    JsonDocument filter, dateFilter;
    filter["total"] = true;
    filter["items"][0]["id"] = true;
    filter["items"][0]["title"] = true;
    filter["items"][0]["authors"][0] = true;
    dateFilter["items"][0]["id"] = true;
    dateFilter["items"][0]["finishedAt"] = true;
    uint32_t total = 0;
    bool dated = true;
    for (uint32_t page = 1; page == 1 || bookCount < total; ++page) {
      JsonDocument data;
      const auto result =
          check(fetch("GET",
                      "/plugin/catalog/books?readStatus=finished&sort=title&size=" + std::to_string(PAGE_SIZE) +
                          "&page=" + std::to_string(page),
                      {}, filter, data));
      if (result != UploadResult::Done) return result;
      const auto items = data["items"].as<JsonArrayConst>();
      if (page == 1) {
        total = std::min(data["total"] | uint32_t{0}, MAX_BOOKS);
        if (!total) break;
        bookMemory = HalMemory::allocatePsram(total * sizeof(Elsewhere::FinishedBook));
        if (!bookMemory) return fail("finished books");
        books = reinterpret_cast<Elsewhere::FinishedBook*>(bookMemory.get());
      }
      if (items.isNull() || !items.size()) break;

      JsonDocument dates;
      if (dated) {
        std::string body = R"({"ids":[)";
        for (JsonObjectConst item : items) {
          if (body.back() != '[') body += ',';
          body += std::to_string(item["id"] | int64_t{0});
        }
        body += "]}";
        const auto answer = check(fetch("POST", "/plugin/catalog/books/device", body, dateFilter, dates));
        if (answer == UploadResult::Failed) return answer;
        dated = answer == UploadResult::Done;
      }
      for (JsonObjectConst item : items) {
        if (bookCount == total) break;
        addFinished(item, dates["items"].as<JsonArrayConst>());
      }
      if (cancelled && cancelled()) return UploadResult::Cancelled;
    }
    return UploadResult::Done;
  }

  void addFinished(JsonObjectConst item, JsonArrayConst dates) {
    const auto id = item["id"] | int64_t{0};
    if (id <= 0) return;
    auto& book = books[bookCount++];
    book = {};
    const LocalBook* own = nullptr;
    for (uint32_t n = localCount; n-- && !own;)
      if (local[n].id == id) own = local + n;
    if (own)
      std::memcpy(book.document, own->document, sizeof(book.document));
    else
      std::snprintf(book.document, sizeof(book.document), "%032" PRIx64, static_cast<uint64_t>(id));
    readingstats::copyText(book.title, sizeof(book.title), item["title"] | "");
    readingstats::copyText(book.author, sizeof(book.author), item["authors"][0] | "");
    for (JsonObjectConst date : dates) {
      if ((date["id"] | int64_t{0}) != id) continue;
      book.day = readingstats::cloud::jsonDay(std::string(date["finishedAt"] | "").substr(0, 10).c_str());
      break;
    }
  }

  UploadResult subtractUploaded() {
    if (elsewhere.empty()) return UploadResult::Done;
    const auto end = uploadedThrough(journal, *record, target.account);
    if (!journal.begin()) return UploadResult::Failed;
    ScanResult status;
    while ((status = journal.next(*record)) != ScanResult::Finished) {
      if (status == ScanResult::Error) return UploadResult::Failed;
      if (status != ScanResult::Record) continue;
      if (journal.recordOffset() >= end) break;
      const auto* book = record->kind == RecordKind::Session ? findLocal(record->book.document) : nullptr;
      if (!book || !book->id) continue;
      int day = record->localDay - firstDay;
      uint32_t at = record->secondOfDay;
      for (uint32_t left = record->seconds; left; ++day, at = 0) {
        const auto part = std::min(left, 86400 - at);
        if (day >= 0 && day < static_cast<int>(elsewhere.size())) elsewhere[day] -= static_cast<int32_t>(part);
        left -= part;
      }
    }
    // BookOrbit may place a session on the next or previous day when its time zone differs.
    for (size_t n = 0; n < elsewhere.size(); ++n) {
      if (elsewhere[n] >= 0) continue;
      if (n + 1 < elsewhere.size()) settle(elsewhere[n], elsewhere[n + 1]);
      if (n) settle(elsewhere[n], elsewhere[n - 1]);
    }
    return UploadResult::Done;
  }

  static void settle(int32_t& missing, int32_t& extra) {
    if (missing >= 0 || extra <= 0) return;
    const auto moved = std::min(-missing, extra);
    missing += moved;
    extra -= moved;
  }

  void keepOlderDays() {
    const auto previous = makeUniqueNoThrow<Elsewhere>();
    if (previous && previous->open(target.account))
      for (uint32_t n = 0; n < previous->dayCount(); ++n) {
        const auto day = previous->dayAt(n);
        if (!elsewhere.empty() && day.localDay >= firstDay) break;
        days.push_back({day.localDay, day.seconds});
      }
    for (size_t n = 0; n < elsewhere.size(); ++n)
      if (elsewhere[n] >= MIN_DAY_SECONDS)
        days.push_back({firstDay + static_cast<int32_t>(n), static_cast<uint32_t>(elsewhere[n])});
  }
};

}  // namespace

UploadResult pullReading(readingstats::Repository& journal, const UploadTarget& target, const Fetch& fetch,
                         const std::function<bool()>& cancelled) {
  return Pull(journal, target, fetch, cancelled).run();
}

bool pullDue(uint64_t account, int64_t now) {
  if (now <= 0) return false;
  if (!Storage.exists(SCHEDULE)) return true;
  HalFile file;
  Schedule saved;
  return !Storage.openFileForRead("ORBIT", SCHEDULE, file) ||
         file.read(reinterpret_cast<uint8_t*>(&saved), sizeof(saved)) != static_cast<int>(sizeof(saved)) ||
         saved.account != account || now >= saved.next || saved.next - now > PULL_INTERVAL;
}

void pullAgainAfter(uint64_t account, int64_t now, int64_t seconds) {
  if (now <= 0) return;
  const Schedule saved{account, now + seconds};
  HalFile file;
  if (!Storage.openFileForWrite("ORBIT", SCHEDULE, file) ||
      file.write(reinterpret_cast<const uint8_t*>(&saved), sizeof(saved)) != sizeof(saved) || !file.close())
    LOG_ERR("ORBIT", "Could not save the next statistics pull");
}

}  // namespace bookorbit
