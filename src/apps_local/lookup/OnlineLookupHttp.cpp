#include <HalMemory.h>
#include <Logging.h>
#include <SecureHttpClient.h>

#include "../study/StudySyncRoots.h"
#include "OnlineLookup.h"

namespace onlinelookup {

Transport httpTransport(const std::function<bool()>& cancelled) {
  return [cancelled](const char* method, const std::string& url, const Headers& headers, const std::string& body,
                     std::string& response) {
    constexpr size_t MAX_RESPONSE = 32 * 1024;
    const auto heap = HalMemory::getDefaultHeap();
    if (heap.freeBytes < 45000 || heap.largestBlockBytes < 20000) {
      LOG_ERR("LOOKUP", "Insufficient heap");
      return transportError(Status::LowMemory);
    }
    freeink::SecureHttpClient http;
    // Only the request that carries a key needs a verified server; Wikipedia may use other roots.
    if (headers.empty())
      http.setInsecure();
    else
      http.setCACert(study::kBridgeCaRoots);
    http.setTimeout(20000);
    http.setUserAgent("CrossNext/" CROSSPOINT_VERSION " (https://github.com/manuelx900/CrossNext)");
    if (headers.empty()) http.setFollowRedirects(2);
    if (!http.begin(url)) return transportError(Status::Failed);
    for (const auto& header : headers) http.addHeader(header.first, header.second);
    const int status = http.sendRequest(
        method, body.empty() ? nullptr : reinterpret_cast<const uint8_t*>(body.data()), body.size(),
        [&response](const uint8_t* data, const size_t size) {
          if (size > MAX_RESPONSE - response.size()) return false;
          response.append(reinterpret_cast<const char*>(data), size);
          return true;
        },
        cancelled);
    LOG_INF("LOOKUP", "%s answered with HTTP %d", method, status);
    if (cancelled()) return transportError(Status::Cancelled);
    return status > 0 && http.responseComplete() ? status : transportError(Status::Failed);
  };
}

}  // namespace onlinelookup
