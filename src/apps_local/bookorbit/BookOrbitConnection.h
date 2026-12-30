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
  Connection(const Store& account, const std::function<bool()>& cancelled);
  ~Connection();
  int post(const char* path, const std::string& body, std::string& response);
  int fetch(const char* method, const std::string& path, const std::string& body, const JsonDocument& filter,
            JsonDocument& result);

  UploadTarget target;

 private:
  const KOReaderEndpoint endpoint;
  const std::function<bool()>& cancelled;
  std::unique_ptr<freeink::SecureHttpClient> http;
  HalMemory::PsramBuffer buffer;
  int send(const char* method, const std::string& path, const std::string& body,
           const std::function<bool(const uint8_t*, size_t)>& receive);
};

}  // namespace bookorbit
