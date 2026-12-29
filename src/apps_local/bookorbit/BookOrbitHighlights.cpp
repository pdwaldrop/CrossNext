#include "BookOrbitHighlights.h"

#include <ChapterXPathResolver.h>
#include <HalStorage.h>
#include <LibraryFormat.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>

#include "ClippingStore.h"

namespace bookorbit {
namespace {

constexpr size_t MAX_BATCH = 20;
constexpr size_t MAX_BATCH_BYTES = 12 * 1024;
constexpr auto MAX_BATCH_TIME = std::chrono::seconds(4);

uint64_t fingerprint(const Clipping& clipping) {
  const uint32_t fields[] = {clipping.spineIndex,   clipping.startOffset, clipping.endOffset,
                             clipping.startPage,    clipping.endPage,     clipping.startWordIndex,
                             clipping.endWordIndex, clipping.timestamp,   clipping.textLength};
  return library::clixPathHash(reinterpret_cast<const char*>(fields), sizeof(fields));
}

struct SentHighlights {
  std::unique_ptr<uint64_t[]> items;
  size_t count = 0;

  bool contains(uint64_t item) const {
    return std::find(items.get(), items.get() + count, item) != items.get() + count;
  }

  bool load(const std::string& path, uint64_t account, size_t extra) {
    constexpr size_t MAX_ITEMS = 2 * CLIPPING_MAX_PER_BOOK;
    HalFile file;
    uint64_t owner = 0;
    if (Storage.exists(path.c_str()) && Storage.openFileForRead("ORBIT", path, file) &&
        file.read(&owner, sizeof(owner)) == static_cast<int>(sizeof(owner)) && owner == account)
      count = file.size() / sizeof(owner) - 1;
    if (count > MAX_ITEMS) count = 0;
    items = makeUniqueNoThrow<uint64_t[]>(count + extra);
    if (!items) return false;
    const size_t size = count * sizeof(items[0]);
    if (size && file.read(items.get(), size) != static_cast<int>(size)) count = 0;
    return true;
  }

  bool save(const std::string& path, uint64_t account) const {
    const size_t size = count * sizeof(items[0]);
    HalFile file;
    return Storage.openFileForWrite("ORBIT", path, file) &&
           file.write(reinterpret_cast<const uint8_t*>(&account), sizeof(account)) == sizeof(account) &&
           file.write(reinterpret_cast<const uint8_t*>(items.get()), size) == size && file.close();
  }
};

void appendString(std::string& body, const char* key, const char* value) {
  body.append(",\"").append(key).append("\":\"");
  for (; *value; ++value) {
    const char c = *value;
    if (static_cast<unsigned char>(c) < 0x20) {
      char escaped[7];
      snprintf(escaped, sizeof(escaped), "\\u%04x", c);
      body += escaped;
    } else {
      if (c == '"' || c == '\\') body += '\\';
      body += c;
    }
  }
  body += '"';
}

// BookOrbit treats an equal time with another start as a moved highlight, so undated quotes get distinct times.
void appendTime(std::string& body, const Clipping& clipping, uint64_t item) {
  constexpr time_t UNDATED_START = 946684800;
  constexpr uint32_t UNDATED_SPAN = 15 * 365 * 86400;
  const time_t time = clipping.timestamp ? static_cast<time_t>(clipping.timestamp)
                                         : UNDATED_START + static_cast<time_t>(item % UNDATED_SPAN);
  tm local{};
  localtime_r(&time, &local);
  char text[96];
  snprintf(text, sizeof(text), "{\"datetime\":\"%04d-%02d-%02d %02d:%02d:%02d\"", local.tm_year + 1900,
           local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec);
  body += text;
}

void appendRange(std::string& body, const std::shared_ptr<Epub>& book, const Clipping& clipping) {
  std::string start, end;
  if (clipping.startOffset < clipping.endOffset && clipping.endOffset != UINT32_MAX)
    start = ChapterXPathResolver::findXPathRangeForVisibleText(book, clipping.spineIndex, clipping.startOffset,
                                                               clipping.endOffset, end);
  else if (clipping.paragraphIndex != UINT16_MAX)
    start = ChapterXPathResolver::findXPathForParagraph(book, clipping.spineIndex, clipping.paragraphIndex);
  if (start.empty()) start = "/body/DocFragment[" + std::to_string(clipping.spineIndex + 1) + "]/body";
  appendString(body, "pos0", start.c_str());
  if (!end.empty()) appendString(body, "pos1", end.c_str());
}

}  // namespace

UploadResult uploadHighlights(const ClippingStore& clippings, const std::string& documentHash,
                              const UploadTarget& target, const BookOpener& openBook, const UploadPost& post,
                              const std::function<bool()>& cancelled) {
  const size_t count = clippings.clippingCount();
  if (!count) return UploadResult::Done;
  const std::string statePath = clippings.bookOrbitStatePath();
  SentHighlights sent;
  if (!sent.load(statePath, target.account, count)) {
    LOG_ERR("ORBIT", "OOM: highlight state");
    return UploadResult::Failed;
  }

  std::shared_ptr<Epub> book;
  std::string body, text, response;
  for (size_t index = 0; index < count;) {
    const size_t before = sent.count;
    const auto started = std::chrono::steady_clock::now();
    body.clear();
    for (; index < count && sent.count - before < MAX_BATCH && body.size() < MAX_BATCH_BYTES; ++index) {
      const Clipping& clipping = *clippings.clippingAt(index);
      const uint64_t item = fingerprint(clipping);
      if (!clipping.textLength || sent.contains(item)) continue;
      if (sent.count > before && std::chrono::steady_clock::now() - started >= MAX_BATCH_TIME) break;
      if (cancelled && cancelled()) return UploadResult::Cancelled;
      if (!book && !(book = openBook())) return UploadResult::Failed;
      if (!clippings.readClippingText(clipping, text)) return UploadResult::Failed;
      if (body.empty())
        body =
            beginUploadBody(target) + R"({"hash":")" + documentHash + R"(","keys":[],"keysComplete":false,"changes":[)";
      else
        body += ',';
      appendTime(body, clipping, item);
      body += R"(,"drawer":"lighten","posFormat":"xpointer")";
      appendRange(body, book, clipping);
      appendString(body, "text", text.c_str());
      if (clipping.chapterTitle[0]) appendString(body, "chapter", clipping.chapterTitle);
      body += '}';
      sent.items[sent.count++] = item;
    }
    if (body.empty()) break;
    body += "]}]}";

    response.clear();
    const int status = post(body, response);
    if (status == 404 || status == 405) return UploadResult::Unsupported;
    const auto answer = status >= 200 && status < 300 ? readUploadAnswer(response) : UploadAnswer::Invalid;
    if (answer == UploadAnswer::NoMatch) return UploadResult::Done;
    if (answer == UploadAnswer::Invalid)
      return cancelled && cancelled() ? UploadResult::Cancelled : UploadResult::Failed;
    if (!sent.save(statePath, target.account)) {
      LOG_ERR("ORBIT", "Could not save highlight state");
      return UploadResult::Failed;
    }
  }
  return UploadResult::Done;
}

}  // namespace bookorbit
