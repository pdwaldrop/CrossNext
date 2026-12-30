#include <Logging.h>
#include <Memory.h>

#include "BookOrbit.h"
#include "BookOrbitConnection.h"
#include "BookOrbitHighlights.h"
#include "BookOrbitStats.h"
#include "BookOrbitStatsPull.h"
#include "ClippingStore.h"
#include "apps_local/reading/ReadingStatsStore.h"

namespace bookorbit {
namespace {

std::unique_ptr<readingstats::Repository> openJournal() {
  auto journal = makeUniqueNoThrow<readingstats::Repository>();
  if (!journal) LOG_ERR("ORBIT", "OOM: reading statistics workspace");
  return journal;
}

}  // namespace

UploadResult syncReadingStats(const Store& account, const std::function<bool()>& cancelled) {
  if (!account.syncStats || !account.configured()) return UploadResult::Done;
  const auto journal = openJournal();
  if (!journal) return UploadResult::Failed;
  Connection connection(account, cancelled);
  return uploadSessions(
      *journal, connection.target,
      [&](const std::string& body, std::string& response) {
        return connection.post("/plugin/page-stats", body, response);
      },
      cancelled);
}

UploadResult pullReadingStats(const Store& account, const std::function<bool()>& cancelled) {
  if (!account.pullsStats()) return UploadResult::Done;
  const auto journal = openJournal();
  if (!journal) return UploadResult::Failed;
  Connection connection(account, cancelled);
  return pullReading(
      *journal, connection.target,
      [&](const char* method, const std::string& path, const std::string& body, const JsonDocument& filter,
          JsonDocument& result) { return connection.fetch(method, path, body, filter, result); },
      cancelled);
}

UploadResult syncHighlights(const Store& account, ClippingStore& clippings, const std::string& documentHash,
                            const BookOpener& openBook, const std::function<bool()>& cancelled) {
  if (!account.syncsHighlights(clippings.hasClippings()) || !account.configured()) return UploadResult::Done;
  Connection connection(account, cancelled);
  return exchangeHighlights(
      clippings, documentHash, connection.target, {account.syncHighlights, account.pullHighlights}, openBook,
      [&](const char* method, const std::string& path, const std::string& body, const JsonDocument& filter,
          JsonDocument& result) { return connection.fetch(method, path, body, filter, result); },
      cancelled);
}

}  // namespace bookorbit
