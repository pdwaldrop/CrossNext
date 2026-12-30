#pragma once

#include <HalMemory.h>

#include "ReadingStatsStore.h"

namespace readingstats {

// Reading done away from this device. It is added to the journal's totals and never written to it.
class Elsewhere {
 public:
  struct Day {
    int32_t day;
    uint32_t seconds;
  };
  struct FinishedBook {
    char document[33];
    char title[128];
    char author[64];
    int32_t day;
  };

  static bool save(uint64_t account, uint32_t longestStreak, const Day* days, uint32_t dayCount, FinishedBook* books,
                   uint32_t bookCount);

  bool open(uint64_t account, uint64_t journalRecords = 0);
  uint32_t longestStreak() const { return longest; }
  uint32_t dayCount() const { return days; }
  Record dayAt(uint32_t index) const;

  void add(const Record& record, uint64_t offset);
  void finishScan(RecordedYears& years);
  int finished() const { return static_cast<int>(count); }
  void countFinished(PeriodStats& stats) const;
  bool readFinished(int index, Repository& journal, Record& scratch, Book& out);
  bool complete(Book& book) const;

 private:
  struct Entry {
    uint8_t document[16];
    uint64_t offset;
    int32_t day;
    uint32_t remote : 31;
    uint32_t hidden : 1;
  };
  HalMemory::PsramBuffer dayMemory, entryMemory;
  Entry* entries = nullptr;
  uint32_t longest = 0, days = 0, books = 0, count = 0, capacity = 0;
  int last = -1;
  Entry* find(const uint8_t* document) const;
};

}  // namespace readingstats
