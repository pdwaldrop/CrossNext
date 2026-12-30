#include "ReadingStatsElsewhere.h"

#include <BufferedFile.h>
#include <Logging.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace readingstats {
namespace {

constexpr char PATH[] = "/.crosspoint/reading-history/elsewhere.bin";
constexpr char TEMPORARY[] = "/.crosspoint/reading-history/elsewhere.tmp";
constexpr uint32_t MAX_BOOKS = 20000;
constexpr uint32_t MAX_DAYS = 36600;
constexpr uint32_t MAX_LOCAL_BOOKS = 4096;

struct Header {
  char magic[4] = {'C', 'R', 'E', '1'};
  uint32_t longest = 0;
  uint64_t account = 0;
  uint32_t days = 0;
  uint32_t books = 0;
  uint32_t reserved = 0;
  uint32_t check = 0;
};
static_assert(sizeof(Header) == 32 && sizeof(Elsewhere::Day) == 8 && sizeof(Elsewhere::FinishedBook) == 232);

uint32_t headerCheck(const Header& header) {
  return checksum(reinterpret_cast<const uint8_t*>(&header), offsetof(Header, check));
}

void keyFor(const char* document, uint8_t* key) {
  const auto nibble = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
  for (int n = 0; n < 16; ++n) key[n] = (nibble(document[2 * n]) << 4) | nibble(document[2 * n + 1]);
}

}  // namespace

bool Elsewhere::save(uint64_t account, uint32_t longestStreak, const Day* days, uint32_t dayCount, FinishedBook* books,
                     uint32_t bookCount) {
  std::qsort(books, bookCount, sizeof(FinishedBook), [](const void* a, const void* b) {
    return std::strcmp(static_cast<const FinishedBook*>(a)->document, static_cast<const FinishedBook*>(b)->document);
  });
  Header header;
  header.longest = longestStreak;
  header.account = account;
  header.days = dayCount;
  header.books = bookCount;
  header.check = headerCheck(header);
  const size_t dayBytes = dayCount * sizeof(Day), bookBytes = bookCount * sizeof(FinishedBook);
  if (!Storage.ensureDirectoryExists("/.crosspoint/reading-history")) return false;
  {
    HalFile file;
    if (!Storage.openFileForWrite("STATS", TEMPORARY, file) ||
        file.write(reinterpret_cast<const uint8_t*>(&header), sizeof(header)) != sizeof(header) ||
        (dayBytes && file.write(reinterpret_cast<const uint8_t*>(days), dayBytes) != dayBytes) ||
        (bookBytes && file.write(reinterpret_cast<const uint8_t*>(books), bookBytes) != bookBytes) || !file.close())
      return false;
  }
  return Storage.replaceFile(TEMPORARY, PATH);
}

bool Elsewhere::open(uint64_t account, uint64_t journalRecords) {
  entries = nullptr;
  longest = days = books = count = capacity = 0;
  last = -1;
  if (!Storage.exists(PATH)) return false;
  HalFile file;
  Header header;
  if (!Storage.openFileForRead("STATS", PATH, file) ||
      file.read(reinterpret_cast<uint8_t*>(&header), sizeof(header)) != static_cast<int>(sizeof(header)) ||
      std::memcmp(header.magic, Header{}.magic, sizeof(header.magic)) || header.check != headerCheck(header) ||
      header.account != account || header.days > MAX_DAYS || header.books > MAX_BOOKS ||
      file.fileSize64() !=
          sizeof(header) + uint64_t(header.days) * sizeof(Day) + uint64_t(header.books) * sizeof(FinishedBook))
    return false;

  const uint32_t room = header.books + static_cast<uint32_t>(std::min<uint64_t>(journalRecords, MAX_LOCAL_BOOKS));
  const size_t dayBytes = header.days * sizeof(Day);
  dayMemory = HalMemory::allocatePsram(std::max<size_t>(dayBytes, 1));
  entryMemory = HalMemory::allocatePsram(std::max<size_t>(room * sizeof(Entry), 1));
  if (!dayMemory || !entryMemory) {
    LOG_ERR("STATS", "OOM: reading elsewhere");
    return false;
  }
  if (file.read(dayMemory.get(), dayBytes) != static_cast<int>(dayBytes)) return false;
  auto* index = reinterpret_cast<Entry*>(entryMemory.get());
  serialization::BufferedFileReader input(file, 2048);
  FinishedBook book;
  for (uint32_t n = 0; n < header.books; ++n) {
    if (input.read(reinterpret_cast<uint8_t*>(&book), sizeof(book)) != static_cast<int>(sizeof(book)) ||
        !std::memchr(book.document, 0, sizeof(book.document)) || !validDocument(book.document))
      return false;
    index[n] = {.document = {}, .offset = 0, .day = book.day, .remote = n + 1, .hidden = 0};
    keyFor(book.document, index[n].document);
  }
  entries = index;
  capacity = room;
  longest = header.longest;
  days = header.days;
  books = count = header.books;
  return true;
}

