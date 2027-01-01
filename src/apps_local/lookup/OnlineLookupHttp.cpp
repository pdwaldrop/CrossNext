#include <Arduino.h>
#include <HalMemory.h>
#include <Logging.h>
#include <SecureHttpClient.h>

#include <cstdio>

#include "../study/StudySyncRoots.h"
#include "OnlineLookup.h"

namespace onlinelookup {

Transport httpTransport(const std::function<bool()>& cancelled, const uint32_t keyedLimitMs) {
  const auto begun = millis();
  bool keyedStalled = false, openStalled = false;
  return [cancelled, keyedLimitMs, begun, keyedStalled, openStalled](const char* method, const std::string& url,
                                                                     const Headers& headers, const std::string& body,
                                                                     std::string& response) mutable {
    constexpr size_t MAX_RESPONSE = 32 * 1024;
    constexpr uint32_t MAX_LOOKUP_MS = 20000, MAX_CONNECT_MS = 5000, QUICK_FAILURE_MS = 3000;
    const uint32_t limit = headers.empty() ? MAX_LOOKUP_MS : keyedLimitMs;
    const auto asked = millis();
    bool& stalled = headers.empty() ? openStalled : keyedStalled;
    if (stalled) return transportError(Status::Failed);
    const auto stop = [&] { return cancelled() || millis() - begun >= MAX_LOOKUP_MS || millis() - asked >= limit; };
    const auto heap = HalMemory::getDefaultHeap();
    if (heap.freeBytes < 45000 || heap.largestBlockBytes < 20000) {
      LOG_ERR("LOOKUP", "Insufficient heap");
      return transportError(Status::LowMemory);
    }
    const HalMemory::PreferPsram external;
    for (int attempt = 0;; ++attempt) {
      freeink::SecureHttpClient http;
      // Only the request that carries a key needs a verified server; Wikipedia may use other roots.
      if (headers.empty())
        http.setInsecure();
      else
        http.setCACert(study::kBridgeCaRoots);
      http.setTimeout(limit);
      http.setConnectTimeout(MAX_CONNECT_MS);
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
          stop);
      const auto internal = HalMemory::getInternalHeap();
      char report[128];
      std::snprintf(report, sizeof(report), "HTTP %d in %lu ms, internal heap %u, largest %u, lowest %u", status,
                    millis() - started, unsigned(internal.freeBytes), unsigned(internal.largestBlockBytes),
                    unsigned(internal.minFreeBytes));
      LOG_INF("LOOKUP", "%s: %s", method, report);
      if (cancelled()) return transportError(Status::Cancelled);
      if (status > 0 && http.responseComplete()) return status;
      stalled = millis() - started > QUICK_FAILURE_MS;
      if (attempt || stalled) {
        response = report;
        return transportError(Status::Failed);
      }
    }
  };
}

}  // namespace onlinelookup
