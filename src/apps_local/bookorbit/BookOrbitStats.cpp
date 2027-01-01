#include "BookOrbitStats.h"

#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cinttypes>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string_view>

#include "apps_local/reading/ReadingStatsStore.h"

namespace bookorbit {
namespace {

using readingstats::RecordKind;
using readingstats::ScanResult;

constexpr char CHECKPOINT[] = "/.crosspoint/bookorbit-stats.bin";
constexpr uint64_t JOURNAL_START = sizeof(readingstats::kJournalHeader);
constexpr int MAX_SESSIONS = 40;
constexpr uint32_t MAX_EVENT_SECONDS = 86400;
constexpr int PROGRESS_SCALE = 10000;
constexpr char MISSING[] = "/.crosspoint/bookorbit-missing.bin";
constexpr size_t HASH = 32;
constexpr size_t MAX_MISSING = 512;
constexpr size_t MATCH_BATCH = 50;
constexpr int64_t MISSING_INTERVAL = 12 * 3600;

// Journal offsets move when a book's statistics are reset. The fingerprint of the last sent
// record tells whether the offset still follows that record.
struct Checkpoint {
  uint64_t account = 0;
  uint64_t offset = JOURNAL_START;
  uint32_t lastRecord = 0;
  uint32_t check = 0;
};
static_assert(sizeof(Checkpoint) == 24);

uint32_t checkOf(const Checkpoint& checkpoint) {
  return readingstats::checksum(reinterpret_cast<const uint8_t*>(&checkpoint), offsetof(Checkpoint, check));
}

uint32_t fingerprint(const readingstats::Record& record) {
  uint8_t bytes[sizeof(record.book.document) + 8];
  std::memcpy(bytes, record.book.document, sizeof(record.book.document));
  std::memcpy(bytes + sizeof(record.book.document), &record.epoch, 8);
  return readingstats::checksum(bytes, sizeof(bytes));
}

bool loadCheckpoint(Checkpoint& checkpoint) {
  if (!Storage.exists(CHECKPOINT)) return false;
  HalFile file;
  return Storage.openFileForRead("ORBIT", CHECKPOINT, file) && file.fileSize64() == sizeof(checkpoint) &&
         file.read(reinterpret_cast<uint8_t*>(&checkpoint), sizeof(checkpoint)) ==
             static_cast<int>(sizeof(checkpoint)) &&
         checkpoint.check == checkOf(checkpoint);
}

bool saveCheckpoint(Checkpoint& checkpoint) {
  checkpoint.check = checkOf(checkpoint);
  HalFile file;
  return Storage.openFileForWrite("ORBIT", CHECKPOINT, file) &&
         file.write(reinterpret_cast<const uint8_t*>(&checkpoint), sizeof(checkpoint)) == sizeof(checkpoint) &&
         file.close();
}

bool resume(readingstats::Repository& journal, readingstats::Record& record, const Checkpoint& checkpoint) {
  if (checkpoint.offset < JOURNAL_START + readingstats::kRecordBytes) return false;
  return journal.beginFrom(checkpoint.offset - readingstats::kRecordBytes) &&
         journal.next(record) == ScanResult::Record && fingerprint(record) == checkpoint.lastRecord;
}

void addEvent(std::string& body, uint16_t progressBp, int64_t startTime, uint32_t seconds) {
  char event[112];
  snprintf(event, sizeof(event),
           "{\"page\":%u,\"startTime\":%" PRId64 ",\"durationSeconds\":%" PRIu32 ",\"totalPages\":%d}",
           static_cast<unsigned>(progressBp), startTime, seconds, PROGRESS_SCALE);
  body += event;
}

void addSession(std::string& body, const readingstats::Record& record) {
  const auto seconds = std::min(record.seconds, MAX_EVENT_SECONDS);
  // The second point carries no time. It gives BookOrbit the progress made in the session.
  addEvent(body, *record.startProgressBp, record.epoch, seconds);
  body += ',';
  addEvent(body, record.book.progressBp, record.epoch + seconds, 0);
}

bool contains(const std::string& hashes, const char* hash) {
  for (size_t at = 0; at < hashes.size(); at += HASH)
    if (!hashes.compare(at, HASH, hash)) return true;
  return false;
}

// Books that BookOrbit did not have when their sessions were sent.
struct MissingBooks {
  struct Header {
    uint64_t account = 0;
    int64_t nextCheck = 0;
    uint32_t bytes = 0;
    uint32_t check = 0;
  };
  static_assert(sizeof(Header) == 24);
  Header header;
  std::string hashes;

