#include "BookOrbitConnection.h"

#include <Logging.h>
#include <Memory.h>
#include <SecureHttpClient.h>

#include <algorithm>
#include <cstring>

#include "BookOrbit.h"

namespace bookorbit {

Connection::Connection(const Store& account, const std::function<bool()>& cancelled)
    : target{account.accountId(), {}, std::string(CROSSPOINT_VERSION).substr(0, 20)},
      endpoint(account.endpoint(cancelled)),
      cancelled(cancelled) {
  target.deviceId = endpoint.deviceId;
}

Connection::~Connection() = default;

int Connection::send(const char* method, const std::string& path, const std::string& body,
                     const std::function<bool(const uint8_t*, size_t)>& receive) {
  if (!http) {
    const auto heap = HalMemory::getDefaultHeap();
    if (heap.freeBytes >= 45000 && heap.largestBlockBytes >= 20000)
      http = makeUniqueNoThrow<freeink::SecureHttpClient>();
    if (!http) {
      LOG_ERR("ORBIT", "Insufficient heap for sync");
      return -1;
    }
    http->setInsecure();
    http->setTimeout(8000);
  }
  if (!http->begin(endpoint.baseUrl + path)) return -1;
  if (!body.empty()) http->addHeader("Content-Type", "application/json");
  http->addHeader("x-auth-user", endpoint.username);
  http->addHeader("x-auth-key", endpoint.authKey);
  const int status = http->sendRequest(method, body.empty() ? nullptr : reinterpret_cast<const uint8_t*>(body.data()),
                                       body.size(), receive, cancelled);
  LOG_INF("ORBIT", "%s answered with HTTP %d", method, status);
  return http->responseComplete() && !http->aborted() ? status : -1;
}

int Connection::post(const char* path, const std::string& body, std::string& response) {
  constexpr size_t MAX_RESPONSE = 256;
  return send("POST", path, body, [&response](const uint8_t* data, size_t size) {
    response.append(reinterpret_cast<const char*>(data), std::min(size, MAX_RESPONSE - response.size()));
    return true;
  });
}

int Connection::fetch(const char* method, const std::string& path, const std::string& body, const JsonDocument& filter,
                      JsonDocument& result) {
  constexpr size_t MAX_RESPONSE = 512 * 1024;
  if (!buffer) buffer = HalMemory::allocatePsram(MAX_RESPONSE);
  if (!buffer) {
    LOG_ERR("ORBIT", "OOM: response");
    return -1;
  }
  size_t length = 0;
  const int status = send(method, path, body, [&](const uint8_t* data, size_t size) {
    if (size > MAX_RESPONSE - length) return false;
    std::memcpy(buffer.get() + length, data, size);
    length += size;
    return true;
  });
  if (status < 200 || status >= 300) return status;
  const auto error = deserializeJson(result, reinterpret_cast<const char*>(buffer.get()), length,
                                     DeserializationOption::Filter(filter));
  if (!error) return status;
  LOG_ERR("ORBIT", "Response JSON: %s", error.c_str());
  return -1;
}

}  // namespace bookorbit