Record Elsewhere::dayAt(uint32_t index) const {
  const auto& day = reinterpret_cast<const Day*>(dayMemory.get())[index];
  Record record;
  record.localDay = day.day;
  record.seconds = day.seconds;
  return record;
}

Elsewhere::Entry* Elsewhere::find(const uint8_t* document) const {
  const auto before = [](const Entry& entry, const uint8_t* key) { return std::memcmp(entry.document, key, 16) < 0; };
  auto* const end = entries + books;
  auto* entry = std::lower_bound(entries, end, document, before);
  if (entry != end && !std::memcmp(entry->document, document, 16)) return entry;
  for (entry = end; entry != entries + count; ++entry)
    if (!std::memcmp(entry->document, document, 16)) return entry;
  return nullptr;
}

void Elsewhere::add(const Record& record, uint64_t offset) {
  if (!validDocument(record.book.document)) return;
  uint8_t key[16];
  keyFor(record.book.document, key);
  auto* entry = last >= 0 && !std::memcmp(entries[last].document, key, 16) ? entries + last : find(key);
  if (!entry) {
    if (!record.book.completed) return;
    if (count == capacity) {
      LOG_ERR("STATS", "Finished book index full");
      return;
    }
    entry = entries + count++;
    *entry = {};
    std::memcpy(entry->document, key, sizeof(key));
  }
  last = static_cast<int>(entry - entries);
  entry->offset = offset;
  if (record.kind == RecordKind::Reopen) {
    entry->hidden = entry->day <= record.localDay;
  } else if (record.book.completed) {
    entry->hidden = 0;
    const int completedNow =
        record.firstCompletion
            ? record.localDay + static_cast<int>((uint64_t(record.secondOfDay) + record.seconds) / 86400)
            : 0;
    entry->day = std::max({entry->day, int32_t{record.book.finishedDay}, int32_t{completedNow}});
  }
}

void Elsewhere::finishScan(RecordedYears& years) {
  auto* const end = std::remove_if(entries, entries + count, [](const Entry& entry) { return entry.hidden; });
  count = static_cast<uint32_t>(end - entries);
  std::qsort(entries, count, sizeof(Entry), [](const void* first, const void* second) {
    const auto &a = *static_cast<const Entry*>(first), &b = *static_cast<const Entry*>(second);
    if (a.day != b.day) return a.day < b.day ? 1 : -1;
    if (a.offset != b.offset) return a.offset < b.offset ? 1 : -1;
    return static_cast<int>(b.remote) - static_cast<int>(a.remote);
  });
  books = 0;
  last = -1;
  for (auto* entry = entries; entry != end; ++entry) years.addDay(entry->day);
}

void Elsewhere::countFinished(PeriodStats& stats) const {
  stats.completed = 0;
  std::memset(stats.annualCompleted, 0, sizeof(stats.annualCompleted));
  for (uint32_t n = 0; n < count && entries[n].day >= stats.first; ++n) {
    if (entries[n].day > stats.last) continue;
    ++stats.completed;
    if (stats.annual) ++stats.annualCompleted[dateFromDay(entries[n].day).month - 1];
  }
}

bool Elsewhere::readFinished(int index, Repository& journal, Record& scratch, Book& out) {
  if (index < 0 || index >= finished()) return false;
  const auto& entry = entries[index];
  if (entry.offset) {
    const bool read = journal.beginFrom(entry.offset) && journal.next(scratch) == ScanResult::Record;
    journal.close();
    if (!read) return false;
    out = scratch.book;
  } else {
    HalFile file;
    FinishedBook book;
    if (!Storage.openFileForRead("STATS", PATH, file) ||
        !file.seek64(sizeof(Header) + uint64_t(days) * sizeof(Day) + uint64_t(entry.remote - 1) * sizeof(book)) ||
        file.read(reinterpret_cast<uint8_t*>(&book), sizeof(book)) != static_cast<int>(sizeof(book)))
      return false;
    book.title[sizeof(book.title) - 1] = book.author[sizeof(book.author) - 1] = 0;
    out = {};
    copyText(out.document, sizeof(out.document), book.document);
    copyText(out.title, sizeof(out.title), book.title);
    copyText(out.author, sizeof(out.author), book.author);
  }
  complete(out);
  return true;
}

bool Elsewhere::complete(Book& book) const {
  if (!validDocument(book.document)) return false;
  uint8_t key[16];
  keyFor(book.document, key);
  const auto* entry = find(key);
  if (!entry) return false;
  if (!book.completed) book.finishedEpoch = int64_t(entry->day) * 86400;
  book.completed = true;
  book.manuallyUnfinished = false;
  book.finishedDay = entry->day;
  book.progressBp = 10000;
  return true;
}

}  // namespace readingstats
