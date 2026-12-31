#include <Arduino.h>
#include <HalMemory.h>
#include <Logging.h>
#include <SecureHttpClient.h>

#include <cstdio>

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
    const HalMemory::PreferPsram external(128);
    for (int attempt = 0;; ++attempt) {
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
      response.clear();
      const auto started = millis();
      const int status = http.sendRequest(
          method, body.empty() ? nullptr : reinterpret_cast<const uint8_t*>(body.data()), body.size(),
          [&response](const uint8_t* data, const size_t size) {
            if (size > MAX_RESPONSE - response.size()) return false;
            response.append(reinterpret_cast<const char*>(data), size);
            return true;
          },
          cancelled);
      const auto internal = HalMemory::getInternalHeap();
      char report[128];
      std::snprintf(report, sizeof(report), "HTTP %d in %lu ms, internal heap %u, largest %u, lowest %u", status,
                    millis() - started, unsigned(internal.freeBytes), unsigned(internal.largestBlockBytes),
                    unsigned(internal.minFreeBytes));
      LOG_INF("LOOKUP", "%s: %s", method, report);
      if (cancelled()) return transportError(Status::Cancelled);
      if (status > 0 && http.responseComplete()) return status;
      if (attempt || millis() - started > 10000) {
        response = report;
        return transportError(Status::Failed);
      }
    }
  };
}

}  // namespace onlinelookup
