#pragma once

#include <ArduinoJson.h>
#include <HalMemory.h>
#include <KOReaderSyncClient.h>

#include <functional>
#include <memory>
#include <string>

#include "BookOrbitUpload.h"

namespace freeink {
class SecureHttpClient;
}

namespace bookorbit {

class Store;

class Connection {
 public:
  explicit Connection(const Store& account);
  ~Connection();
  int post(const char* path, const std::string& body, std::string& response, const std::function<bool()>& cancelled);
  int fetch(const char* method, const std::string& path, const std::string& body, const char* filter,
            JsonDocument& result, const std::function<bool()>& cancelled);

  UploadTarget target;

 private:
  const KOReaderEndpoint endpoint;
  std::unique_ptr<freeink::SecureHttpClient> http;
  HalMemory::PsramBuffer buffer;
  bool unreachable = false;
  int send(const char* method, const std::string& path, const std::string& body,
           const std::function<bool(const uint8_t*, size_t)>& receive, const std::function<bool()>& cancelled);
};

}  // namespace bookorbit
