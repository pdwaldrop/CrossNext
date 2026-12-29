#include <HalMemory.h>
#include <LibraryFormat.h>
#include <Logging.h>
#include <Memory.h>
#include <SecureHttpClient.h>

#include <algorithm>

#include "BookOrbit.h"
#include "BookOrbitHighlights.h"
#include "BookOrbitStats.h"
#include "ClippingStore.h"
#include "apps_local/reading/ReadingStatsStore.h"

namespace bookorbit {
namespace {

class Connection {
 public:
  Connection(const Store& account, const char* path, const std::function<bool()>& cancelled)
      : endpoint(account.endpoint(cancelled)), url(endpoint.baseUrl + path), cancelled(cancelled) {
    const std::string identity = account.url + '\n' + account.username;
    target = {library::clixPathHash(identity.data(), identity.size()), endpoint.deviceId,
              std::string(CROSSPOINT_VERSION).substr(0, 20)};
  }

  int post(const std::string& body, std::string& response) {
    if (!http) {
      const auto heap = HalMemory::getDefaultHeap();
      if (heap.freeBytes >= 45000 && heap.largestBlockBytes >= 20000)
        http = makeUniqueNoThrow<freeink::SecureHttpClient>();
      if (!http) {
        LOG_ERR("ORBIT", "Insufficient heap for upload");
        return -1;
      }
      http->setInsecure();
      http->setTimeout(8000);
    }
    if (!http->begin(url)) return -1;
    http->addHeader("Content-Type", "application/json");
    http->addHeader("x-auth-user", endpoint.username);
    http->addHeader("x-auth-key", endpoint.authKey);
    constexpr size_t MAX_RESPONSE = 256;
    const int status = http->sendRequest(
        "POST", reinterpret_cast<const uint8_t*>(body.data()), body.size(),
        [&response](const uint8_t* data, size_t size) {
          response.append(reinterpret_cast<const char*>(data), std::min(size, MAX_RESPONSE - response.size()));
          return true;
        },
        cancelled);
    LOG_INF("ORBIT", "Upload answered with HTTP %d", status);
    return http->responseComplete() && !http->aborted() ? status : -1;
  }

  UploadTarget target;

 private:
  const KOReaderEndpoint endpoint;
  const std::string url;
  const std::function<bool()>& cancelled;
  std::unique_ptr<freeink::SecureHttpClient> http;
};

}  // namespace

UploadResult syncReadingStats(const Store& account, const std::function<bool()>& cancelled) {
  if (!account.syncStats || !account.configured()) return UploadResult::Done;
  const auto journal = makeUniqueNoThrow<readingstats::Repository>();
  if (!journal) {
    LOG_ERR("ORBIT", "OOM: reading statistics workspace");
    return UploadResult::Failed;
  }
  Connection connection(account, "/plugin/page-stats", cancelled);
  return uploadSessions(
      *journal, connection.target,
      [&](const std::string& body, std::string& response) { return connection.post(body, response); }, cancelled);
}

UploadResult syncHighlights(const Store& account, const ClippingStore& clippings, const std::string& documentHash,
                            const BookOpener& openBook, const std::function<bool()>& cancelled) {
  if (!account.syncHighlights || !account.configured() || !clippings.hasClippings()) return UploadResult::Done;
  Connection connection(account, "/plugin/annotations/exchange", cancelled);
  return uploadHighlights(
      clippings, documentHash, connection.target, openBook,
      [&](const std::string& body, std::string& response) { return connection.post(body, response); }, cancelled);
}

}  // namespace bookorbit
