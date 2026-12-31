#include "LookupLog.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <TrustedTime.h>
#include <esp_app_desc.h>

namespace onlinelookup {

const char* statusName(const Status status) {
  static constexpr const char* NAMES[] = {"ok",   "no match",   "failed",    "key rejected", "model missing",
                                          "busy", "low memory", "cancelled", "only book"};
  return NAMES[static_cast<size_t>(status)];
}

void logLookup(const char* source, const Passage& passage, const char* outcome, const Answer& answer,
               const std::string& named) {
  constexpr char PATH[] = "/lookup-log.jsonl";
  constexpr size_t MAX_BYTES = 1024 * 1024;
  if (!Storage.exists(PATH)) return;
  HalFile file;
  if (!Storage.openFileForAppend("LOOKUP", PATH, file) || file.size() > MAX_BYTES) return;
  JsonDocument doc;
  doc["time"] = trustedtime::trustedNow();
  char build[9];
  esp_app_get_elf_sha256(build, sizeof(build));
  doc["build"] = build;
  doc["source"] = source;
  doc["query"] = passage.selection;
  doc["outcome"] = outcome;
  if (!named.empty()) doc["named"] = named;
  doc["title"] = answer.title;
  doc["text"] = answer.text;
  doc["sentence"] = passage.sentence;
  doc["book"] = passage.book;
  doc["chapter"] = passage.chapter;
  doc["percent"] = passage.percent;
  serializeJson(doc, file);
  file.print('\n');
}

}  // namespace onlinelookup
