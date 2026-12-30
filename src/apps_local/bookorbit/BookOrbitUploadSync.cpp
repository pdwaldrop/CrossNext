#include <Logging.h>
#include <Memory.h>
#include <TrustedTime.h>

#include "BookOrbit.h"
#include "BookOrbitConnection.h"
#include "BookOrbitHighlights.h"
#include "BookOrbitStats.h"
#include "BookOrbitStatsPull.h"
#include "ClippingStore.h"
#include "apps_local/reading/ReadingStatsStore.h"

namespace bookorbit {
namespace {

constexpr uint32_t REFRESH_BUDGET_MS = 8000;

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
  const auto result = pullReading(
      *journal, connection.target,
      [&](const char* method, const std::string& path, const std::string& body, const JsonDocument& filter,
          JsonDocument& result) { return connection.fetch(method, path, body, filter, result); },
      cancelled);
  if (result == UploadResult::Done) pullAgainAfter(connection.target.account, trustedtime::trustedNow(), PULL_INTERVAL);
  return result;
}

void refreshReadingStats(const Store& account, const std::function<bool()>& cancelled) {
  const auto now = trustedtime::trustedNow();
  if (!account.pullsStats() || !pullDue(account.accountId(), now)) return;
  pullAgainAfter(account.accountId(), now, PULL_RETRY);
  const auto started = millis();
  pullReadingStats(account, [&] { return cancelled() || millis() - started >= REFRESH_BUDGET_MS; });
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