  uint32_t sum() const {
    return readingstats::checksum(reinterpret_cast<const uint8_t*>(&header), offsetof(Header, check)) ^
           readingstats::checksum(reinterpret_cast<const uint8_t*>(hashes.data()), hashes.size());
  }

  bool load(const uint64_t account) {
    HalFile file;
    if (Storage.exists(MISSING) && Storage.openFileForRead("ORBIT", MISSING, file) &&
        file.read(reinterpret_cast<uint8_t*>(&header), sizeof(header)) == static_cast<int>(sizeof(header)) &&
        header.account == account && header.bytes <= MAX_MISSING * HASH && header.bytes % HASH == 0) {
      hashes.resize(header.bytes);
      if (file.read(reinterpret_cast<uint8_t*>(hashes.data()), header.bytes) == static_cast<int>(header.bytes) &&
          header.check == sum())
        return true;
    }
    header = {.account = account};
    hashes.clear();
    return false;
  }

  bool save() {
    header.bytes = hashes.size();
    header.check = sum();
    HalFile file;
    if (Storage.openFileForWrite("ORBIT", MISSING, file) &&
        file.write(reinterpret_cast<const uint8_t*>(&header), sizeof(header)) == sizeof(header) &&
        file.write(reinterpret_cast<const uint8_t*>(hashes.data()), hashes.size()) == hashes.size() && file.close())
      return true;
    LOG_ERR("ORBIT", "Could not save the books missing from BookOrbit");
    return false;
  }

  bool add(const std::string& hash) {
    if (hash.size() != HASH || hashes.size() >= MAX_MISSING * HASH || contains(hashes, hash.c_str())) return false;
    hashes += hash;
    return true;
  }
};

class SessionUpload {
 public:
  SessionUpload(readingstats::Repository& journal, const UploadTarget& target, const UploadPost& post,
                const std::function<bool()>& cancelled)
      : journal(journal), target(target), post(post), cancelled(cancelled) {}

  UploadResult run(const int64_t now, bool checkMissing) {
    record = makeUniqueNoThrow<readingstats::Record>();
    if (!record) {
      LOG_ERR("ORBIT", "OOM: reading statistics record");
      return UploadResult::Failed;
    }
    const bool listed = missing.load(target.account);
    if (!loadCheckpoint(checkpoint) || checkpoint.account != target.account || !resume(journal, *record, checkpoint)) {
      checkpoint = {.account = target.account};
      if (!journal.begin()) return UploadResult::Failed;
    } else if (!listed) {
      if (!listSentBooks()) return UploadResult::Failed;
      if (checkBooks(now, false) != UploadResult::Done) missing.hashes.clear();
      if (!journal.beginFrom(checkpoint.offset)) return UploadResult::Failed;
    }
    const auto result = send(nullptr);
    if (result != UploadResult::Done || missing.hashes.empty()) return result;
    const auto next = missing.header.nextCheck;
    checkMissing |= arrived || (now > 0 && (now >= next || next - now > MISSING_INTERVAL));
    return checkMissing ? checkBooks(now, true) : result;
  }

 private:
  readingstats::Repository& journal;
  const UploadTarget& target;
  const UploadPost& post;
  const std::function<bool()>& cancelled;
  std::unique_ptr<readingstats::Record> record;
  Checkpoint checkpoint;
  MissingBooks missing;
  bool arrived = false;

  UploadResult failed() const { return cancelled && cancelled() ? UploadResult::Cancelled : UploadResult::Failed; }

  // Sessions sent before this list existed: only books BookOrbit still lacks are known to have lost theirs.
  bool listSentBooks() {
    if (!journal.begin()) return false;
    ScanResult status;
    while ((status = journal.next(*record)) != ScanResult::Finished) {
      if (status == ScanResult::Error) return false;
      if (status != ScanResult::Record) continue;
      if (journal.recordOffset() >= checkpoint.offset) break;
      if (record->kind == RecordKind::Session && record->startProgressBp) missing.add(record->book.document);
    }
    journal.close();
    return true;
  }

  static bool hasBook(const std::string& response, const std::string& hash) {
    return response.find(R"("hash":")" + hash) != std::string::npos;
  }

  bool noteAnswer(const std::string& response) {
    for (size_t at = 0; !arrived && at < missing.hashes.size(); at += HASH)
      arrived = hasBook(response, missing.hashes.substr(at, HASH));
    constexpr std::string_view UNMATCHED = R"("unmatched":[")";
    auto at = response.find(UNMATCHED);
    if (at == std::string::npos) return false;
    bool added = false;
    for (at += UNMATCHED.size(); at + HASH < response.size() && response[at + HASH] == '"'; at += HASH + 3) {
      added |= missing.add(response.substr(at, HASH));
      if (response[at + HASH + 1] != ',') break;
    }
    return added;
  }

