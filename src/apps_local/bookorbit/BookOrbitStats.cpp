#include "BookOrbitStats.h"

#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>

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

// Journal offsets move when a book's statistics are reset. The fingerprint of the last sent
// record tells whether the offset still follows that record.
struct Checkpoint {
  uint64_t account = 0;
  uint64_t offset = JOURNAL_START;
  uint32_t lastRecord = 0;
};
constexpr size_t CHECKPOINT_BYTES = 24;

void put(uint8_t* out, uint64_t value, int size) {
  for (int i = 0; i < size; ++i) out[i] = static_cast<uint8_t>(value >> (i * 8));
}

uint64_t get(const uint8_t* in, int size) {
  uint64_t value = 0;
  for (int i = 0; i < size; ++i) value |= uint64_t(in[i]) << (i * 8);
  return value;
}

uint32_t fingerprint(const readingstats::Record& record) {
  uint8_t bytes[sizeof(record.book.document) + 8];
  std::memcpy(bytes, record.book.document, sizeof(record.book.document));
  put(bytes + sizeof(record.book.document), static_cast<uint64_t>(record.epoch), 8);
  return readingstats::checksum(bytes, sizeof(bytes));
}

bool loadCheckpoint(Checkpoint& checkpoint) {
  if (!Storage.exists(CHECKPOINT)) return false;
  HalFile file;
  uint8_t bytes[CHECKPOINT_BYTES];
  if (!Storage.openFileForRead("ORBIT", CHECKPOINT, file) || file.fileSize64() != sizeof(bytes) ||
      file.read(bytes, sizeof(bytes)) != static_cast<int>(sizeof(bytes)) ||
      get(bytes + 20, 4) != readingstats::checksum(bytes, 20))
    return false;
  checkpoint.account = get(bytes, 8);
  checkpoint.offset = get(bytes + 8, 8);
  checkpoint.lastRecord = static_cast<uint32_t>(get(bytes + 16, 4));
  return true;
}

bool saveCheckpoint(const Checkpoint& checkpoint) {
  uint8_t bytes[CHECKPOINT_BYTES];
  put(bytes, checkpoint.account, 8);
  put(bytes + 8, checkpoint.offset, 8);
  put(bytes + 16, checkpoint.lastRecord, 4);
  put(bytes + 20, readingstats::checksum(bytes, 20), 4);
  HalFile file;
  return Storage.openFileForWrite("ORBIT", CHECKPOINT, file) && file.write(bytes, sizeof(bytes)) == sizeof(bytes) &&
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

}  // namespace

UploadResult uploadSessions(readingstats::Repository& journal, const UploadTarget& target, const UploadPost& post,
                            const std::function<bool()>& cancelled) {
  const auto workspace = makeUniqueNoThrow<readingstats::Record>();
  if (!workspace) {
    LOG_ERR("ORBIT", "OOM: reading statistics record");
    return UploadResult::Failed;
  }
  auto& record = *workspace;
  Checkpoint checkpoint;
  if (!loadCheckpoint(checkpoint) || checkpoint.account != target.account || !resume(journal, record, checkpoint)) {
    checkpoint = {.account = target.account};
    if (!journal.begin()) return UploadResult::Failed;
  }

  bool finished = false;
  while (!finished) {
    if (cancelled && cancelled()) {
      journal.close();
      return UploadResult::Cancelled;
    }
    std::string body = beginUploadBody(target);
    char book[sizeof(record.book.document)] = {};
    int sessions = 0;
    const auto sentThrough = checkpoint.offset;
    while (sessions < MAX_SESSIONS) {
      const auto status = journal.next(record);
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
      if (record.kind == RecordKind::Session && record.startProgressBp) {
        if (std::strcmp(book, record.book.document) != 0) {
          std::memcpy(book, record.book.document, sizeof(book));
          body.append(sessions ? R"(]},{"hash":")" : R"({"hash":")").append(book).append(R"(","events":[)");
        } else {
          body += ',';
        }
        addSession(body, record);
        ++sessions;
      }
      checkpoint.offset = journal.recordOffset() + readingstats::kRecordBytes;
      checkpoint.lastRecord = fingerprint(record);
    }
    journal.close();
    if (checkpoint.offset == sentThrough) break;
    if (sessions) {
      body += "]}]}";
      std::string response;
      const int status = post(body, response);
      if (status == 404 || status == 405) return UploadResult::Unsupported;
      if (status < 200 || status >= 300 || readUploadAnswer(response) == UploadAnswer::Invalid)
        return cancelled && cancelled() ? UploadResult::Cancelled : UploadResult::Failed;
    }
    if (!saveCheckpoint(checkpoint)) {
      LOG_ERR("ORBIT", "Could not save statistics checkpoint");
      return UploadResult::Failed;
    }
    if (!finished && !journal.beginFrom(checkpoint.offset)) return UploadResult::Failed;
  }
  return UploadResult::Done;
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