  UploadResult checkBooks(const int64_t now, const bool resend) {
    std::string found, absent;
    for (size_t at = 0; at < missing.hashes.size(); at += MATCH_BATCH * HASH) {
      if (cancelled && cancelled()) return UploadResult::Cancelled;
      const auto end = std::min(missing.hashes.size(), at + MATCH_BATCH * HASH);
      std::string body = beginDeviceBody(target) + R"(,"hashes":[)";
      for (size_t n = at; n < end; n += HASH) body.append(n > at ? ",\"" : "\"").append(missing.hashes, n, HASH) += '"';
      body += "]}";
      std::string response;
      const int status = post("/plugin/match-check", body, response);
      if (status < 200 || status >= 300 || !response.starts_with(R"({"matches":[)")) return failed();
      for (size_t n = at; n < end; n += HASH) {
        const auto hash = missing.hashes.substr(n, HASH);
        (hasBook(response, hash) ? found : absent) += hash;
      }
    }
    missing.hashes = std::move(absent);
    missing.header.nextCheck = now > 0 ? now + MISSING_INTERVAL : 0;
    if (resend && !found.empty()) {
      if (!journal.begin()) return UploadResult::Failed;
      const auto result = send(&found);
      if (result != UploadResult::Done) return result;
    }
    return missing.save() ? UploadResult::Done : UploadResult::Failed;
  }

  // Sends new sessions, or the earlier ones of only these books again.
  UploadResult send(const std::string* only) {
    auto through = only ? JOURNAL_START : checkpoint.offset;
    const auto end = only ? checkpoint.offset : UINT64_MAX;
    bool finished = false;
    while (!finished) {
      if (cancelled && cancelled()) {
        journal.close();
        return UploadResult::Cancelled;
      }
      std::string body = beginUploadBody(target);
      char book[sizeof(record->book.document)] = {};
      int sessions = 0;
      const auto sentThrough = through;
      while (sessions < MAX_SESSIONS) {
        const auto status = through < end ? journal.next(*record) : ScanResult::Finished;
        if (status == ScanResult::Error) {
          journal.close();
          return UploadResult::Failed;
        }
        if (status == ScanResult::Finished) {
          finished = true;
          break;
        }
        if (status != ScanResult::Record) continue;
        // Without a start position, BookOrbit cannot match a session to the copy a plugin sent.
        if (record->kind == RecordKind::Session && record->startProgressBp &&
            (!only || contains(*only, record->book.document))) {
          if (std::strcmp(book, record->book.document) != 0) {
            std::memcpy(book, record->book.document, sizeof(book));
            body.append(sessions ? R"(]},{"hash":")" : R"({"hash":")").append(book).append(R"(","events":[)");
          } else {
            body += ',';
          }
          addSession(body, *record);
          ++sessions;
        }
        through = journal.recordOffset() + readingstats::kRecordBytes;
        if (!only) checkpoint.lastRecord = fingerprint(*record);
      }
      journal.close();
      if (through == sentThrough) break;
      if (sessions) {
        body += "]}]}";
        std::string response;
        const int status = post("/plugin/page-stats", body, response);
        if (status == 404 || status == 405) return UploadResult::Unsupported;
        if (status < 200 || status >= 300 || readUploadAnswer(response) == UploadAnswer::Invalid) return failed();
        if (noteAnswer(response) && !only && !missing.save()) return UploadResult::Failed;
      }
      if (!only) {
        checkpoint.offset = through;
        if (!saveCheckpoint(checkpoint)) {
          LOG_ERR("ORBIT", "Could not save statistics checkpoint");
          return UploadResult::Failed;
        }
      }
      if (!finished && !journal.beginFrom(through)) return UploadResult::Failed;
    }
    return UploadResult::Done;
  }
};

}  // namespace

UploadResult uploadSessions(readingstats::Repository& journal, const UploadTarget& target, const UploadPost& post,
                            const std::function<bool()>& cancelled, const int64_t now, const bool checkMissing) {
  return SessionUpload(journal, target, post, cancelled).run(now, checkMissing);
}

uint64_t uploadedThrough(readingstats::Repository& journal, readingstats::Record& scratch, uint64_t account) {
  Checkpoint checkpoint;
  const bool valid =
      loadCheckpoint(checkpoint) && checkpoint.account == account && resume(journal, scratch, checkpoint);
  journal.close();
  return valid ? checkpoint.offset : JOURNAL_START;
}

void forgetUploadedSessions() {
  if (Storage.exists(CHECKPOINT) && !Storage.remove(CHECKPOINT))
    LOG_ERR("ORBIT", "Could not clear statistics checkpoint");
}

}  // namespace bookorbit
